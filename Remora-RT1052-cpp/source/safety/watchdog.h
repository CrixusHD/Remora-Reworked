#ifndef SAFETY_WATCHDOG_H
#define SAFETY_WATCHDOG_H

#include <cstdint>

#include "../modules/module.h"

/*
 * Dead man's switch for the DMA stepgen (review finding K3).
 *
 * The eDMA plays the two step buffers on its own. Only the DMA interrupt clears / refills them, so if that interrupt
 * stops running (lockup, endless loop in a fault or default handler, a higher priority interrupt hanging, interrupts
 * disabled for too long) the axes would keep moving with the last speed for ever.
 *
 * The RTWDOG (WDOG3) resets the whole chip - including the eDMA, the PIT and the GPIOs - when it is not refreshed in
 * time. It is refreshed by the SafetyWatchdog module in the servo thread, and only while
 *   - the DMA stepgen is stopped, or
 *   - the DMA stepgen is running AND its interrupt has completed at least one buffer since the last refresh.
 * A core lockup stops the servo thread as well, so every failure mode ends in a reset.
 * Main loop liveness (review B1): the refresh also needs the main loop heartbeat (g_mainLoopHeartbeat) to have changed
 * within MAIN_LOOP_TIMEOUT_MS. A hanging main loop (lwIP, a driver busy wait) stops the motion anyway (no packets ->
 * comms status false), but without this the board would never recover; now it resets and LinuxCNC can reconnect.
 *
 * Timeout: WATCHDOG_TIMEOUT_MS. With the 1 ms buffer period at most ~WATCHDOG_TIMEOUT_MS of stale steps can be
 * output before the reset. The counter clock is calibrated against the CPU cycle counter at start, so the timeout
 * does not depend on assumptions about the RTWDOG clock tree.
 * The watchdog is frozen while a debugger halts the core (CS[DBG] = 0). A fault halts the core only in the Debug build,
 * the Release build always resets (semihost_hardfault.c).
 */

#define WATCHDOG_TIMEOUT_MS		10U

// longest time the main loop may block without the board being reset (blocking printf in ST_RESET ~15 ms,
// DMA::stopDMA() <= 5 ms)
#define MAIN_LOOP_TIMEOUT_MS	500U

// incremented once per main loop pass (remora-rt1052.cpp), checked by SafetyWatchdog in the servo thread
extern volatile uint32_t g_mainLoopHeartbeat;

// configure, calibrate and start the RTWDOG (needs the DWT cycle counter to be running). Returns true only if it runs
// with the requested timeout. Otherwise a message is printed and it is left disabled. If the RTWDOG refuses even that,
// it keeps counting with a longer timeout and is still refreshed (no reset loop), but it is not the requested protection.
// The caller must not release the board then (comms->lock(), LinuxCNC gets PRU_ESTOP).
bool watchdogStart(uint32_t timeout_ms);

// disable the watchdog. Returns false if the RTWDOG did not confirm it: it may still count, refreshing goes on.
bool watchdogStop(void);

// config upload: switch to a long timeout (LPO clock, max. ~2 s) instead of disabling the watchdog. The servo thread
// is stopped then, the caller must refresh (main loop, between flash sector operations). The clock is measured for 2 ms,
// refreshes are ignored meanwhile (the servo thread may still run).
bool watchdogLongTimeout(uint32_t timeout_ms);
#define WATCHDOG_UPLOAD_TIMEOUT_MS	1500U

// refresh, safe to call from any context (single 32 bit write)
void watchdogRefresh(void);

bool watchdogIsRunning(void);

// print the reset cause (SRC_SRSR) once at boot and clear it, returns the SRSR value
uint32_t printResetCause(void);


class SafetyWatchdog : public Module
{
	private:

		uint32_t lastPeriod = 0;
		uint32_t lastHeartbeat = 0;
		uint32_t mainStallTicks = 0;		// servo periods without a main loop pass
		uint32_t mainStallMaxTicks = 0;		// MAIN_LOOP_TIMEOUT_MS in servo periods

	public:

		SafetyWatchdog(void);
		virtual void update(void);
};

#endif
