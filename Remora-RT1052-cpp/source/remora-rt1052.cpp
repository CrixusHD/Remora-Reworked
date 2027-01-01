/*
Remora firmware for Novusun RT1052 based CNC controller boards
to allow use with LinuxCNC.

Copyright (C) 2023 Scott Alford aka scotta

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 3
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; If not, see <http://www.gnu.org/licenses/>.
*/


#include <cstring>

#include "pin_mux.h"
#include "clock_config.h"
#include "board.h"

#include "ethernet.h"

#include "lwip/timeouts.h"
#include "lwip/sys.h"
#include "netif/ethernet.h"
#include "enet_ethernetif.h"
#include "tftpserver.h"

#include "fsl_gpio.h"
#include "fsl_iomuxc.h"
#include "fsl_pit.h"
#include "flexspi_nor_flash.h"
#include "fsl_dmamux.h"
#include "fsl_edma.h"

#include "configuration.h"
#include "remora.h"
#include "version.h"

#include "crc32.h"

// libraries
#include <sys/errno.h>
#include "lib/ArduinoJson6/ArduinoJson.h"

// drivers
#include "drivers/pin/pin.h"

// interrupts
#include "interrupt/irqHandlers.h"
#include "interrupt/interrupt.h"

// threads
#include "thread/pruThread.h"
#include "thread/createThreads.h"

// modules
#include "modules/module.h"
#include "modules/blink/blink.h"
//#include "modules/debug/debug.h"
#include "modules/DMAstepgen/DMAstepgen.h"
#include "modules/encoder/encoder.h"
#include "modules/qdc/qdc.h"
#include "modules/comms/RemoraComms.h"
#include "modules/pwm/spindlePwm.h"
#include "modules/stepgen/stepgen.h"
#include "modules/digitalPin/digitalPin.h"
#include "modules/nvmpg/nvmpg.h"

// safety
#include "safety/watchdog.h"
#include "safety/restart.h"
#include "safety/assertStop.h"

// messages over the network
#include "diag/messageLog.h"
#include "diag/messageServer.h"

// configuration
#include "config/configLoader.h"


// state machine
enum State {
    ST_SETUP = 0,
    ST_START,
    ST_IDLE,
    ST_RUNNING,
    ST_STOP,
    ST_RESET,
    ST_WDRESET
};

uint8_t resetCnt;
uint32_t base_freq = PRU_BASEFREQ;
uint32_t servo_freq = PRU_SERVOFREQ;
uint32_t dma_freq = DMA_FREQ;

// boolean
bool configError = false;
bool hasBaseThread = false;
bool hasServoThread = false;
bool hasDMAthread = false;
bool hasQDC = false;
bool threadsRunning = false;
bool DMAthreadRunning = false;

// main loop liveness for the SafetyWatchdog (review B1): incremented once per main loop pass
volatile uint32_t g_mainLoopHeartbeat = 0;

// configuration upload (TFTP): see tftpserver.cpp
volatile bool     configUploadActive = false;
volatile bool     configUploadAbort = false;
volatile uint32_t configUploadLastActivity = 0;
#define CONFIG_UPLOAD_TIMEOUT_MS	10000U		// no TFTP packet for this time -> upload failed -> reset

// boot guard (review K3), counters in .noinit RAM (survive a reset), counted in HardFault_SafeStop() and on RTWDOG
// resets, see semihost_hardfault.c
extern "C" volatile uint32_t g_bootGuardMagic;
extern "C" volatile uint32_t g_bootGuardCount;
#define BOOT_GUARD_MAGIC			0xB0074A2DU
#define BOOT_GUARD_MAX				3U			// faults in a row -> safe mode (stored configuration not loaded)
#define BOOT_GUARD_STABLE_MS		5000U		// a boot that ran this long resets the count
#define IDLE_REPORT_DELAY_MS		1000U		// diagnostics on the debug console, this long after the end of a release


