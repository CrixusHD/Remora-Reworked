// Attrappen für die Hardware: Register mit Wirkung (GPIO, RTWDOG, SRC, DWT), eDMA-Beschreibung und die SDK-Funktionen,
// die der getestete Code aufruft. Bitmasken und IRQ-Nummern stammen aus dem echten Geräte-Header.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define GPIO_Type SDK_GPIO_Type				// eigene Typen unten, damit Schreibzugriffe auf DR_SET, SERQ usw. wirken
#define DMA_Type SDK_DMA_Type
#define TMR_Type SDK_TMR_Type
#define LPUART_Type SDK_LPUART_Type
#include "../../../Remora-RT1052-cpp/device/MIMXRT1052.h"
#undef GPIO_Type
#undef DMA_Type
#undef TMR_Type
#undef LPUART_Type
#undef __I									// heißen in den Headern des PC-Compilers auch Parameter
#undef __O
#undef __IO

// ---------------------------------------------------------------- Zeit
// Eine gemeinsame Zeit in CPU-Takten. Sie läuft bei jedem Lesen von DWT->CYCCNT und jedem Zugriff auf RTWDOG weiter,
// dazu ausdrücklich über fakeAdvance(). onAdvance bildet nebenläufige Hardware bzw. Interrupts nach.
#define FAKE_CPU_HZ 600000000U
extern uint64_t fakeCycles;
extern bool		fakeIrqLocked;				// DisableGlobalIRQ() aktiv
extern void		(*fakeOnAdvance)(void);		// wird nie verschachtelt aufgerufen
void fakeAdvance(uint32_t cycles);

// Register, bei dem Lesen und Schreiben je eine Funktion auslösen
struct HookedReg
{
	uint32_t (*get)(void);
	void (*set)(uint32_t);
	operator uint32_t() const { return get(); }
	void operator=(uint32_t v) { set(v); }
};

// ---------------------------------------------------------------- GPIO
struct GPIO_Type
{
	template <int OP> struct Write			// OP 0 = set, 1 = clear, 2 = toggle
	{
		GPIO_Type* owner;
		void operator=(uint32_t v)
		{
			owner->change(OP == 0 ? (owner->DR | v) : OP == 1 ? (owner->DR & ~v) : (owner->DR ^ v));
		}
	};

	uint32_t DR = 0;
	uint32_t GDIR = 0;						// 1 = Ausgang
	Write<0> DR_SET{this};
	Write<1> DR_CLEAR{this};
	Write<2> DR_TOGGLE{this};

	void change(uint32_t value);
};
extern GPIO_Type fakeGpio[5];
extern void (*fakeOnGpio)(GPIO_Type* gpio, uint32_t before, uint32_t after);	// auch beim Umschalten auf Ausgang, dann before = after

#undef GPIO1
#undef GPIO2
#undef GPIO3
#undef GPIO4
#define GPIO1 (&fakeGpio[1])
#define GPIO2 (&fakeGpio[2])
#define GPIO3 (&fakeGpio[3])
#define GPIO4 (&fakeGpio[4])

enum { kGPIO_DigitalInput, kGPIO_DigitalOutput };
enum { kGPIO_NoIntmode };
struct gpio_pin_config_t { int direction; uint8_t outputLogic; int interruptMode; };
void GPIO_PinInit(GPIO_Type* gpio, uint32_t pin, const gpio_pin_config_t* config);
void GPIO_PinWrite(GPIO_Type* gpio, uint32_t pin, uint8_t value);
uint32_t GPIO_PinRead(GPIO_Type* gpio, uint32_t pin);

// ---------------------------------------------------------------- DWT, SRC, RTWDOG
struct FakeDwt { uint32_t CTRL; HookedReg CYCCNT; };
extern FakeDwt fakeDwt;
#define DWT (&fakeDwt)
#define DWT_CTRL_CYCCNTENA_Msk 1U

struct FakeSrc { HookedReg SRSR; };
extern FakeSrc fakeSrc;
extern uint32_t fakeSrsr;
#undef SRC
#define SRC (&fakeSrc)

