#include <cstdio>

#include "MIMXRT1052.h"
#include "fsl_common.h"
#include "fsl_clock.h"

#include "watchdog.h"
#include "../thread/dma.h"
#include "../thread/pruThread.h"
#include "extern.h"


#define RTWDOG_UPDATE_KEY_32		0xD928C520U
#define RTWDOG_REFRESH_KEY_32		0xB480A602U
#define RTWDOG_UNLOCK_KEY_LO		0xC520U
#define RTWDOG_UNLOCK_KEY_HI		0xD928U

#define RTWDOG_CLK_BUS				0U			// CS[CLK] = 00: bus clock
#define RTWDOG_CLK_LPO				1U			// CS[CLK] = 01: LPO clock

// plausible LPO clock in ticks/ms (nominal ~32). Wide on purpose, the oscillator is not precise. Lower limit: even if
// the clock really runs at 32 ticks/ms, a measured 10 still gives WATCHDOG_UPLOAD_TIMEOUT_MS * 10 / 32.8 = ~458 ms, more
// than the longest sector erase (400 ms); there is never more than one erase between two refreshes. Upper limit: 2 x nominal, a timeout is at most twice as long as requested.
#define RTWDOG_LPO_MIN_PER_MS		10U
#define RTWDOG_LPO_MAX_PER_MS		64U

static volatile bool s_running = false;		// started with the requested timeout
static volatile bool s_refresh = false;		// watchdogRefresh() is active: the RTWDOG counts (or may count)


// Unlock + reconfigure in one go. Must be complete within the unlock window, so it runs from RAM with all interrupts
// disabled. CMD32EN is always set: every later refresh / unlock is one single (atomic) 32 bit write.
// Returns true only if the RTWDOG confirmed the new configuration (CS[RCS]) and CS[EN] has the requested state.
AT_QUICKACCESS_SECTION_CODE(static bool rtwdogConfigure(uint32_t cs, uint16_t toval));
static bool rtwdogConfigure(uint32_t cs, uint16_t toval)
{
	const uint32_t primask = DisableGlobalIRQ();

	if ((RTWDOG->CS & RTWDOG_CS_CMD32EN_MASK) != 0U)
	{
		RTWDOG->CNT = RTWDOG_UPDATE_KEY_32;
	}
	else
	{
		RTWDOG->CNT = RTWDOG_UNLOCK_KEY_LO;
		RTWDOG->CNT = RTWDOG_UNLOCK_KEY_HI;
	}
	for (uint32_t i = 0U; (i < 100000U) && ((RTWDOG->CS & RTWDOG_CS_ULK_MASK) == 0U); i++)
	{
	}

	RTWDOG->WIN   = 0U;
	RTWDOG->TOVAL = toval;
	RTWDOG->CS    = cs | RTWDOG_CS_CMD32EN_MASK | RTWDOG_CS_UPDATE_MASK;	// UPDATE: we may reconfigure / stop later

	for (uint32_t i = 0U; (i < 100000U) && ((RTWDOG->CS & RTWDOG_CS_RCS_MASK) == 0U); i++)	// reconfiguration done
	{
	}

	const uint32_t csNow = RTWDOG->CS;
	const bool ok = ((csNow & RTWDOG_CS_RCS_MASK) != 0U) &&
					((csNow & RTWDOG_CS_EN_MASK) == (cs & RTWDOG_CS_EN_MASK)) &&
					(RTWDOG->TOVAL == toval);

	if ((cs & RTWDOG_CS_EN_MASK) != 0U)
	{
		RTWDOG->CNT = RTWDOG_REFRESH_KEY_32;							// start counting from 0
	}

	EnableGlobalIRQ(primask);
	return ok;
}


// counter ticks per millisecond for a given clock source (prescaler /256 for the bus clock, none for the LPO)
// Nobody may refresh in between (the servo thread does so every ms), a refresh sets the counter to 0. The RTWDOG keeps
// running with the longest timeout of this clock (bus / 256: ~100 ms, LPO: ~2 s), it cannot expire within the 2 ms.
static uint32_t rtwdogMeasureTicksPerMs(uint32_t clk, bool prescale)
{
	const uint32_t cs = RTWDOG_CS_EN(1U) | RTWDOG_CS_CLK(clk) | RTWDOG_CS_PRES(prescale ? 1U : 0U);

	const bool refresh = s_refresh;
	s_refresh = false;

	if (!rtwdogConfigure(cs, 0xFFFFU))
	{
		s_refresh = refresh;
		return 0U;													// not configurable -> calibration fails
	}

	const uint32_t cyclesPerMs = SystemCoreClock / 1000U;
	const uint32_t measureMs   = 2U;

	const uint32_t c0 = RTWDOG->CNT;
	const uint32_t t0 = DWT->CYCCNT;
	while ((uint32_t)(DWT->CYCCNT - t0) < (cyclesPerMs * measureMs))
	{
	}
	const uint32_t c1 = RTWDOG->CNT;

	RTWDOG->CNT = RTWDOG_REFRESH_KEY_32;
	s_refresh = refresh;

	return (c1 >= c0) ? ((c1 - c0) / measureMs) : 0U;
}


