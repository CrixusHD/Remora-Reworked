// Baut gültige WRITEs des Freigabeprotokolls (protokollentwurf.md, Abschnitt 1) mit den Nummern aus dem Stand des Boards,
// damit die Tests der Firmware es freigeben können: erst "alles aus", dann "ein", dann die Sollwerte. Das ist nur eine
// Abkürzung (kein READ, keine Bestätigung, keine Grenzen). Den Ablauf der HAL-Komponente prüft tests/gemeinsam/.
#pragma once
#include <cstring>
#include "extern.h"

// Zeitlimit bei 1 kHz: 5 Servo-Takte ohne WRITE sind erlaubt, der sechste beendet die Freigabe. Bewusst eine feste Zahl.
constexpr int TIMEOUT_TICKS = 5;

namespace fakeLink
{
	constexpr uint32_t BOOT_ID = 0xB0071D01U;
	inline rxData_t command;				// Sollwerte, die LinuxCNC gerade sendet
	inline uint32_t writeNo = 0;
	constexpr commsSender_t PC = {0x0B0A0A0AU, 27181U};

	inline txData_t boardNow(void)
	{
		txData_t d;
		memset(d.txBuffer, 0, sizeof(d.txBuffer));
		comms->getState(d);
		return d;
	}

	inline rxData_t makeWrite(bool enable, const txData_t& seen)
	{
		rxData_t w;
		memset(w.rxBuffer, 0, sizeof(w.rxBuffer));
		if (enable) memcpy(w.rxBuffer, command.rxBuffer, sizeof(w.rxBuffer));
		w.header = PRU_WRITE;
		w.writeNo = ++writeNo;
		w.seq = (uint8_t)writeNo;
		w.protoVersion = PROTO_VERSION;
		w.flags = enable ? WRITE_FLAG_ENABLE : 0U;
		w.bootId = seen.bootId;
		w.releaseId = seen.releaseId;
		return w;
	}
	inline rxData_t makeWrite(bool enable) { return makeWrite(enable, boardNow()); }

	inline bool deliver(const rxData_t& w, const commsSender_t& from = PC) { return comms->writeReceived(w.rxBuffer, sizeof(w.rxBuffer), from); }

	// das nächste WRITE auf dem Weg zur Freigabe oder zum Halten der Freigabe; Rückgabe: angenommen
	inline bool send(void) { return deliver(makeWrite(boardNow().boardState != BOARD_WAITING)); }

	// Start des Boards wie in main(), alle Sollwerte 0. Danach fehlt noch ein Servo-Takt bis BOARD_WAITING.
	inline void startBoard(void)
	{
		memset(command.rxBuffer, 0, sizeof(command.rxBuffer));
		comms->setBootId(BOOT_ID);
		comms->start();
	}
}