// DMA stepgen double buffers
AT_NONCACHEABLE_SECTION_INIT(int32_t stepgenDMAbuffer_0[DMA_BUFFER_SIZE]);		// double buffers for port DMA transfers
AT_NONCACHEABLE_SECTION_INIT(int32_t stepgenDMAbuffer_1[DMA_BUFFER_SIZE]);
// DMA buffer handling, fill and diagnostics (dmaOverrunCount, dmaMaxFillCycles): thread/dma.cpp
// dmaPinResyncCount: DMAstepgen.cpp

AT_QUICKACCESS_SECTION_DATA_ALIGN(edma_tcd_t tcdMemoryPoolPtr[3], sizeof(edma_tcd_t));
//int32_t tcd_0, tcd_1, tcd_next;

// pointers to objects with global scope
pruThread* servoThread;
pruThread* baseThread;
pruThread* dmaThread;
RemoraComms* comms;
Module* MPG;

// unions for RX, TX and MPG data
volatile rxData_t rxData;
volatile txData_t txData;
volatile bool cmdReceived;
volatile bool mpgReceived;
mpgData_t mpgData;

// pointers to data
volatile rxData_t*  ptrRxData = &rxData;
volatile txData_t*  ptrTxData = &txData;
volatile int32_t* ptrTxHeader;
volatile int32_t* ptrJointFreqCmd[JOINTS];
volatile int32_t* ptrJointFeedback[JOINTS];
volatile uint8_t* ptrJointEnable;
volatile float*   ptrSetPoint[VARIABLES];
volatile float*   ptrProcessVariable[VARIABLES];
volatile uint32_t* ptrInputs;
volatile uint32_t* ptrOutputs;
volatile uint16_t* ptrNVMPGInputs;
volatile mpgData_t* ptrMpgData = &mpgData;


// JSON config file stuff

const char defaultConfig[] = DEFAULT_CONFIG;

typedef struct
{
  uint32_t crc32;   		// crc32 of JSON
  uint32_t length;			// length in words for CRC calculation
  uint32_t jsonLength;  	// length in of JSON config in bytes
  uint8_t padding[500];
} metadata_t;
#define METADATA_LEN    512 // 512 bytes of metadata in front of actual JSON file

volatile bool newJson;
uint32_t crc32;
FILE *jsonFile;
string strJson;
DynamicJsonDocument doc(JSON_BUFF_SIZE);
const char* board;
JsonObject module;
ConfigLoader configLoader;		// first configuration error, locks the board


// CRC32 table: generated once, static (a 1 kB table on the stack was a large part of the stack budget)
static uint32_t crcTable[256];
static bool crcTableReady = false;

static uint32_t crcOf(const uint8_t* data, uint32_t length)
{
	if (!crcTableReady)
	{
		crc32::generate_table(crcTable);
		crcTableReady = true;
	}
	return crc32::update(crcTable, 0U, data, length);
}


/*
 * Stored configuration (review M3): two slots (A / B, 2 sectors each). Each slot holds a header with magic, length,
 * CRC32 and a sequence number, followed by the JSON. A new configuration is always written into the slot that does
 * NOT hold the newest valid configuration and is verified by reading it back. A power loss or a flash error during
 * the write therefore never destroys the configuration in use: the reader takes the valid slot with the highest
 * sequence number.
 * Legacy format (before this change, slot A only): word 0 = length (16 bit), JSON from byte 4, no CRC. It is still
 * read (with a bounds check), the next upload goes into slot B.
 */
#define JSON_SLOT_SIZE			(2U * SECTOR_SIZE)
#define JSON_SLOT_A				JSON_STORAGE_ADDRESS
#define JSON_SLOT_B				(JSON_STORAGE_ADDRESS + JSON_SLOT_SIZE)
#define JSON_STORE_MAGIC		0x4E4F534AU			// "JSON"

typedef struct
{
	uint32_t magic;
	uint32_t length;		// JSON length in bytes
	uint32_t crc32;			// CRC32 of the JSON
	uint32_t sequence;		// higher = newer
} jsonStoreHeader_t;

#define JSON_STORE_MAX_LEN		(JSON_SLOT_SIZE - sizeof(jsonStoreHeader_t))
#define JSON_LEGACY_MAX_LEN		(JSON_SLOT_SIZE - 4U)