struct FakeRtwdogRegs { HookedReg CS, CNT, TOVAL, WIN; };
extern FakeRtwdogRegs fakeRtwdogRegs;
#undef RTWDOG
#define RTWDOG (&fakeRtwdogRegs)

// Verhalten des RTWDOG laut Referenzhandbuch: Entsperren, Umkonfigurieren, Zähler, Zeitablauf
struct FakeRtwdog
{
	// Eigenschaften und Fehlerbilder, die ein Test einstellt
	uint32_t busHz = 150000000U;			// 0 = Takt steht
	uint32_t lpoHz = 32768U;
	bool	 unlockWorks = true;
	int		 rejectFromConfig = -1;			// ab dieser Umkonfiguration (0 = erste) wird keine mehr übernommen, -1 = nie
	int		 acceptFromConfig = -1;			// ab dieser wieder, -1 = nie

	// Zustand
	uint32_t cs = RTWDOG_CS_CMD32EN_MASK | RTWDOG_CS_UPDATE_MASK;	// nach SystemInit(): aus, änderbar
	uint32_t toval = 0xFFFFU;
	uint32_t win = 0;
	bool	 unlocked = false;
	int		 unlockStep = 0;
	uint64_t countStart = 0;

	// Beobachtung
	int		 configs = 0;					// versuchte Umkonfigurationen
	int		 refreshes = 0;
	int		 illegalWrites = 0;				// Schreiben ohne Entsperren oder unbekannter Schlüssel
	bool	 fired = false;					// Zeitlimit abgelaufen: der Chip wäre jetzt neu gestartet
	uint64_t firedAt = 0;

	bool	 enabled() const { return (cs & RTWDOG_CS_EN_MASK) != 0U; }
	double	 tickHz() const;
	double	 timeoutMs() const;				// tatsächlich eingestelltes Zeitlimit
	uint32_t count() const;
	void	 poll();						// Zeitablauf prüfen
};
extern FakeRtwdog fakeRtwdog;

// ---------------------------------------------------------------- Kern
extern bool fakeDmaIrqPending;
#define __DSB() ((void)0)
#define AT_QUICKACCESS_SECTION_CODE(x) x
uint32_t DisableGlobalIRQ(void);
void EnableGlobalIRQ(uint32_t primask);
extern void (*fakeBeforeIrqLock)(void);						// einmalig: ein Interrupt unmittelbar vor dem nächsten Sperren
extern int	fakeIrqSections;								// Abschnitte mit gesperrten Interrupts, verschachtelte zählen einmal
inline void NVIC_SetPriority(IRQn_Type, uint32_t) {}
inline void NVIC_ClearPendingIRQ(IRQn_Type irq) { if (irq == DMA0_DMA16_IRQn) fakeDmaIrqPending = false; }
extern bool fakeDmaIrqEnabled;
inline void EnableIRQ(IRQn_Type irq) { if (irq == DMA0_DMA16_IRQn) fakeDmaIrqEnabled = true; }
typedef int32_t status_t;									// aus drivers/fsl_common.h
enum { kStatus_Success = 0, kStatus_Fail = 1, kStatus_Timeout = 5 };
void SDK_DelayAtLeastUs(uint32_t us, uint32_t coreClock);	// legt der Test an, der es braucht
inline void DisableIRQ(IRQn_Type irq) { if (irq == DMA0_DMA16_IRQn) fakeDmaIrqEnabled = false; }

// ---------------------------------------------------------------- Takte
enum { kCLOCK_PerclkMux, kCLOCK_PerclkDiv, kCLOCK_OscClk, kCLOCK_PerClk, kCLOCK_Wdog3, kCLOCK_IpgClk };
inline void CLOCK_SetMux(int, uint32_t) {}
inline void CLOCK_SetDiv(int, uint32_t) {}
inline void CLOCK_EnableClock(int) {}
inline uint32_t CLOCK_GetFreq(int) { return 24000000U; }		// OSC und PERCLK: 24 MHz

