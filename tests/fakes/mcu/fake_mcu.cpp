#include "fake_mcu.h"
#include <cmath>

extern "C" { uint32_t SystemCoreClock = FAKE_CPU_HZ; }

// ---------------------------------------------------------------- Zeit
uint64_t fakeCycles = 0;
bool	 fakeIrqLocked = false;
void	 (*fakeOnAdvance)(void) = nullptr;

void fakeAdvance(uint32_t cycles)
{
	static bool busy = false;
	fakeCycles += cycles;
	if (busy || (fakeOnAdvance == nullptr)) return;
	busy = true;
	try { fakeOnAdvance(); } catch (...) { busy = false; throw; }
	busy = false;
}

void (*fakeBeforeIrqLock)(void) = nullptr;
int	 fakeIrqSections = 0;

uint32_t DisableGlobalIRQ(void)
{
	const uint32_t before = fakeIrqLocked ? 1U : 0U;
	if (!fakeIrqLocked)
	{
		if (void (*interrupt)(void) = fakeBeforeIrqLock) { fakeBeforeIrqLock = nullptr; interrupt(); }
		fakeIrqSections++;
	}
	fakeIrqLocked = true;
	return before;
}

void EnableGlobalIRQ(uint32_t primask) { fakeIrqLocked = (primask != 0U); }

// ---------------------------------------------------------------- GPIO
GPIO_Type fakeGpio[5];
void (*fakeOnGpio)(GPIO_Type*, uint32_t, uint32_t) = nullptr;

void GPIO_Type::change(uint32_t value)
{
	const uint32_t before = this->DR;
	this->DR = value;
	if ((before != value) && (fakeOnGpio != nullptr)) fakeOnGpio(this, before, value);
}

void GPIO_PinWrite(GPIO_Type* gpio, uint32_t pin, uint8_t value)
{
	if (value) gpio->DR_SET = 1U << pin; else gpio->DR_CLEAR = 1U << pin;
}

uint32_t GPIO_PinRead(GPIO_Type* gpio, uint32_t pin) { return (gpio->DR >> pin) & 1U; }

void GPIO_PinInit(GPIO_Type* gpio, uint32_t pin, const gpio_pin_config_t* config)
{
	// Reihenfolge wie im SDK (drivers/fsl_gpio.c): erst der Pegel, dann die Richtung
	if (config->direction == kGPIO_DigitalOutput)
	{
		GPIO_PinWrite(gpio, pin, config->outputLogic);
		gpio->GDIR |= 1U << pin;
		if (fakeOnGpio != nullptr) fakeOnGpio(gpio, gpio->DR, gpio->DR);
	}
	else
	{
		gpio->GDIR &= ~(1U << pin);
	}
}

// ---------------------------------------------------------------- DWT, SRC
#define ACCESS_CYCLES 20U										// ein Registerzugriff

FakeDwt fakeDwt = {DWT_CTRL_CYCCNTENA_Msk,
				   {[]() -> uint32_t { fakeAdvance(ACCESS_CYCLES); return (uint32_t)fakeCycles; }, [](uint32_t) {}}};

uint32_t fakeSrsr = 0;
FakeSrc fakeSrc = {{[]() -> uint32_t { return fakeSrsr; }, [](uint32_t v) { fakeSrsr &= ~v; }}};

// ---------------------------------------------------------------- RTWDOG
FakeRtwdog fakeRtwdog;

double FakeRtwdog::tickHz() const
{
	const uint32_t clk = (cs & RTWDOG_CS_CLK_MASK) >> RTWDOG_CS_CLK_SHIFT;
	const double hz = (clk == 0U) ? busHz : (clk == 1U) ? lpoHz : 0.0;
	return (cs & RTWDOG_CS_PRES_MASK) ? hz / 256.0 : hz;
}

double FakeRtwdog::timeoutMs() const { return (tickHz() > 0.0) ? 1000.0 * toval / tickHz() : INFINITY; }

uint32_t FakeRtwdog::count() const
{
	return enabled() ? (uint32_t)((double)(fakeCycles - countStart) * tickHz() / FAKE_CPU_HZ) : 0U;
}

void FakeRtwdog::poll()
{
	if (!fired && enabled() && (count() >= toval))
	{
		fired = true;
		firedAt = fakeCycles;
	}
}

static uint32_t csRead(void)
{
	fakeAdvance(ACCESS_CYCLES);
	fakeRtwdog.poll();
	return fakeRtwdog.cs | (fakeRtwdog.unlocked ? RTWDOG_CS_ULK_MASK : 0U);
}

static void csWrite(uint32_t v)
{
	FakeRtwdog& w = fakeRtwdog;
	if (!w.unlocked) { w.illegalWrites++; return; }
	w.unlocked = false;
	const int number = w.configs++;
	const bool rejected = (w.rejectFromConfig >= 0) && (number >= w.rejectFromConfig) &&
						  ((w.acceptFromConfig < 0) || (number < w.acceptFromConfig));
	if (rejected) { w.cs &= ~RTWDOG_CS_RCS_MASK; return; }
	w.cs = (v & ~(RTWDOG_CS_ULK_MASK | RTWDOG_CS_FLG_MASK)) | RTWDOG_CS_RCS_MASK;
	w.countStart = fakeCycles;
}

static uint32_t cntRead(void)
{
	fakeAdvance(ACCESS_CYCLES);
	fakeRtwdog.poll();
	return fakeRtwdog.count();
}

static void cntWrite(uint32_t v)
{
	FakeRtwdog& w = fakeRtwdog;
	const bool cmd32 = (w.cs & RTWDOG_CS_CMD32EN_MASK) != 0U;
	w.poll();
	if (cmd32 && (v == 0xB480A602U)) { w.countStart = fakeCycles; w.refreshes++; return; }
	if (cmd32 && (v == 0xD928C520U)) { w.unlocked = w.unlockWorks; return; }
	if (!cmd32 && (v == 0xC520U)) { w.unlockStep = 1; return; }
	if (!cmd32 && (v == 0xD928U) && (w.unlockStep == 1)) { w.unlockStep = 0; w.unlocked = w.unlockWorks; return; }
	w.illegalWrites++;
}

FakeRtwdogRegs fakeRtwdogRegs = {
	{csRead, csWrite},
	{cntRead, cntWrite},
	{[]() -> uint32_t { return fakeRtwdog.toval; },
	 [](uint32_t v) { if (fakeRtwdog.unlocked) fakeRtwdog.toval = v & 0xFFFFU; else fakeRtwdog.illegalWrites++; }},
	{[]() -> uint32_t { return fakeRtwdog.win; },
	 [](uint32_t v) { if (fakeRtwdog.unlocked) fakeRtwdog.win = v; else fakeRtwdog.illegalWrites++; }}};

// ---------------------------------------------------------------- eDMA (abgespielt wird in dma_player.cpp)
DMA_Type fakeDma0;
uint32_t fakePitTicks = 0;
bool	 fakeDmaIrqPending = false;
bool	 fakeDmaIrqEnabled = false;
