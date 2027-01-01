// watchdog.cpp mit nachgebildetem RTWDOG und DWT-Zähler, dazu die Klasse SafetyWatchdog im Servo-Thread.
#include "fakes/watchdog_rig.h"
#include "fakes/dma_player.h"
#include <cmath>
#include <cstring>

static bool near(double value, double expected, double tolerance) { return fabs(value - expected) <= expected * tolerance; }
static uint32_t clockSource() { return (fakeRtwdog.cs & RTWDOG_CS_CLK_MASK) >> RTWDOG_CS_CLK_SHIFT; }

static void checkOff(const char* name)
{
	CHECK(!watchdogIsRunning(), "%s: gilt als gestartet", name);
	CHECK(!fakeRtwdog.enabled(), "%s: RTWDOG läuft weiter", name);
	const int refreshes = fakeRtwdog.refreshes;
	watchdogRefresh();
	CHECK(fakeRtwdog.refreshes == refreshes, "%s: füttert trotzdem", name);
}

// UART-Meldungen: die Ausgabe bleibt bis zum fflush() im eigenen Puffer stehen und ist dort lesbar
static char uart[1 << 16];
static void clearUart() { fflush(stdout); memset(uart, 0, sizeof(uart)); }
static bool printed(const char* text) { return strstr(uart, text) != nullptr; }

static void start()
{
	freshWatchdog();
	CHECK(watchdogStart(10), "Start fehlgeschlagen");
	CHECK(watchdogIsRunning() && fakeRtwdog.enabled(), "läuft nicht");
	CHECK(clockSource() == 0U, "Taktquelle %u statt Bustakt", (unsigned)clockSource());
	CHECK(near(fakeRtwdog.timeoutMs(), 10.0, 0.01), "Zeitlimit %.3f ms statt 10", fakeRtwdog.timeoutMs());
	CHECK((fakeRtwdog.cs & RTWDOG_CS_UPDATE_MASK) && (fakeRtwdog.cs & RTWDOG_CS_CMD32EN_MASK), "CS 0x%x", (unsigned)fakeRtwdog.cs);
	CHECK(fakeRtwdog.win == 0U, "Fensterbetrieb eingeschaltet");
	CHECK(fakeRtwdog.illegalWrites == 0, "%d unzulässige Registerzugriffe", fakeRtwdog.illegalWrites);
	CHECK(!fakeIrqLocked, "Interrupts bleiben gesperrt");
	INFO("Bustakt/256: %u Takte, %.2f ms", (unsigned)fakeRtwdog.toval, fakeRtwdog.timeoutMs());

	// ohne Füttern läuft er ab, mit Füttern nicht
	for (int i = 0; i < 100; i++) { fakeAdvance(9 * (FAKE_CPU_HZ / 1000U)); fakeRtwdog.poll(); watchdogRefresh(); }
	CHECK(!fakeRtwdog.fired, "läuft trotz Fütterns alle 9 ms ab");
	fakeAdvance(11 * (FAKE_CPU_HZ / 1000U));
	fakeRtwdog.poll();
	CHECK(fakeRtwdog.fired, "läuft ohne Füttern nicht ab");

	// Zeitlimit folgt dem gemessenen Takt, nicht einer Annahme
	freshWatchdog();
	fakeRtwdog.busHz = 66000000U;
	CHECK(watchdogStart(10) && near(fakeRtwdog.timeoutMs(), 10.0, 0.01), "66 MHz: Zeitlimit %.3f ms", fakeRtwdog.timeoutMs());

	// Startzustand ohne CMD32EN: Entsperren mit zwei 16-Bit-Zugriffen
	freshWatchdog();
	fakeRtwdog.cs = RTWDOG_CS_UPDATE_MASK;
	CHECK(watchdogStart(10) && (fakeRtwdog.illegalWrites == 0), "Start ohne CMD32EN fehlgeschlagen");
}