static_assert((JSON_SLOT_SIZE % FLASH_PAGE_SIZE) == 0, "slot must be a multiple of the flash page");

// a slot with a valid header and a matching CRC
static bool jsonSlotValid(uint32_t slotAddress, const jsonStoreHeader_t** header)
{
	const jsonStoreHeader_t* h = (const jsonStoreHeader_t*)(XIP_BASE + slotAddress);

	if ((h->magic != JSON_STORE_MAGIC) || (h->length == 0U) || (h->length > JSON_STORE_MAX_LEN))
	{
		return false;
	}

	const uint8_t* json = (const uint8_t*)(XIP_BASE + slotAddress + sizeof(jsonStoreHeader_t));
	if (crcOf(json, h->length) != h->crc32)
	{
		return false;
	}

	*header = h;
	return true;
}

// the newest valid stored configuration: slot address (0 = none), JSON pointer and length
static uint32_t jsonFindStored(const uint8_t** json, uint32_t* length, uint32_t* sequence, bool* legacy)
{
	const jsonStoreHeader_t* a = nullptr;
	const jsonStoreHeader_t* b = nullptr;
	const bool aValid = jsonSlotValid(JSON_SLOT_A, &a);
	const bool bValid = jsonSlotValid(JSON_SLOT_B, &b);

	*legacy = false;

	if (aValid || bValid)
	{
		uint32_t slot;
		const jsonStoreHeader_t* h;

		if (aValid && bValid)
		{
			// sequence comparison that survives a wrap around
			const bool bNewer = ((int32_t)(b->sequence - a->sequence) > 0);
			slot = bNewer ? JSON_SLOT_B : JSON_SLOT_A;
			h    = bNewer ? b : a;
		}
		else
		{
			slot = aValid ? JSON_SLOT_A : JSON_SLOT_B;
			h    = aValid ? a : b;
		}

		*json     = (const uint8_t*)(XIP_BASE + slot + sizeof(jsonStoreHeader_t));
		*length   = h->length;
		*sequence = h->sequence;
		return slot;
	}

	// legacy format in slot A: 16 bit length, upper half word 0
	const uint32_t word0 = *(const uint32_t*)(XIP_BASE + JSON_SLOT_A);
	if ((word0 != 0xFFFFFFFFU) && ((word0 >> 16) == 0U) && (word0 > 0U) && (word0 <= JSON_LEGACY_MAX_LEN))
	{
		*json     = (const uint8_t*)(XIP_BASE + JSON_SLOT_A + 4U);
		*length   = word0;
		*sequence = 0U;
		*legacy   = true;
		return JSON_SLOT_A;
	}

	return 0U;
}


int8_t checkJson()
{
	metadata_t* meta = (metadata_t*)(XIP_BASE + JSON_UPLOAD_ADDRESS);
    int mod, padding;

	// Check length is reasonable: the JSON (+ max. 3 padding bytes) must lie inside the 2 sector upload area and fit
	// into a storage slot
	if ((meta->length > 2 * SECTOR_SIZE) ||
		(meta->jsonLength == 0U) || (meta->jsonLength > (2U * SECTOR_SIZE - METADATA_LEN - 3U)) ||
		(meta->jsonLength > JSON_STORE_MAX_LEN))
	{
		newJson = false;
		printf("JSON Config length incorrect\n");
		return -1;
	}

    // for compatibility with STM32 hardware CRC32, the config is padded to a 32 bit (4 byte) boundary
    mod = meta->jsonLength % 4;
    if (mod > 0)
    {
        padding = 4 - mod;
    }
    else
    {
        padding = 0;
    }
    printf("mod = %d, padding = %d\n", mod, padding);

	// Compute CRC
    crc32 = crcOf((const uint8_t*)(XIP_BASE + JSON_UPLOAD_ADDRESS + METADATA_LEN), meta->jsonLength + (uint32_t)padding);

	printf("Length (words) = %d\n", meta->length);
	printf("JSON length (bytes) = %d\n", meta->jsonLength);
	printf("crc32 = %x\n", crc32);

	// Check CRC
	if (crc32 != meta->crc32)
	{
		newJson = false;
		printf("JSON Config file CRC incorrect\n");
		return -1;
	}

	// The CRC only proves that the file arrived intact. A configuration that locks the board at the next start must not
	// replace a working one: same check as there, only the entries of "Modules" are left to the start. "doc" is
	// free, so no second document is needed: it is used only while the modules are created, and every upload ends with
	// a reset.
	{
		ConfigLoader upload;
		const bool usable = upload.checkUpload(doc, (const char*)(XIP_BASE + JSON_UPLOAD_ADDRESS + METADATA_LEN), meta->jsonLength);
		doc.clear();
		if (!usable)
		{
			newJson = false;
			printf("JSON Config file rejected, the old configuration stays (reason %u)\n", upload.reason());
			return -1;
		}
	}

	// JSON is OK, don't check it again
	newJson = false;
	printf("JSON Config file received Ok\n");
	return 1;
}


