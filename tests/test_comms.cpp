// Freigabe in RemoraComms: jede Zeile der Zustandstabelle (protokollentwurf.md, Abschnitt 2), Zeitlimit, alte und doppelte
// WRITEs, Sperre, Statusanzeige.
#include "fakes/link.h"
#include "check.h"
#include <cmath>

using namespace fakeLink;

static void servoTicks(int n) { for (int i = 0; i < n; i++) comms->runModule(); }
static bool ledOn() { return (GPIO3->DR & 1U) == 0U; }		// P3_00, leuchtet bei low
static int state() { return boardNow().boardState; }

// nichts vom letzten Paket ist übrig
static bool commandsZero()
{
	for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++) if (rxData.rxBuffer[i] != 0U) return false;
	return true;
}

// Board im gewünschten Zustand, writeNo beginnt bei first
static void boot(int wanted, uint32_t first = 1000U)
{
	for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++) rxData.rxBuffer[i] = 0;
	delete comms;
	comms = new RemoraComms();
	writeNo = first - 1U;
	startBoard();
	for (int j = 0; j < JOINTS; j++) command.jointFreqCmd[j] = 1000 * (j + 1);
	for (int v = 0; v < VARIABLES; v++) command.setPoint[v] = 1.5f;
	command.jointEnable = 0x3F;
	command.outputs = 0xFFFFFFFFU;
	servoTicks(1);
	if (wanted >= BOARD_READY) CHECK(deliver(makeWrite(false)), "Nullkommando abgelehnt");
	if (wanted >= BOARD_RELEASED) CHECK(deliver(makeWrite(true)), "Freigabe abgelehnt");
	CHECK(state() == wanted, "Voraussetzung: Zustand %d statt %d", state(), wanted);
}

// ---------------------------------------------------------------- Start
static void start()
{
	delete comms;
	comms = new RemoraComms();
	CHECK((state() == BOARD_INVALID) && !comms->getStatus() && !ledOn() && !comms->inUse(), "nach dem Anlegen nicht im Startzustand");
	servoTicks(20);
	CHECK(state() == BOARD_INVALID, "ohne start() Zustand %d", state());

	// vor start() wirkt kein WRITE
	comms->setBootId(BOOT_ID);
	CHECK(!deliver(makeWrite(false)) && !deliver(makeWrite(true)) && (state() == BOARD_INVALID), "WRITE wirkt vor dem Start");

	// ohne Servo-Thread gibt es kein Zeitlimit, also auch keinen Zustand 1
	comms->start();
	CHECK(state() == BOARD_INVALID, "Zustand %d ohne Servo-Takt", state());
	servoTicks(1);
	CHECK((state() == BOARD_WAITING) && !comms->isLocked(), "Zustand %d nach dem Start", state());
	servoTicks(1000);
	CHECK((state() == BOARD_WAITING) && (boardNow().releaseId == 0U), "Warten bleibt nicht stehen");

	// Kennung fehlt: gesperrt, nichts gibt frei, auch nicht ein WRITE mit Kennung 0
	comms = new RemoraComms();
	comms->start();
	CHECK((state() == BOARD_LOCKED) && (boardNow().lockReason == 18) && (boardNow().lockModule == 0), "ohne Kennung nicht gesperrt");
	for (int i = 0; i < 20; i++) { CHECK(!send() && !deliver(makeWrite(false)), "ohne Kennung angenommen"); servoTicks(1); }
	CHECK(!comms->getStatus() && commandsZero(), "ohne Kennung freigegeben");

	// kein Watchdog: der erste Grund bleibt, auch wenn dazu die Kennung fehlt
	comms = new RemoraComms();
	comms->lock(LOCK_NO_WATCHDOG);
	comms->start();
	servoTicks(3);
	CHECK((state() == BOARD_LOCKED) && (boardNow().lockReason == 16), "Grund %d statt 16", boardNow().lockReason);
}

