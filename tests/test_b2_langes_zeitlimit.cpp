// Befund B-2: läuft der Servo-Thread noch, füttert er während der Messung des LPO-Takts. Das lange Zeitlimit für den
// Upload wird dann zu kurz oder abgelehnt. In der Firmware ruft tftpserver.cpp watchdogLongTimeout() genau so auf.
#include "fakes/watchdog_rig.h"
#include "fakes/dma_player.h"

int main()
{
	int refused = 0, tooShort = 0, good = 0;
	double shortest = 1e9;
	for (int phase = 0; phase < 40; phase++)					// Lage des Servo-Takts zum Aufruf
	{
		freshWatchdog();
		dmaPlayer::init();
		CHECK(watchdogStart(WATCHDOG_TIMEOUT_MS), "Start fehlgeschlagen");
		newServoThread();
		dmaPlayer::onServo = [] { g_mainLoopHeartbeat = g_mainLoopHeartbeat + 1; servoThread->run(); };
		dmaPlayer::run(5000 + phase * 25);

		const bool accepted = watchdogLongTimeout(WATCHDOG_UPLOAD_TIMEOUT_MS);
		const double ms = fakeRtwdog.timeoutMs();
		CHECK(watchdogIsRunning() && fakeRtwdog.enabled() && !fakeRtwdog.fired, "Phase %d: RTWDOG läuft nicht", phase);
		CHECK(ms <= WATCHDOG_UPLOAD_TIMEOUT_MS * 1.4, "Phase %d: Zeitlimit %.0f ms zu lang, das ist nicht B-2", phase, ms);
		if (!accepted) refused++;
		else if (ms < WATCHDOG_UPLOAD_TIMEOUT_MS * 0.95) { tooShort++; if (ms < shortest) shortest = ms; }
		else good++;
		dmaPlayer::onServo = nullptr;
		fakeOnAdvance = nullptr;
	}
	INFO("40 Aufrufe bei laufendem Servo-Thread, Soll %u ms: %d richtig, %d zu kurz, %d abgelehnt", WATCHDOG_UPLOAD_TIMEOUT_MS,
		 good, tooShort, refused);
	if (tooShort) INFO("kürzestes Zeitlimit %.0f ms", shortest);
	return resultKnownBug("B-2", (tooShort + refused) > 0);
}