static void clockFallback()
{
	// Bustakt steht
	freshWatchdog();
	fakeRtwdog.busHz = 0U;
	CHECK(watchdogStart(200), "Start mit LPO fehlgeschlagen");
	CHECK((clockSource() == 1U) && !(fakeRtwdog.cs & RTWDOG_CS_PRES_MASK), "CS 0x%x: nicht LPO ohne Vorteiler", (unsigned)fakeRtwdog.cs);
	CHECK(near(fakeRtwdog.timeoutMs(), 200.0, 0.05), "Zeitlimit %.2f ms statt 200", fakeRtwdog.timeoutMs());
	INFO("Rückfall auf LPO: %u Takte, %.1f ms", (unsigned)fakeRtwdog.toval, fakeRtwdog.timeoutMs());

	// Zeitlimit passt mit dem Bustakt nicht in 16 Bit
	freshWatchdog();
	CHECK(watchdogStart(500) && (clockSource() == 1U), "500 ms: Taktquelle %u", (unsigned)clockSource());
	CHECK(near(fakeRtwdog.timeoutMs(), 500.0, 0.05), "Zeitlimit %.2f ms statt 500", fakeRtwdog.timeoutMs());
}

static void startFailures()
{
	freshWatchdog();
	fakeDwt.CTRL = 0U;
	CHECK(!watchdogStart(10), "startet ohne DWT-Zähler");
	CHECK(fakeRtwdog.configs == 0, "RTWDOG ohne Zeitbasis verstellt");
	fakeDwt.CTRL = DWT_CTRL_CYCCNTENA_Msk;
	checkOff("DWT steht");

	freshWatchdog();
	fakeRtwdog.busHz = 0U;
	fakeRtwdog.lpoHz = 0U;
	CHECK(!watchdogStart(10), "startet ohne Takt");
	checkOff("kein Takt");

	freshWatchdog();
	CHECK(!watchdogStart(3000), "nimmt ein Zeitlimit an, das nicht in den Zähler passt");
	checkOff("Zeitlimit zu lang");

	freshWatchdog();
	fakeRtwdog.unlockWorks = false;
	CHECK(!watchdogStart(10), "startet, obwohl das Entsperren scheitert");
	checkOff("gesperrt");
	CHECK(!fakeIrqLocked, "Interrupts bleiben gesperrt");

	// Messung gelingt, die endgültige Einstellung wird nicht übernommen, das Abschalten danach schon
	freshWatchdog();
	fakeRtwdog.rejectFromConfig = 1;
	fakeRtwdog.acceptFromConfig = 2;
	clearUart();
	CHECK(!watchdogStart(10), "meldet Erfolg, obwohl die Einstellung nicht übernommen wurde");
	checkOff("einmal abgelehnt");
	CHECK(printed("NOT started"), "keine Meldung, dass er nicht gestartet ist");
}

// P2-2: Abschalten geht nach der abgelehnten Einstellung auch nicht mehr. Der RTWDOG läuft mit der Messeinstellung weiter.
// Er muss gefüttert werden, sonst startet das Board neu, und die Meldung darf nicht "NOT started" behaupten.
static void startRejected()
{
	for (int lpo = 0; lpo < 2; lpo++)			// Einstellung mit Bustakt abgelehnt, bzw. Messung mit LPO unbrauchbar
	{
		freshWatchdog();
		if (lpo) { fakeRtwdog.busHz = 0U; fakeRtwdog.lpoHz = 5000U; }
		fakeRtwdog.rejectFromConfig = lpo ? 2 : 1;
		clearUart();
		CHECK(!watchdogStart(10), "LPO %d: meldet Erfolg, obwohl die Einstellung nicht übernommen wurde", lpo);
		CHECK(!watchdogIsRunning(), "LPO %d: gilt als gestartet", lpo);
		CHECK(fakeRtwdog.enabled(), "LPO %d: Voraussetzung fehlt, RTWDOG ist aus", lpo);
		CHECK(!printed("NOT started") && printed("cannot be switched off"), "LPO %d: falsche Meldung", lpo);

		for (int ms = 0; ms < 20000; ms++) { fakeAdvance(FAKE_CPU_HZ / 1000U); fakeRtwdog.poll(); watchdogRefresh(); }
		CHECK(!fakeRtwdog.fired, "LPO %d: Neustart trotz Fütterns", lpo);

		CHECK(!watchdogLongTimeout(WATCHDOG_UPLOAD_TIMEOUT_MS), "LPO %d: langes Zeitlimit ohne Start", lpo);
		CHECK(!watchdogStop(), "LPO %d: meldet aus, obwohl er läuft", lpo);
		fakeRtwdog.rejectFromConfig = -1;
		CHECK(watchdogStop(), "LPO %d: lässt sich nicht mehr abschalten", lpo);
		checkOff("nach P2-2 abgeschaltet");
	}
}