// ---------------------------------------------------------------- Zustand 1
static void waiting()
{
	boot(BOARD_WAITING);
	CHECK(!deliver(makeWrite(true)) && (state() == BOARD_WAITING) && commandsZero(), "1 + ENABLE: angenommen");
	CHECK(!comms->inUse(), "1: belegt");

	// DMA-Stepgen läuft noch: kein neuer Anlauf, das Board gilt als belegt
	comms->setStepDmaStopped(false);
	CHECK(!deliver(makeWrite(false)) && (state() == BOARD_WAITING) && comms->inUse(), "1, DMA läuft: Nullkommando angenommen");
	comms->setStepDmaStopped(true);
	CHECK(!comms->inUse(), "DMA steht, noch belegt");
	CHECK(deliver(makeWrite(false)) && (state() == BOARD_READY) && commandsZero(), "1 + Nullkommando: nicht bereit");
	CHECK(!comms->getStatus() && !ledOn() && comms->inUse(), "2: Status an oder nicht belegt");

	// das Nullkommando setzt den Anfangswert von writeNo, auch rückwärts (neue HAL-Komponente beginnt von vorn)
	boot(BOARD_WAITING, 5000U);
	writeNo = 2U;
	CHECK(deliver(makeWrite(false)) && deliver(makeWrite(true)) && deliver(makeWrite(true)), "Anfangswert von writeNo nicht übernommen");

	// genauso nach einer Freigabe: LinuxCNC startet neu, das Board läuft weiter
	boot(BOARD_RELEASED, 5000U);
	CHECK(deliver(makeWrite(true)) && (rxData.writeNo == 5002U), "Voraussetzung: letztes WRITE %u", (unsigned)rxData.writeNo);
	writeNo = 0U;
	CHECK(!deliver(makeWrite(false)) && !deliver(makeWrite(true)) && comms->getStatus(), "kleinere writeNo gilt schon während der alten Freigabe");
	servoTicks(TIMEOUT_TICKS + 2);
	CHECK((state() == BOARD_WAITING) && commandsZero(), "Voraussetzung: alte Freigabe zu Ende");
	writeNo = 0U;
	CHECK(deliver(makeWrite(false)) && (state() == BOARD_READY), "Nullkommando der neuen HAL abgelehnt");
	CHECK(deliver(makeWrite(true)) && comms->getStatus() && commandsZero(), "Freigabe der neuen HAL abgelehnt");
	CHECK(deliver(makeWrite(true)) && (rxData.writeNo == 3U) && (rxData.jointEnable == 0x3F), "Werte der neuen HAL nicht übernommen");
}

// ---------------------------------------------------------------- Zustand 2
static void ready()
{
	boot(BOARD_READY);
	for (int i = 0; i < 100; i++)		// hält sich mit Nullkommandos, auch einen Takt vor Ablauf
	{
		servoTicks(TIMEOUT_TICKS + 1);
		CHECK(deliver(makeWrite(false)) && (state() == BOARD_READY) && commandsZero(), "2 + Nullkommando, Durchgang %d", i);
	}
	const uint8_t before = boardNow().releaseId;
	servoTicks(TIMEOUT_TICKS + 1);
	CHECK(state() == BOARD_READY, "2: zu früh abgelaufen");
	servoTicks(1);
	CHECK((state() == BOARD_WAITING) && (boardNow().releaseId == (uint8_t)(before + 1U)), "2: Zeitlimit wirkt nicht");

	// freigebendes WRITE: frei, aber alle Werte noch 0
	boot(BOARD_READY);
	const uint8_t id = boardNow().releaseId;
	CHECK(deliver(makeWrite(true)) && (state() == BOARD_RELEASED) && comms->getStatus(), "2 + ENABLE: nicht frei");
	CHECK(commandsZero() && (boardNow().releaseId == id), "das freigebende WRITE übernimmt Werte");
	servoTicks(1);
	CHECK(comms->getStatus() && ledOn() && commandsZero(), "nach der Freigabe nicht verbunden");

	// wiederholtes Nullkommando gibt nicht frei und verlängert nicht
	boot(BOARD_READY);
	servoTicks(1);
	rxData_t old = makeWrite(false);
	old.writeNo = 1000U;
	for (int i = 0; i < TIMEOUT_TICKS; i++) { CHECK(!deliver(old), "2: doppeltes WRITE angenommen"); servoTicks(1); }
	CHECK(state() == BOARD_READY, "2: zu früh abgelaufen");
	servoTicks(1);
	CHECK(state() == BOARD_WAITING, "2: doppeltes WRITE verlängert");
}