// ---------------------------------------------------------------- PIT, DMAMUX, eDMA
struct pit_config_t { int unused; };
enum { kPIT_Chnl_0 };
extern uint32_t fakePitTicks;									// Periode von PIT-Kanal 0 in 24-MHz-Takten
inline void PIT_GetDefaultConfig(pit_config_t*) {}
inline void PIT_Init(PIT_Type*, const pit_config_t*) {}
inline void PIT_SetTimerPeriod(PIT_Type*, int, uint32_t ticks) { fakePitTicks = ticks; }
inline void PIT_StartTimer(PIT_Type*, int) {}
inline void DMAMUX_Init(DMAMUX_Type*) {}
inline void DMAMUX_EnableAlwaysOn(DMAMUX_Type*, uint32_t, bool) {}
inline void DMAMUX_EnableChannel(DMAMUX_Type*, uint32_t) {}
inline void DMAMUX_EnablePeriodTrigger(DMAMUX_Type*, uint32_t) {}

struct DMA_Type
{
	struct Tcd { uint32_t SADDR; int32_t DLAST_SGA; uint16_t CSR; };
	template <bool ON> struct Request		// SERQ / CERQ: Kanal an- oder abmelden, wirkt sofort in ERQ
	{
		DMA_Type* owner;
		void operator=(uint8_t channel)
		{
			if (ON) owner->ERQ |= 1U << channel;
			else if (!owner->ignoreStop) owner->ERQ &= ~(1U << channel);
		}
	};

	uint32_t CR = 0, ES = 0, ERQ = 0, INT = 0;
	uint8_t CINT = 0, CDNE = 0;
	Request<true> SERQ{this};
	Request<false> CERQ{this};
	Tcd TCD[32] = {};
	bool ignoreStop = false;				// Fehlerbild: der Kanal lässt sich nicht abmelden
};
extern DMA_Type fakeDma0;
#undef DMA0
#define DMA0 (&fakeDma0)
struct edma_config_t { bool enableHaltOnError; };
struct edma_transfer_config_t { int32_t* source; void* destination; uint32_t slots; };
struct edma_tcd_t { edma_transfer_config_t transfer; edma_tcd_t* next; bool interrupt; };
enum { kEDMA_MemoryToPeripheral };
enum { kEDMA_MajorInterruptEnable };
inline void EDMA_GetDefaultConfig(edma_config_t*) {}
inline void EDMA_Init(DMA_Type*, const edma_config_t*) {}
inline void EDMA_ResetChannel(DMA_Type*, uint32_t) {}
inline void EDMA_PrepareTransfer(edma_transfer_config_t* c, void* source, uint32_t, void* destination, uint32_t,
								 uint32_t bytesPerRequest, uint32_t bytes, int)
{
	*c = {(int32_t*)source, destination, bytes / bytesPerRequest};
}
inline void EDMA_TcdSetTransferConfig(edma_tcd_t* tcd, const edma_transfer_config_t* c, edma_tcd_t* next)
{
	*tcd = {*c, next, false};
}
inline void EDMA_TcdEnableInterrupts(edma_tcd_t* tcd, uint32_t) { tcd->interrupt = true; }
void EDMA_InstallTCD(DMA_Type* base, uint32_t channel, edma_tcd_t* tcd);

// ---------------------------------------------------------------- GPT (die Tests rufen pruThread::run() selbst auf)
struct gpt_config_t { int unused; };
enum { kGPT_OutputCompare_Channel1, kGPT_OutputCompare1InterruptEnable };
inline void GPT_GetDefaultConfig(gpt_config_t*) {}
inline void GPT_Init(GPT_Type*, const gpt_config_t*) {}
inline void GPT_SetOutputCompareValue(GPT_Type*, int, uint32_t) {}
inline void GPT_EnableInterrupts(GPT_Type*, uint32_t) {}
inline void GPT_StartTimer(GPT_Type*) {}
inline void GPT_StopTimer(GPT_Type*) {}