// Taktmessung mit dem LPO: ein ungenauer Oszillator ist erlaubt, ein unmöglicher Wert nicht
static void lpoLimits()
{
	for (uint32_t hz : {5000U, 9000U, 11000U, 20000U, 32000U, 32768U, 45000U, 60000U, 70000U})
	{
		const bool plausible = (hz >= 11000U) && (hz <= 60000U);
		freshWatchdog();
		fakeRtwdog.busHz = 0U;
		fakeRtwdog.lpoHz = hz;
		CHECK(watchdogStart(200) == plausible, "Start mit LPO %u Hz", (unsigned)hz);
		if (!plausible) checkOff("LPO unplausibel");
		else CHECK(near(fakeRtwdog.timeoutMs(), 200.0, 0.1), "LPO %u Hz: Zeitlimit %.1f ms", (unsigned)hz, fakeRtwdog.timeoutMs());

		freshWatchdog();
		fakeRtwdog.lpoHz = hz;
		CHECK(watchdogStart(10), "Start mit Bustakt");
		const bool fits = plausible && (hz < 43000U);		// 1,5 s in 16 Bit
		CHECK(watchdogLongTimeout(WATCHDOG_UPLOAD_TIMEOUT_MS) == fits, "langes Zeitlimit mit LPO %u Hz", (unsigned)hz);
		if (fits) CHECK(near(fakeRtwdog.timeoutMs(), WATCHDOG_UPLOAD_TIMEOUT_MS, 0.1), "LPO %u Hz: %.0f ms", (unsigned)hz, fakeRtwdog.timeoutMs());
		CHECK(watchdogIsRunning() && !fakeRtwdog.fired, "LPO %u Hz: Schutz weg", (unsigned)hz);
	}
}

static void stop()
{
	freshWatchdog();
	CHECK(watchdogStart(10), "Start fehlgeschlagen");
	watchdogStop();
	checkOff("nach watchdogStop()");

	// Abschalten nicht bestätigt: es muss weiter gefüttert werden, sonst startet das Board neu
	freshWatchdog();
	CHECK(watchdogStart(10), "Start fehlgeschlagen");
	fakeRtwdog.rejectFromConfig = 0;
	CHECK(!watchdogStop(), "meldet aus, obwohl das Abschalten nicht bestätigt ist");
	CHECK(watchdogIsRunning(), "gilt als aus, obwohl das Abschalten nicht bestätigt ist");
	const int refreshes = fakeRtwdog.refreshes;
	watchdogRefresh();
	CHECK(fakeRtwdog.refreshes == refreshes + 1, "füttert nicht mehr, obwohl der RTWDOG läuft");
}

static void longTimeout()		// bei stehendem Servo-Thread; mit laufendem: test_b2_langes_zeitlimit.cpp
{
	freshWatchdog();
	CHECK(!watchdogLongTimeout(WATCHDOG_UPLOAD_TIMEOUT_MS) && !fakeRtwdog.enabled(), "langes Zeitlimit ohne Start");
	CHECK(watchdogStart(10), "Start fehlgeschlagen");
	clearUart();
	CHECK(watchdogLongTimeout(WATCHDOG_UPLOAD_TIMEOUT_MS), "langes Zeitlimit abgelehnt");
	CHECK(printed("(32 ticks/ms)"), "Meldung ohne die gemessenen Takte");
	CHECK((clockSource() == 1U) && near(fakeRtwdog.timeoutMs(), WATCHDOG_UPLOAD_TIMEOUT_MS, 0.05), "Zeitlimit %.0f ms statt %u",
		  fakeRtwdog.timeoutMs(), WATCHDOG_UPLOAD_TIMEOUT_MS);
	CHECK(watchdogIsRunning(), "läuft nicht mehr");
	INFO("langes Zeitlimit: %.0f ms", fakeRtwdog.timeoutMs());

	CHECK(!watchdogLongTimeout(5000), "5 s passen nicht in 16 Bit");
	CHECK(fakeRtwdog.enabled() && (fakeRtwdog.toval == 0xFFFFU), "nicht auf das längste mögliche Limit gestellt");
}

static void resetCause()
{
	fakeSrsr = SRC_SRSR_WDOG3_RST_B_MASK | SRC_SRSR_IPP_RESET_B_MASK;
	CHECK(printResetCause() == (SRC_SRSR_WDOG3_RST_B_MASK | SRC_SRSR_IPP_RESET_B_MASK), "falsche Reset-Ursache");
	CHECK(fakeSrsr == 0U, "Reset-Ursache nicht gelöscht");
}