// measured clock plausible and timeout within the 16 bit counter?
static bool rtwdogTicksUsable(uint32_t clk, uint32_t perMs, uint32_t timeout_ms)
{
	if (perMs < 4U)
	{
		return false;
	}
	if ((clk == RTWDOG_CLK_LPO) && ((perMs < RTWDOG_LPO_MIN_PER_MS) || (perMs > RTWDOG_LPO_MAX_PER_MS)))
	{
		return false;
	}
	return (perMs * timeout_ms) <= 0xFFFFU;
}


// Failed start: leave the RTWDOG off rather than with an unknown timeout. If it cannot be switched off, it still counts
// with the measurement setting and must be refreshed, otherwise it resets the board. Returns the text for the message.
static const char* watchdogLeaveOff(void)
{
	const bool off = rtwdogConfigure(RTWDOG_CS_EN(0U), 0xFFFFU) || ((RTWDOG->CS & RTWDOG_CS_EN_MASK) == 0U);
	s_running = false;
	s_refresh = !off;
	watchdogRefresh();
	return off ? "watchdog NOT started" : "watchdog runs with a WRONG timeout and cannot be switched off";
}


bool watchdogStart(uint32_t timeout_ms)
{
	CLOCK_EnableClock(kCLOCK_Wdog3);

	if ((DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) == 0U)
	{
		printf("Watchdog: DWT cycle counter not running - watchdog NOT started\n");
		return false;
	}

	// 1st choice: bus clock / 256 (typ. a few 100 kHz -> 16 bit TOVAL covers ~100 ms)
	uint32_t clk      = RTWDOG_CLK_BUS;
	bool     prescale = true;
	uint32_t perMs    = rtwdogMeasureTicksPerMs(clk, prescale);

	// fallback: LPO clock without prescaler
	if (!rtwdogTicksUsable(clk, perMs, timeout_ms))
	{
		clk      = RTWDOG_CLK_LPO;
		prescale = false;
		perMs    = rtwdogMeasureTicksPerMs(clk, prescale);
	}

	if (!rtwdogTicksUsable(clk, perMs, timeout_ms))
	{
		const char* state = watchdogLeaveOff();
		printf("Watchdog: clock calibration failed (%lu ticks/ms) - %s\n", (unsigned long)perMs, state);
		return false;
	}

	const uint16_t toval = (uint16_t)(perMs * timeout_ms);
	if (!rtwdogConfigure(RTWDOG_CS_EN(1U) | RTWDOG_CS_CLK(clk) | RTWDOG_CS_PRES(prescale ? 1U : 0U), toval))
	{
		const uint32_t csFailed = RTWDOG->CS;
		const char* state = watchdogLeaveOff();
		printf("Watchdog: reconfiguration not confirmed by the RTWDOG (CS = 0x%08lx) - %s\n",
				(unsigned long)csFailed, state);
		return false;
	}
	s_running = true;
	s_refresh = true;

	printf("Watchdog: started, timeout %lu ms (%lu ticks/ms, clk %lu)\n",
			(unsigned long)timeout_ms, (unsigned long)perMs, (unsigned long)clk);
	return true;
}


// Config upload (review M4): instead of switching the watchdog off, a long timeout from the LPO clock (no prescaler,
// ~32 ticks/ms -> max. ~2 s). A sector erase blocks all interrupts for up to some 100 ms; the TFTP code and the main
// loop refresh in between. Should the flash (or anything else) hang, the chip is reset instead of hanging for ever.
bool watchdogLongTimeout(uint32_t timeout_ms)
{
	if (!s_running)
	{
		return false;										// never started (or calibration failed): leave it off
	}

	const uint32_t perMs = rtwdogMeasureTicksPerMs(RTWDOG_CLK_LPO, false);	// leaves the RTWDOG running (refreshed)
	if (!rtwdogTicksUsable(RTWDOG_CLK_LPO, perMs, timeout_ms))
	{
		// LPO not usable for this timeout: the longest possible one with the clock just measured
		printf("Watchdog: long timeout %lu ms not possible (%lu ticks/ms)\n", (unsigned long)timeout_ms, (unsigned long)perMs);
		if (perMs >= 4U)
		{
			(void)rtwdogConfigure(RTWDOG_CS_EN(1U) | RTWDOG_CS_CLK(RTWDOG_CLK_LPO), 0xFFFFU);
		}
		return false;
	}

	const uint16_t toval = (uint16_t)(perMs * timeout_ms);
	if (!rtwdogConfigure(RTWDOG_CS_EN(1U) | RTWDOG_CS_CLK(RTWDOG_CLK_LPO), toval))
	{
		printf("Watchdog: long timeout not confirmed by the RTWDOG (CS = 0x%08lx)\n", (unsigned long)RTWDOG->CS);
		return false;
	}

	printf("Watchdog: long timeout %lu ms (%lu ticks/ms) for the configuration upload\n",
			(unsigned long)timeout_ms, (unsigned long)perMs);
	return true;
}


