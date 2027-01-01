// Gemeinsames der Watchdog-Tests: fabrikneuer RTWDOG und Servo-Thread mit dem echten SafetyWatchdog-Modul.
#pragma once
#include "extern.h"
#include "safety/watchdog.h"
#include "../check.h"

static inline void freshWatchdog(void)
{
	fakeRtwdog = FakeRtwdog();				// erst funktionierende Hardware, damit das Abschalten gelingt
	watchdogStop();							// setzt s_running in watchdog.cpp zurück
	CHECK(!watchdogIsRunning(), "Watchdog lässt sich nicht abschalten");
	fakeRtwdog = FakeRtwdog();
}

static inline void newServoThread(void)
{
	servoThread = new pruThread(GPT2, GPT2_IRQn, servo_freq);
	servoThread->registerModule(new SafetyWatchdog());
}