// ---------------------------------------------------------------- Zustand 3
static void released()
{
	boot(BOARD_RELEASED);
	const rxData_t w = makeWrite(true);
	CHECK(deliver(w) && (memcmp((const void*)rxData.rxBuffer, w.rxBuffer, sizeof(w.rxBuffer)) == 0), "3 + ENABLE: Werte nicht übernommen");

	// doppeltes und älteres WRITE: keine Wirkung, auch nicht als Nullkommando
	servoTicks(1);
	rxData_t old = w;
	old.outputs = 7U;
	CHECK(!deliver(old), "3: doppeltes WRITE angenommen");
	old.writeNo = w.writeNo - 1U;
	CHECK(!deliver(old), "3: älteres WRITE angenommen");
	old.flags = 0U;
	CHECK(!deliver(old) && comms->getStatus() && (rxData.outputs == 0xFFFFFFFFU), "3: älteres Nullkommando wirkt");
	for (int i = 0; i < TIMEOUT_TICKS; i++) { CHECK(!deliver(old) && comms->getStatus(), "Durchgang %d", i); servoTicks(1); }
	CHECK(comms->getStatus(), "3: zu früh getrennt");
	servoTicks(1);
	CHECK(!comms->getStatus() && (state() == BOARD_WAITING), "3: doppelte WRITEs verlängern die Freigabe");

	// writeNo läuft über
	boot(BOARD_RELEASED, 0xFFFFFFFEU);
	for (int i = 0; i < 5; i++) CHECK(deliver(makeWrite(true)) && comms->getStatus(), "Überlauf von writeNo, WRITE %d", i);

	// ENABLE = 0: sofort aus, ohne Servo-Takt
	boot(BOARD_RELEASED);
	deliver(makeWrite(true));
	const uint8_t id = boardNow().releaseId;
	const rxData_t late = makeWrite(true), off = makeWrite(false);
	CHECK(deliver(off) && !comms->getStatus() && (state() == BOARD_WAITING), "3 + ENABLE = 0: noch frei");
	CHECK(commandsZero() && (boardNow().releaseId == (uint8_t)(id + 1U)), "3 + ENABLE = 0: Werte oder Nummer bleiben");
	CHECK(!deliver(late) && !deliver(off) && !comms->getStatus() && commandsZero(), "altes WRITE nach dem Abschalten wirkt");
	servoTicks(1);
	CHECK(!ledOn(), "LED bleibt an");
}

// ENABLE = 0 mit Werten, auch NaN: Es zählt nur das Bit, kein Wert wird übernommen
static void offWithValues()
{
	for (int from : {BOARD_WAITING, BOARD_READY, BOARD_RELEASED})
	{
		boot(from);
		if (from == BOARD_RELEASED) CHECK(deliver(makeWrite(true)) && !commandsZero(), "Voraussetzung: Werte übernommen");
		rxData_t w = makeWrite(true);
		w.flags = 0U;
		w.setPoint[0] = NAN;
		w.setPoint[1] = INFINITY;
		w.jointFreqCmd[2] = INT32_MIN;
		CHECK(deliver(w), "Zustand %d: abgelehnt", from);
		CHECK(!comms->getStatus() && (state() == ((from == BOARD_RELEASED) ? BOARD_WAITING : BOARD_READY)), "Zustand %d: danach %d", from, state());
		CHECK(commandsZero(), "Zustand %d: Werte aus einem WRITE ohne Freigabe übernommen", from);
	}
}