bool watchdogStop(void)
{
	if (!s_refresh) return true;

	if (rtwdogConfigure(RTWDOG_CS_EN(0U), 0xFFFFU))
	{
		s_running = false;
		s_refresh = false;
		printf("Watchdog: stopped\n");
		return true;
	}

	// keep s_refresh: the refreshes in watchdogRefresh() must go on as long as the RTWDOG may still count
	printf("Watchdog: stop NOT confirmed by the RTWDOG (CS = 0x%08lx)\n", (unsigned long)RTWDOG->CS);
	return false;
}


void watchdogRefresh(void)
{
	if (s_refresh)
	{
		RTWDOG->CNT = RTWDOG_REFRESH_KEY_32;
	}
}


bool watchdogIsRunning(void)
{
	return s_running;
}


uint32_t printResetCause(void)
{
	const uint32_t srsr = SRC->SRSR;

	printf("Reset cause (SRC_SRSR = 0x%03lx):", (unsigned long)srsr);
	if (srsr & SRC_SRSR_IPP_RESET_B_MASK)        printf(" power-on/reset pin");
	if (srsr & SRC_SRSR_LOCKUP_SYSRESETREQ_MASK) printf(" lockup/software (SYSRESETREQ)");
	if (srsr & SRC_SRSR_CSU_RESET_B_MASK)        printf(" CSU");
	if (srsr & SRC_SRSR_IPP_USER_RESET_B_MASK)   printf(" user reset");
	if (srsr & SRC_SRSR_WDOG_RST_B_MASK)         printf(" WDOG1/2");
	if (srsr & SRC_SRSR_JTAG_RST_B_MASK)         printf(" JTAG");
	if (srsr & SRC_SRSR_JTAG_SW_RST_MASK)        printf(" JTAG SW");
	if (srsr & SRC_SRSR_WDOG3_RST_B_MASK)        printf(" RTWDOG (DMA stepgen dead man's switch!)");
	if (srsr & SRC_SRSR_TEMPSENSE_RST_B_MASK)    printf(" temperature sensor");
	printf("\n");

	SRC->SRSR = srsr;		// write 1 to clear

	return srsr;
}


/***********************************************************************
                SAFETY WATCHDOG MODULE (servo thread)
************************************************************************/

SafetyWatchdog::SafetyWatchdog(void)
{
	printf("Creating the DMA stepgen safety watchdog module\n");
	this->lastPeriod = DMA::period.load(std::memory_order_relaxed);
	this->lastHeartbeat = g_mainLoopHeartbeat;

	// servo_freq is final here (configThreads() ran before loadModules())
	this->mainStallMaxTicks = (MAIN_LOOP_TIMEOUT_MS * servo_freq) / 1000U;
	if (this->mainStallMaxTicks < 2U)
	{
		this->mainStallMaxTicks = 2U;
	}
}


// Runs in the servo thread interrupt (1 kHz). The DMA buffer period is 1 ms as well, so normally DMA::period has
// advanced by 1 between two calls (0 or 2 because of the slightly different clocks - a missed refresh now and then is
// covered by the timeout).
void SafetyWatchdog::update(void)
{
	const uint32_t p = DMA::period.load(std::memory_order_relaxed);

	const bool dmaRunning = (dmaThread != nullptr) && (dmaThread->DMAptr != nullptr) && dmaThread->DMAptr->isRunning();

	// main loop liveness (review B1)
	const uint32_t hb = g_mainLoopHeartbeat;
	if (hb != this->lastHeartbeat)
	{
		this->lastHeartbeat = hb;
		this->mainStallTicks = 0U;
	}
	else if (this->mainStallTicks < this->mainStallMaxTicks)
	{
		this->mainStallTicks++;
	}
	const bool mainLoopAlive = (this->mainStallTicks < this->mainStallMaxTicks);

	if (mainLoopAlive && (!dmaRunning || (p != this->lastPeriod)))
	{
		watchdogRefresh();
	}

	this->lastPeriod = p;
}
