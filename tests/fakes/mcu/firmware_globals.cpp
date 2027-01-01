// Die globalen Variablen, die in der Firmware remora-rt1052.cpp anlegt. main() selbst läuft am PC nicht.
#include "firmware_globals.h"
#include "extern.h"
#include "safety/watchdog.h"
#include "config/moduleConfig.h"

uint32_t base_freq = PRU_BASEFREQ;
uint32_t servo_freq = PRU_SERVOFREQ;
uint32_t dma_freq = DMA_FREQ;

volatile uint32_t g_mainLoopHeartbeat = 0;

int32_t stepgenDMAbuffer_0[DMA_BUFFER_SIZE];
int32_t stepgenDMAbuffer_1[DMA_BUFFER_SIZE];
edma_tcd_t tcdMemoryPoolPtr[3];

pruThread* servoThread = nullptr;
pruThread* baseThread = nullptr;
pruThread* dmaThread = nullptr;
RemoraComms* comms = nullptr;

volatile rxData_t rxData;
volatile txData_t txData;
volatile int32_t* ptrJointFreqCmd[JOINTS];
volatile int32_t* ptrJointFeedback[JOINTS];
volatile uint8_t* ptrJointEnable = nullptr;
volatile uint32_t* ptrInputs = nullptr;
volatile uint32_t* ptrOutputs = nullptr;

JsonObject module;

void newModuleConfig(void)
{
	static DynamicJsonDocument doc(1024);
	doc.clear();
	module = doc.to<JsonObject>();
	ModuleConfig::claimed = ConfigClaims();			// jede Achse ist hier ein eigener Aufbau mit denselben Pins
}
