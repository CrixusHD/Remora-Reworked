// Board-Seite des gemeinsamen Tests: ethernet.cpp, RemoraComms.cpp, der Software-Stepgen und DigitalPin aus der Firmware,
// unverändert. Nachgebildet sind lwIP und die Teile von main(), die RemoraComms anlegen und starten.
#pragma once
#include <cstdint>
#include <vector>
#include "extern.h"

namespace fw
{
	constexpr int TICKS_PER_MS = PRU_BASEFREQ / PRU_SERVOFREQ;	// Base-Takte je Servo-Takt

	struct Start
	{
		uint32_t bootId;
		uint8_t	 resetCause = RESET_POWER_ON;
		uint8_t	 lateFills = 0;
		uint8_t	 lockReason = LOCK_NONE;	// diesen Fehler findet main() in der Konfiguration ...
		uint8_t	 lockModule = 0;			// ... bei diesem Modul
	};

	void powerOff(void);					// alle Ausgänge low, nichts läuft
	void boot(const Start& start);			// RAM gelöscht, Module angelegt, Netz an, Freigabe noch nicht gestartet
	void setupDone(void);					// comms->start()
	void tick(void);						// ein Base-Takt (25 us), jeder 40. davor der Servo-Takt

	// ein Paket an den UDP-Port 27181; leer = keine Antwort
	std::vector<uint8_t> receive(const std::vector<uint8_t>& packet);
}