// Store the uploaded configuration (checked by checkJson()) in the slot that does not hold the newest configuration.
// Returns true only if the new slot was written AND read back correctly.
bool moveJson()
{
	metadata_t* meta = (metadata_t*)(XIP_BASE + JSON_UPLOAD_ADDRESS);

	// static: a 2 sector config must not live on the stack
	static uint8_t data[JSON_SLOT_SIZE];

	const uint32_t jsonLength = meta->jsonLength;

	if ((jsonLength == 0U) || (jsonLength > JSON_STORE_MAX_LEN))
	{
		printf("JSON length %lu invalid - configuration not moved\n", (unsigned long)jsonLength);
		return false;
	}

	// target: the slot that is NOT in use (legacy configuration -> slot B)
	const uint8_t* oldJson = nullptr;
	uint32_t oldLength = 0U, oldSequence = 0U;
	bool legacy = false;
	const uint32_t current = jsonFindStored(&oldJson, &oldLength, &oldSequence, &legacy);
	const uint32_t target = (current == JSON_SLOT_A) ? JSON_SLOT_B : JSON_SLOT_A;

	memset(data, 0xFF, sizeof(data));

	jsonStoreHeader_t header;
	header.magic    = JSON_STORE_MAGIC;
	header.length   = jsonLength;
	header.sequence = (current != 0U) ? (oldSequence + 1U) : 1U;
	memcpy(&data[sizeof(header)], (const void*)(XIP_BASE + JSON_UPLOAD_ADDRESS + METADATA_LEN), jsonLength);
	header.crc32    = crcOf(&data[sizeof(header)], jsonLength);
	memcpy(data, &header, sizeof(header));

	const uint32_t total = sizeof(header) + jsonLength;
	const uint32_t pages = (total + FLASH_PAGE_SIZE - 1U) / FLASH_PAGE_SIZE;

	printf("storing configuration in slot %c (sequence %lu, %lu pages)\n", (target == JSON_SLOT_A) ? 'A' : 'B',
			(unsigned long)header.sequence, (unsigned long)pages);

	// init flash
	flexspi_nor_flash_init(FLEXSPI);

	// Enter quad mode
	status_t status = flexspi_nor_enable_quad_mode(FLEXSPI);
	if (status != kStatus_Success)
	{
		printf("Quad mode failure - configuration not moved\n");
		return false;
	}

	for (uint32_t i = 0; i < (JSON_SLOT_SIZE / SECTOR_SIZE); i++)
	{
		watchdogRefresh();
		status = flexspi_nor_flash_erase_sector(FLEXSPI, target + (i * SECTOR_SIZE));
		if (status != kStatus_Success)
		{
			printf("Erase sector failure - configuration not moved\n");
			return false;
		}
	}

	for (uint32_t i = 0; i < pages; i++)
	{
		watchdogRefresh();
		status = flexspi_nor_flash_page_program(FLEXSPI, target + i * FLASH_PAGE_SIZE, (uint32_t *)(data + i * FLASH_PAGE_SIZE));
		if (status != kStatus_Success)
		{
			printf("Page program failure - configuration not moved\n");
			return false;
		}
	}

	// read back through the XIP window (the page program invalidated the D-cache lines)
	if (memcmp((const void*)(XIP_BASE + target), data, total) != 0)
	{
		printf("Verify failure - configuration not moved\n");
		return false;
	}

	printf("Configuration file moved\n");
	return true;
}