// ---------------------------------------------------------------- Zeitlimit
static void timeLimit()
{
	// TIMEOUT_TICKS Takte ohne Paket sind erlaubt, der nächste trennt
	boot(BOARD_RELEASED);
	deliver(makeWrite(true));
	servoTicks(1);
	servoTicks(TIMEOUT_TICKS);
	CHECK(comms->getStatus(), "zu früh getrennt");
	const uint8_t id = boardNow().releaseId;
	const rxData_t late = makeWrite(true), lateOff = makeWrite(false);
	servoTicks(1);
	CHECK(!comms->getStatus() && !ledOn() && (state() == BOARD_WAITING), "nach %d Takten ohne Paket noch verbunden", TIMEOUT_TICKS + 1);
	CHECK((boardNow().releaseId == (uint8_t)(id + 1U)) && commandsZero(), "Zeitlimit: Nummer oder Werte bleiben");

	// alte WRITEs aus dem Empfangsring (B-3): keines bewegt etwas oder bereitet eine neue Freigabe vor
	for (int i = 0; i < 5; i++)
	{
		CHECK(!deliver(late) && !deliver(lateOff) && (state() == BOARD_WAITING) && commandsZero(), "altes WRITE nach dem Zeitlimit wirkt");
		servoTicks(1);
	}
	CHECK(send() && send() && send() && comms->getStatus() && (rxData.jointEnable == 0x3F), "neue Freigabe nicht möglich");

	// ein Paket kurz vor Ablauf setzt das volle Zeitlimit zurück, beliebig oft
	servoTicks(1);
	for (int i = 0; i < 100; i++)
	{
		servoTicks(TIMEOUT_TICKS);
		CHECK(comms->getStatus() && send(), "Durchgang %d: zu früh getrennt", i);
		servoTicks(1);
	}

	// mehrere Pakete in einem Takt verlängern das Zeitlimit nicht
	for (int i = 0; i < 50; i++) send();
	servoTicks(1 + TIMEOUT_TICKS);
	CHECK(comms->getStatus(), "zu früh getrennt");
	servoTicks(1);
	CHECK(!comms->getStatus(), "Pakete eines Takts wirken länger als eines");

	// lange getrennt: kein Überlauf eines Zählers gibt frei, die Nummer bleibt stehen
	const uint8_t after = boardNow().releaseId;
	for (int i = 0; i < 1000; i++) { servoTicks(1); CHECK((state() == BOARD_WAITING) && (boardNow().releaseId == after), "Takt %d", i); }
}

// B-10: gleiches Zeitlimit in Millisekunden bei jeder Servo-Frequenz, aufgerundet
static void timeLimitAtFrequency()
{
	const struct { uint32_t freq; int allowed; } cases[] = {{250, 2}, {333, 2}, {400, 2}, {500, 3}, {999, 5}, {1000, 5}, {1001, 6}, {2000, 10}, {2222, 12}, {4000, 20}, {1, 1}};
	for (const auto& c : cases)
	{
		servo_freq = c.freq;
		boot(BOARD_RELEASED);
		deliver(makeWrite(true));
		servoTicks(1);
		servoTicks(c.allowed);
		CHECK(comms->getStatus(), "%u Hz: vor %d Takten getrennt", (unsigned)c.freq, c.allowed);
		servoTicks(1);
		CHECK(!comms->getStatus() && commandsZero(), "%u Hz: nach %d Takten noch frei", (unsigned)c.freq, c.allowed + 1);
	}
	servo_freq = PRU_SERVOFREQ;
}

// ---------------------------------------------------------------- B-11: nur der Absender der Verbindung zählt
static void otherSender()
{
	const commsSender_t others[] = {{PC.ip + 1U, PC.port}, {PC.ip, (uint16_t)(PC.port + 1U)}, {PC.ip + 1U, (uint16_t)(PC.port + 1U)}};
	for (const commsSender_t& other : others)
	{
		for (int from : {(int)BOARD_READY, (int)BOARD_RELEASED})
		{
			const bool released = (from == BOARD_RELEASED);			// bereit: der PC sendet weiter Nullkommandos
			boot(from);
			deliver(makeWrite(released));
			servoTicks(1);

			// auch mit allen richtigen Nummern wirkt nichts, auch nicht "aus"
			rxData_t w = makeWrite(true), off = makeWrite(false);
			w.writeNo += 100U;							// ein übernommenes writeNo würde die Pakete des PC abweisen
			off.writeNo += 100U;
			w.outputs = 0x5A5A5A5AU;
			const txData_t before = boardNow();
			rxData_t values;
			for (uint32_t i = 0; i < sizeof(values.rxBuffer); i++) values.rxBuffer[i] = rxData.rxBuffer[i];
			CHECK(!deliver(w, other) && !deliver(off, other), "fremdes WRITE angenommen");
			const txData_t after = boardNow();
			CHECK(memcmp(before.txBuffer, after.txBuffer, sizeof(before.txBuffer)) == 0, "fremdes WRITE ändert den Zustand");
			for (uint32_t i = 0; i < sizeof(values.rxBuffer); i++) CHECK(values.rxBuffer[i] == rxData.rxBuffer[i], "fremdes WRITE ändert Sollwert %u", (unsigned)i);

			// die gültige Verbindung läuft weiter, auch zwischen fremden Paketen
			for (int i = 0; i < 20; i++)
			{
				deliver(makeWrite(true), other);
				CHECK(deliver(makeWrite(released)), "Durchgang %d: WRITE des PC abgelehnt", i);
				servoTicks(1);
				CHECK(state() == from, "Durchgang %d: Zustand %d statt %d", i, state(), from);
			}

			// fremde WRITEs halten sie nicht am Leben
			for (int i = 0; i < TIMEOUT_TICKS; i++) { deliver(makeWrite(true), other); servoTicks(1); }
			CHECK(state() != BOARD_WAITING, "zu früh getrennt");
			deliver(makeWrite(true), other);
			servoTicks(1);
			CHECK((state() == BOARD_WAITING) && commandsZero(), "fremde WRITEs verlängern das Zeitlimit");

			// danach darf jeder die nächste Verbindung beginnen, dann ist der alte Absender der fremde
			CHECK(deliver(makeWrite(false), other) && deliver(makeWrite(true), other) && comms->getStatus(), "neuer Absender nach dem Zeitlimit abgelehnt");
			CHECK(!deliver(makeWrite(true)) && comms->getStatus(), "alter Absender wirkt noch");
		}
	}

	// auch nach einem geordneten Ende
	boot(BOARD_RELEASED);
	CHECK(deliver(makeWrite(false)) && (state() == BOARD_WAITING), "Ende der Freigabe");
	CHECK(deliver(makeWrite(false), others[0]) && deliver(makeWrite(true), others[0]), "neuer Absender nach dem Ende abgelehnt");
}