// ---------------------------------------------------------------- SafetyWatchdog im Servo-Thread, 1 Takt je ms
static bool mainLoopAlive;
static void servo(void)
{
	if (mainLoopAlive) g_mainLoopHeartbeat = g_mainLoopHeartbeat + 1;
	servoThread->run();
	fakeRtwdog.poll();
}

static void startSystem(bool withDma)
{
	freshWatchdog();
	dmaPlayer::init();
	mainLoopAlive = true;
	CHECK(watchdogStart(WATCHDOG_TIMEOUT_MS), "Start fehlgeschlagen");
	newServoThread();
	dmaPlayer::onServo = servo;
	if (withDma) dmaThread->startThread();
}

// Millisekunden bis zum Reset durch den RTWDOG, -1 = keiner
static double msToReset(int ms)
{
	const uint64_t from = fakeCycles;
	for (int i = 0; (i < ms * 10) && !fakeRtwdog.fired; i++) { dmaPlayer::run(100); fakeRtwdog.poll(); }
	return fakeRtwdog.fired ? (double)(fakeRtwdog.firedAt - from) / (FAKE_CPU_HZ / 1000U) : -1.0;
}

static void safetyWatchdog()
{
	for (int dma = 0; dma < 2; dma++)
	{
		startSystem(dma != 0);
		CHECK(msToReset(3000) < 0.0, "Reset im Normalbetrieb, DMA %s", dma ? "läuft" : "steht");
		CHECK(fakeRtwdog.refreshes > 2900, "nur %d mal gefüttert, DMA %s", fakeRtwdog.refreshes, dma ? "läuft" : "steht");
	}

	// DMA-Interrupt bleibt aus: der DMA spielt alte Schritte, Reset nach höchstens WATCHDOG_TIMEOUT_MS + 2 Takten
	startSystem(true);
	dmaPlayer::runMs(100);
	dmaPlayer::irqBlocked = true;
	double ms = msToReset(3000);
	CHECK((ms > 0.0) && (ms <= WATCHDOG_TIMEOUT_MS + 2.0), "DMA-Interrupt hängt: Reset nach %.1f ms", ms);
	INFO("DMA-Interrupt hängt: Reset nach %.1f ms", ms);

	// DMA angehalten: sein Zähler steht, das ist kein Fehler
	startSystem(true);
	dmaPlayer::runMs(100);
	dmaThread->stopThread();
	CHECK(msToReset(1000) < 0.0, "Reset nach regulärem DMA-Stopp");

	// Hauptschleife hängt: Reset nach MAIN_LOOP_TIMEOUT_MS + WATCHDOG_TIMEOUT_MS
	for (int dma = 0; dma < 2; dma++)
	{
		startSystem(dma != 0);
		dmaPlayer::runMs(100);
		mainLoopAlive = false;
		ms = msToReset(3000);
		CHECK((ms >= MAIN_LOOP_TIMEOUT_MS) && (ms <= MAIN_LOOP_TIMEOUT_MS + WATCHDOG_TIMEOUT_MS + 2.0),
			  "Hauptschleife hängt, DMA %s: Reset nach %.1f ms", dma ? "läuft" : "steht", ms);
		INFO("Hauptschleife hängt, DMA %s: Reset nach %.1f ms", dma ? "läuft" : "steht", ms);
	}

	// Hauptschleife stockt nur kurz: kein Reset, die Zeit zählt danach neu
	startSystem(true);
	for (int i = 0; i < 5; i++)
	{
		mainLoopAlive = false;
		CHECK(msToReset(MAIN_LOOP_TIMEOUT_MS - 20) < 0.0, "Reset, obwohl die Hauptschleife rechtzeitig weiterläuft");
		mainLoopAlive = true;
		dmaPlayer::runMs(2);
	}

	// Servo-Thread steht: niemand füttert
	startSystem(false);
	dmaPlayer::onServo = nullptr;
	ms = msToReset(100);
	CHECK((ms > 0.0) && (ms <= WATCHDOG_TIMEOUT_MS + 1.0), "Servo-Thread steht: Reset nach %.1f ms", ms);
	dmaPlayer::onServo = nullptr;
	fakeOnAdvance = nullptr;
}

int main()
{
	setvbuf(stdout, uart, _IOFBF, sizeof(uart));
	start();
	clockFallback();
	startFailures();
	startRejected();
	lpoLimits();
	stop();
	longTimeout();
	resetCause();
	safetyWatchdog();
	return result();
}