void jsonFromFlash(void)
{
    const uint8_t* json = nullptr;
    uint32_t jsonLength = 0U, sequence = 0U;
    bool legacy = false;

    printf("\n1. Loading JSON configuration file from Flash memory\n");

    strJson.clear();

    const uint32_t slot = jsonFindStored(&json, &jsonLength, &sequence, &legacy);

    if (slot == 0U)
    {
    	printf("No valid configuration in Flash\n");
    	printf("Using basic default configuration - 3 step generators only\n");
    	configLoader.fail(LOCK_NO_CONFIG);

    	strJson.assign(defaultConfig, sizeof(defaultConfig));
    }
    else
    {
    	if (legacy)
    	{
    		printf("Configuration in the old format (no CRC), %lu bytes\n", (unsigned long)jsonLength);
    	}
    	else
    	{
    		printf("Configuration slot %c, sequence %lu, %lu bytes, CRC ok\n", (slot == JSON_SLOT_A) ? 'A' : 'B',
    				(unsigned long)sequence, (unsigned long)jsonLength);
    	}

    	strJson.assign((const char*)json, jsonLength);
		printf("\n%s\n", strJson.c_str());
    }
}


void deserialiseJSON()
{
    printf("\n2. Parsing JSON configuration file\n");

    // parse the json configuration file
    configError = !configLoader.parse(doc, strJson.data(), strJson.length());
}

void getBoardType()
{
	if (configError) return;

	configLoader.checkTopLevel(doc);
	board = doc["Board"];

	printf("\n3. Board Type: %s\n", (board != nullptr) ? board : "(not set)");
}

void configThreads()
{
    if (configError) return;

    printf("\n4. Configuring threads\n");

    configLoader.loadThreads(doc);
}


void loadModules(void)
{
    printf("\n5. Loading modules\n");

	// Ethernet communication monitoring
	comms = new RemoraComms();
	servoThread->registerModule(comms);
	hasServoThread = true;

	// dead man's switch for the DMA stepgen: feeds the RTWDOG only while the DMA interrupt makes progress
	servoThread->registerModule(new SafetyWatchdog());

    if (configError) return;

    configLoader.loadModules(doc);
}


// Interrupt service for SysTick timer.
extern "C" {
	void SysTick_Handler(void)
	{
		time_isr();
	}
}


// diagnostic: worst case duration of EthernetTasks() in CPU cycles (DWT cycle counter)
// (the DMA buffer fill is measured in the DMA ISR: dmaMaxFillCycles)
static volatile uint32_t maxEthCycles = 0;