// Der Servo-Interrupt mit dem Zeitlimit kommt zwischen dem Empfang und der Prüfung: das WRITE darf nicht mehr wirken.
static void timeoutBeforeTakeOver()
{
	for (bool enable : {true, false})
	{
		boot(BOARD_RELEASED);
		deliver(makeWrite(true));
		servoTicks(1 + TIMEOUT_TICKS);
		CHECK(comms->getStatus(), "Voraussetzung: noch frei");
		const rxData_t w = makeWrite(enable);
		fakeBeforeIrqLock = [] { comms->runModule(); };
		const int before = fakeIrqSections;
		const bool accepted = deliver(w);
		CHECK(!accepted && (state() == BOARD_WAITING) && commandsZero(), "WRITE wirkt nach dem Zeitlimit");
		CHECK(fakeIrqSections == before + 2, "%d Abschnitte statt 2 (Zeitlimit, WRITE)", fakeIrqSections - before);
	}

	// Prüfen, Übernehmen, Zustandswechsel und Zeitzähler: ein einziger Abschnitt
	for (int from : {BOARD_WAITING, BOARD_READY, BOARD_RELEASED})
	{
		for (bool enable : {true, false})
		{
			boot(from);
			const rxData_t w = makeWrite(enable);
			const int before = fakeIrqSections;
			deliver(w);
			CHECK((fakeIrqSections == before + 1) && !fakeIrqLocked, "Zustand %d: %d Abschnitte", from, fakeIrqSections - before);
		}
	}
}

// ---------------------------------------------------------------- Prüfung des WRITE
static void rejected()
{
	for (int from : {BOARD_WAITING, BOARD_READY, BOARD_RELEASED})
	{
		for (int fault = 0; fault < 15; fault++)
		{
			boot(from);
			rxData_t w = makeWrite(from != BOARD_WAITING);
			uint32_t len = sizeof(w.rxBuffer);
			switch (fault)
			{
				case 0: w.protoVersion = 0U; break;							// HAL-Komponente vor t2
				case 1: w.protoVersion = PROTO_VERSION + 1U; break;
				case 2: w.bootId = BOOT_ID + 1U; break;						// WRITE von vor dem Neustart
				case 3: w.bootId = 0U; break;
				case 4: w.releaseId = (uint8_t)(w.releaseId - 1U); break;
				case 5: len = WRITE_MIN_LEN - 1U; break;
				case 6: len = sizeof(w.rxBuffer) + 1U; break;
				case 14: w.flags = 0xFEU; break;								// reservierte Bits ohne ENABLE
				default: w.flags |= (uint8_t)(1U << (fault - 6)); break;	// 7 bis 13: reserviertes Bit 1 bis 7
			}
			uint8_t packet[BUFFER_SIZE + 1] = {0};
			memcpy(packet, w.rxBuffer, sizeof(w.rxBuffer));
			CHECK(!comms->writeReceived(packet, len, PC) && (state() == from) && commandsZero(), "Zustand %d, Fehler %d: angenommen", from, fault);
			if (from == BOARD_WAITING) continue;
			servoTicks(1);
			for (int i = 0; i < TIMEOUT_TICKS + 1; i++) { comms->writeReceived(packet, len, PC); servoTicks(1); }
			CHECK(state() == BOARD_WAITING, "Zustand %d, Fehler %d: verlängert die Freigabe", from, fault);
		}
	}
	boot(BOARD_RELEASED);
	const rxData_t w = makeWrite(true);
	CHECK(comms->writeReceived(w.rxBuffer, WRITE_MIN_LEN, PC) && (rxData.outputs == 0xFFFFFFFFU), "kürzestes gültiges WRITE abgelehnt");
}