static void enableCycleCounter(void)
{
	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
	DWT->LAR = 0xC5ACCE55;
	DWT->CYCCNT = 0;
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

// Publish the diagnostic counters to LinuxCNC via the process variable slots (remora.PV.n in HAL).
// They travel in the normal ethernet reply, no protocol change is needed. Only PV slots that no encoder
// module has claimed are used, starting at the highest index (PV.3 first):
//   1st free slot: DMA late fills since the cold start (buffer was already playing when the fill in the DMA ISR finished)
//   2nd free slot: longest DMA buffer fill (clear + modules, in the DMA ISR) in us
//   3rd free slot: longest EthernetTasks() in us
//   4th free slot: pin resync count (lost / replayed toggle healed at standstill)
static void publishDiagnostics(void)
{
	static uint32_t lastPublish = 0;
	uint32_t now = DWT->CYCCNT;

	if ((now - lastPublish) < (SystemCoreClock / 50U))		// every 20 ms
	{
		return;
	}
	lastPublish = now;

	const uint32_t cyclesPerUs = SystemCoreClock / 1000000U;
	float values[4];
	values[0] = (float)dmaOverrunCount.load(std::memory_order_relaxed);
	values[1] = (float)(dmaMaxFillCycles.load(std::memory_order_relaxed) / cyclesPerUs);
	values[2] = (float)(maxEthCycles / cyclesPerUs);
	values[3] = (float)dmaPinResyncCount;

	int v = 0;
	for (int slot = VARIABLES - 1; slot >= 0 && v < 4; slot--)
	{
		if (ptrProcessVariable[slot] == nullptr)			// slot not used by an encoder
		{
			txData.processVariable[slot] = values[v];
			v++;
		}
	}
}


int main(void)
{


	enum State currentState;
	enum State prevState;
    BOARD_ConfigMPU();
    BOARD_InitBootPins();
    BOARD_InitBootClocks();
    time_init();			// SysTick, 1 ms: sys_now() for the lwIP timers, the upload timeout and the boot guard
    BOARD_InitDebugConsole();

    currentState = ST_SETUP;
    prevState = ST_RESET;

    printf("\nRemora RT1052 starting\n\n");
    printf("Version: " REMORA_VERSION " (" REMORA_GIT_HASH ")\n\n");
    const uint32_t resetCause = printResetCause();
    messageLogBegin(resetCause);
    restartInit(resetCause);
    assertReport(resetCause);

    // Boot guard (review K3): every fault (HardFault_SafeStop) and every RTWDOG reset counts. A power-on / reset pin
    // starts from 0. After BOOT_GUARD_MAX faults in a row (none of the boots ran BOOT_GUARD_STABLE_MS) the stored
    // configuration is NOT loaded: only the communication runs, so a new configuration can be uploaded by TFTP.
    if ((g_bootGuardMagic != BOOT_GUARD_MAGIC) || ((resetCause & SRC_SRSR_IPP_RESET_B_MASK) != 0U))
    {
    	g_bootGuardMagic = BOOT_GUARD_MAGIC;
    	g_bootGuardCount = 0U;
    }
    if ((resetCause & SRC_SRSR_WDOG3_RST_B_MASK) != 0U)
    {
    	g_bootGuardCount = g_bootGuardCount + 1U;
    }
    const bool safeMode = (g_bootGuardCount >= BOOT_GUARD_MAX);
    bool bootGuardCleared = false;
    uint32_t setupDoneMs = 0U;
    bool idleReport = false;
    uint32_t idleSinceMs = 0U;

    initEthernet();

    enableCycleCounter();
    const uint32_t bootId = restartDrawBootId();		// 0 = none, comms->start() locks the board then
    messageServerSetBootId(bootId);

    while (1)
    {
       g_mainLoopHeartbeat = g_mainLoopHeartbeat + 1U;		// single writer (main loop), read in the servo ISR

 	   switch(currentState){
     		          case ST_SETUP:
     		              // do setup tasks
     		              if (currentState != prevState)
     		              {
     		                  printf("\n## Entering SETUP state\n\n");
     		              }
     		              prevState = currentState;

     		              if (safeMode)
     		              {
     		            	  printf("\n!! SAFE MODE: %lu faults in a row after boot - the stored configuration is NOT loaded.\n"
     		            			 "!! No modules run. Upload a corrected configuration by TFTP.\n\n",
     		            			 (unsigned long)g_bootGuardCount);
     		            	  configError = true;
     		            	  configLoader.fail(LOCK_SAFE_MODE);
     		              }
     		              else
     		              {
     		            	  jsonFromFlash();
     		            	  deserialiseJSON();
     		              }
						  getBoardType();
     		              configThreads();
     		              createThreads();
     		              //debugThreadHigh();
     		              loadModules();
     		              //debugThreadLow();
     		              if (!configLoader.ok())
     		              {
     		            	  // no release with a wrong configuration (D-12), the upload stays possible
     		            	  comms->lock(configLoader.reason(), configLoader.moduleNumber());
     		              }
     		              udpServer_init();
     		              messageServerInit();
     		              IAP_tftpd_init();		// stops the DMA thread itself (gracefully) during a config upload

     		              setupDoneMs = sys_now();
     		              currentState = ST_START;
     		              break;

     		          case ST_START:
     		              // do start tasks
     		              if (currentState != prevState)
     		              {
     		                  printf("\n## Entering START state\n");
     		              }
     		              prevState = currentState;

     		              // a config upload that started during the boot keeps the threads stopped (it ends with a reset)
     		              if (!threadsRunning && !configUploadActive)
     		              {
     		                  // Start the threads
     		            	  if (hasBaseThread)
     		            	  {
         		                  printf("\nStarting the BASE thread\n");
         		                  baseThread->startThread();
     		            	  }

     		            	  if (hasServoThread)
     		            	  {
         		                  printf("\nStarting the SERVO thread\n");
         		                  servoThread->startThread();
     		            	  }

     		            	  // The DMA thread is NOT started here: it only runs in ST_RUNNING (started when the
     		            	  // ethernet link is up, stopped gracefully in ST_RESET).

     		                  threadsRunning = true;

     		                  // the servo thread runs now and feeds the watchdog (not while a config upload is active)
     		                  if (!configUploadActive)
     		                  {
     		                	  if (!watchdogStart(WATCHDOG_TIMEOUT_MS))
     		                	  {
     		                		  // no release without the watchdog (B-14): e-stop until the next reset
     		                		  comms->lock(LOCK_NO_WATCHDOG);
     		                	  }

     		                	  comms->setBootId(bootId);
     		                	  comms->setResetCause(restartCause());
     		                	  comms->setLateFills(restartLateFills());

     		                	  // Before this no WRITE has any effect (BOARD_INVALID). Without a boot ID it locks the board.
     		                	  comms->start();
     		                	  if (comms->isLocked())
     		                	  {
     		                		  txData_t state;
     		                		  comms->getState(state);
     		                		  printf("\n!! E-STOP: reason %u, module %u (lockReason_t in remora.h) - no motion, no outputs until a reset. "
     		                				 "Config upload is possible.\n\n", state.lockReason, state.lockModule);
     		                	  }
     		                  }
     		              }

     		              messageLogStartDone();
     		              currentState = ST_IDLE;

     		              break;


     		          case ST_IDLE:
     		              // do something when idle
     		              if (currentState != prevState)
     		              {
     		                  idleReport = true;
     		                  idleSinceMs = sys_now();
     		              }
     		              prevState = currentState;

     		              // The debug console blocks for about 13 ms (review A5): right after the end of a release LinuxCNC still
     		              // asks for the reason, so report later, and never while the board is ready or released. A connection
     		              // attempt that just begins only loses a few reads, LinuxCNC repeats them.
     		              if (idleReport && !comms->inUse() && ((uint32_t)(sys_now() - idleSinceMs) > IDLE_REPORT_DELAY_MS))
     		              {
     		                  idleReport = false;
     		                  printf("\n## IDLE state\n");
     		                  printf("   DMA diag: lateFills=%lu pinResync=%lu maxFill=%lu us maxEth=%lu us DMA_ES=0x%08lx\n",
     		                		  (unsigned long)dmaOverrunCount.load(std::memory_order_relaxed), (unsigned long)dmaPinResyncCount,
     		                		  (unsigned long)(dmaMaxFillCycles.load(std::memory_order_relaxed) / (SystemCoreClock / 1000000U)),
     		                		  (unsigned long)(maxEthCycles / (SystemCoreClock / 1000000U)), (unsigned long)DMA0->ES);
     		              }

     		              //wait for data before changing to running state
     		              if (comms->getStatus() && !configUploadActive)
     		              {
     		                  currentState = ST_RUNNING;
     		              }

     		              break;

     		          case ST_RUNNING:
     		              // do running tasks
     		              // No printf here (review A5): the debug console blocks (115200 Bd, ~87 us per character). LinuxCNC
     		              // is already talking to us in this state, a few ms without EthernetTasks() are 3 missed replies
     		              // in the HAL component (reply_timeout_us) -> remora.status drops right after the connect.
     		              prevState = currentState;

     		              // never during a config upload: the TFTP server stopped the DMA stepgen and the threads, the
     		              // comms status is frozen then (servo thread stopped) and the flash is being written
     		              if (hasDMAthread && !DMAthreadRunning && !configUploadActive && comms->getStatus())
     		              {
     		            	 comms->setStepDmaStopped(false);		// no new release before ST_RESET has stopped it
     		            	 // buffers are empty, the first fill happens in the DMA ISR after the first period
     		            	 dmaThread->startThread();
     		            	 DMAthreadRunning = true;
     		              }

     		              if (comms->getStatus() == false)
     		              {
     		            	  currentState = ST_RESET;
     		              }

     		              break;

     		          case ST_STOP:
     		              // do stop tasks
     		              if (currentState != prevState)
     		              {
     		                  printf("\n## Entering STOP state\n");
     		              }
     		              prevState = currentState;


     		              currentState = ST_STOP;
     		              break;

     		          case ST_RESET:
     		              // do reset tasks
     		              // No printf here (review A5), see ST_IDLE. rxData is already 0: RemoraComms clears it at the end of the
     		              // release. Not again here, a new release may be running already.
     		              prevState = currentState;

     		              // stop the DMA stepgen gracefully: no new steps, the queued ones are output, then the
     		              // channel stops and the stepgen modules take over the real pin state
     		              if (DMAthreadRunning)
     		              {
     		            	 dmaThread->stopThread();
     		            	 DMAthreadRunning = false;

     		            	 // only a channel that stands still allows the next release
     		            	 if (dmaThread->DMAptr->isStopped())
     		            	 {
     		            		 comms->setStepDmaStopped(true);
     		            	 }
     		            	 else
     		            	 {
     		            		 comms->lock(LOCK_DMA_RUNNING);
     		            	 }
     		              }

     		              currentState = ST_IDLE;
     		              break;

     		          case ST_WDRESET:
     		        	  // force a reset
     		        	  //NVIC_SystemReset();
     		              break;
     		  }

        {
        	uint32_t start = DWT->CYCCNT;
        	EthernetTasks();
        	uint32_t used = DWT->CYCCNT - start;
        	if (used > maxEthCycles)
        	{
        		maxEthCycles = used;
        	}
        }

        EthernetLinkTask();			// not measured above: it prints when the link comes up

        publishDiagnostics();

        // boot guard: this boot ran long enough, faults from now on are not a boot loop any more. Not in safe mode:
        // it stays until a new configuration has been stored.
        if (!bootGuardCleared && !safeMode && (currentState != ST_SETUP) &&
        	((uint32_t)(sys_now() - setupDoneMs) > BOOT_GUARD_STABLE_MS))
        {
        	g_bootGuardCount = 0U;
        	bootGuardCleared = true;
        }

        // Config upload mode always ends with a reset: the threads and the DMA stepgen were stopped for the upload
        // and are only brought up again by a clean start. The watchdog runs on with a long timeout and is refreshed
        // here (no servo thread any more).
        if (configUploadActive)
        {
        	bool doReset = false;

        	watchdogRefresh();
        	IAP_tftp_poll();						// sets newJson some seconds after the last ACK (D-9)

        	if (newJson)
        	{
        		// already checked, stored and read back by the TFTP server (before the last ACK, B-5)
        		printf("New configuration stored, reset\n");
        		g_bootGuardCount = 0U;				// a new configuration gets a fresh boot guard (ends a safe mode)
        		restartSetUploadCause(RESET_UPLOAD_STORED);
        		doReset = true;
        	}
        	else if (configUploadAbort)
        	{
        		printf("Configuration upload aborted - the stored configuration is kept, reset\n");
        		restartSetUploadCause(RESET_UPLOAD_ABORTED);
        		doReset = true;
        	}
        	else if ((uint32_t)(sys_now() - configUploadLastActivity) > CONFIG_UPLOAD_TIMEOUT_MS)
        	{
        		printf("Configuration upload timed out - the stored configuration is kept, reset\n");
        		restartSetUploadCause(RESET_UPLOAD_TIMEOUT);
        		doReset = true;
        	}

        	if (doReset)
        	{
        		SDK_DelayAtLeastUs(50000U, SystemCoreClock);		// let the UART send the messages
        		NVIC_SystemReset();
        	}
        }
    }
}