// ---------------------------------------------------------------- Überlauf der Freigabenummer
static void releaseIdWraps()
{
	boot(BOARD_WAITING);
	for (int i = 1; i <= 600; i++)
	{
		const rxData_t old = makeWrite(false);
		CHECK(send() && send() && send() && comms->getStatus(), "Freigabe %d nicht möglich", i);
		if (i & 1) deliver(makeWrite(false)); else servoTicks(TIMEOUT_TICKS + 2);
		CHECK((state() == BOARD_WAITING) && (boardNow().releaseId == (uint8_t)i), "Freigabe %d: Nummer %d", i, boardNow().releaseId);
		CHECK(!deliver(old), "Freigabe %d: alte Nummer gilt noch", i);
	}
}

// ---------------------------------------------------------------- Sperre
static void locked()
{
	for (int from : {BOARD_WAITING, BOARD_READY, BOARD_RELEASED})
	{
		boot(from);
		if (from == BOARD_RELEASED) { deliver(makeWrite(true)); servoTicks(1); CHECK(ledOn(), "Voraussetzung: verbunden"); }
		comms->lock(LOCK_MODULE_VALUE, 7);
		CHECK((state() == BOARD_LOCKED) && comms->isLocked() && !comms->getStatus() && commandsZero(), "Zustand %d: lock() wirkt nicht sofort", from);
		CHECK((boardNow().lockReason == 7) && (boardNow().lockModule == 7), "Grund oder Modul falsch");
		CHECK(!comms->inUse(), "gesperrt und belegt: kein Upload möglich");

		// kein Paket gibt wieder frei, die Servo-Takte zählen weiter
		const uint32_t ticks = comms->getServoTicks();
		for (int i = 0; i < 1000; i++)
		{
			CHECK(!deliver(makeWrite(i & 1)), "WRITE in der Sperre angenommen");
			servoTicks(1);
			CHECK((state() == BOARD_LOCKED) && !ledOn() && commandsZero(), "Sperre aufgehoben");
		}
		CHECK(comms->getServoTicks() == ticks + 1000U, "Servo-Takte in der Sperre nicht gezählt");

		// der erste Grund bleibt, nur der Upload überschreibt ihn
		comms->lock(LOCK_NO_WATCHDOG);
		CHECK((boardNow().lockReason == 7) && (boardNow().lockModule == 7), "zweiter Grund überschreibt den ersten");
		comms->lock(LOCK_UPLOAD);
		CHECK((boardNow().lockReason == 17) && (boardNow().lockModule == 0), "Upload überschreibt den Grund nicht");
		comms->lock(LOCK_DMA_RUNNING);
		CHECK(boardNow().lockReason == 17, "Grund nach dem Upload überschrieben");
	}

	// DMA lässt sich nicht anhalten: gesperrt, der Upload bleibt möglich
	boot(BOARD_RELEASED);
	comms->setStepDmaStopped(false);
	deliver(makeWrite(false));
	comms->lock(LOCK_DMA_RUNNING);
	CHECK((boardNow().lockReason == 19) && !comms->inUse() && !send(), "Grund 19");
}

static void diagnosis()
{
	boot(BOARD_WAITING);
	CHECK((boardNow().protoVersion == 1) && (boardNow().bootId == BOOT_ID) && (boardNow().resetCause == 0) && (boardNow().lateFills == 0), "Vorgaben");
	comms->setResetCause(RESET_DMA);
	comms->setLateFills(255);
	CHECK((boardNow().resetCause == 3) && (boardNow().lateFills == 255), "Diagnosewerte kommen nicht an");
}

int main()
{
	start();
	waiting();
	ready();
	released();
	offWithValues();
	timeLimit();
	timeLimitAtFrequency();
	otherSender();
	timeoutBeforeTakeOver();
	rejected();
	releaseIdWraps();
	locked();
	diagnosis();
	return result();
}
