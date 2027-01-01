// DMA-Stepgen: Pulsbreite, Pause, Richtungs-Setup/-Hold, ausgegebene Pulse = Rückmeldung.
// Beteiligt ist der unveränderte Code von DMAstepgen, DMA (Interrupt, Start, Stopp), pruThread und RemoraComms.
#include "fakes/dma_axis.h"
#include <functional>
#include <random>

static void show(const char* name, const DmaAxis& a)
{
	const int never = EdgeRecorder::NEVER / 2;				// ohne Richtungswechsel gibt es kein Setup und Hold
	INFO("%-28s %7lld Schritte | high>=%d low>=%d setup>=%d hold>=%d", name, (long long)a.pins.steps, a.pins.minHigh, a.pins.minLow,
		 (a.pins.minSetup < never) ? a.pins.minSetup : -1, (a.pins.minHold < never) ? a.pins.minHold : -1);
}

static void settle(DmaAxis& a)
{
	a.speed(0);
	dmaPlayer::runMs(8);
}

// eine Achse, Sollfrequenz je Millisekunde
static void drive(const char* name, int L, int S, int H, int D, int ms, std::function<int(int)> speed, int minSteps, int maxSteps)
{
	dmaPlayer::init();
	DmaAxis a(0, L, S, H, D);
	dmaPlayer::startConnected();
	for (int i = 0; i < ms; i++) { a.speed(speed(i)); dmaPlayer::runMs(1); }
	settle(a);
	a.check(name);
	CHECK((a.pins.steps >= minSteps) && (a.pins.steps <= maxSteps), "%s: %lld Schritte, erwartet %d bis %d", name,
		  (long long)a.pins.steps, minSteps, maxSteps);
	CHECK(dmaPlayer::safeStops == 0, "%s: Schutzabschaltung", name);
	CHECK(dmaPinResyncCount == 0U, "%s: Pins mussten berichtigt werden", name);
	show(name, a);
}

static void normalOperation()
{
	drive("1 kHz, 1 s", 5, 5, 5, 5, 1000, [](int) { return 1000; }, 999, 1001);
	CHECK(fakePitTicks == 24U, "PIT-Periode %u statt 24 Takte: ein Slot ist nicht 1 us", (unsigned)fakePitTicks);
	drive("1 kHz rückwärts, 1 s", 5, 5, 5, 5, 1000, [](int) { return -1000; }, 999, 1001);
	CHECK(txData.jointFeedback[0] < 0, "rückwärts meldet %d", (int)txData.jointFeedback[0]);
	drive("3 Hz, 2 s", 5, 5, 5, 5, 2000, [](int) { return 3; }, 5, 7);
	drive("37 kHz, Umkehr alle 10 ms", 5, 5, 5, 5, 200, [](int i) { return (i % 20 < 10) ? 37000 : -37000; }, 7300, 7500);
	std::mt19937 g(1);
	drive("Zufall +-100 kHz, 20/20", 5, 5, 20, 20, 5000, [&](int) { return (int)(g() % 200001) - 100000; }, 200000, 300000);
	drive("Zufall +-2 kHz, 20/20", 5, 5, 20, 20, 5000, [&](int) { return (int)(g() % 4001) - 2000; }, 1000, 10000);
	drive("Zufall +-100 kHz, 200/200", 5, 5, 200, 200, 5000, [&](int) { return (int)(g() % 200001) - 100000; }, 100000, 300000);
}

// Gegenstück zu A-1: mit Step Space 2 geht an der Frequenzgrenze kein Schritt verloren (Zeiten: test_a1_pause.cpp).
// Das Richtungs-Setup verschiebt den ersten Schritt, so kommen alle Lagen zum Pufferende vor.
static void limitWithSpace2()
{
	for (int length = 1; length <= 4; length += 3)
	{
		for (int setup = 1; setup <= length + 2; setup++)
		{
			const int hz = 1000000 / (length + 2);
			dmaPlayer::init();
			DmaAxis a(0, length, 2, 1, setup);
			dmaPlayer::startConnected();
			a.speed(500000);
			dmaPlayer::runMs(1000);
			settle(a);
			a.checkSteps("Step Space 2 an der Grenze");
			CHECK(a.pins.steps >= hz - 2, "nur %lld Schritte", (long long)a.pins.steps);
			INFO("%d/2, Setup %d, 1 s an der Grenze %d Hz: gemeldet %d, ausgegeben %lld", length, setup, hz, (int)a.feedback(),
				 (long long)a.pins.position);
		}
	}
}

static void twoAxes()
{
	dmaPlayer::init();
	DmaAxis x(0, 5, 5, 10, 10), y(3, 2, 7, 30, 4);
	dmaPlayer::startConnected();
	std::mt19937 g(2);
	for (int i = 0; i < 3000; i++)
	{
		x.speed((int)(g() % 160001) - 80000);
		y.speed((int)(g() % 160001) - 80000);
		dmaPlayer::runMs(1);
	}
	x.speed(0); y.speed(0);
	dmaPlayer::runMs(8);
	x.check("zwei Achsen, X"); y.check("zwei Achsen, Y");
	show("zwei Achsen, X", x); show("zwei Achsen, Y", y);
}

static void disableWhileMoving()
{
	dmaPlayer::init();
	DmaAxis a(0, 5, 5, 20, 20);
	dmaPlayer::startConnected();
	a.speed(50000);
	dmaPlayer::runMs(100);
	const int64_t before = a.pins.steps;
	a.enable(false);
	dmaPlayer::runMs(20);
	const int64_t after = a.pins.steps - before;
	// ein Puffer spielt, der nächste ist schon gefüllt: höchstens 2 ms Nachlauf
	CHECK(after <= 101, "Freigabe weg: noch %lld Schritte", (long long)after);
	a.check("Freigabe weg");
	const int64_t still = a.pins.steps;
	dmaPlayer::runMs(100);
	CHECK(a.pins.steps == still, "ohne Freigabe kommen Schritte");
	INFO("Freigabe weg bei 50 kHz: noch %lld Schritte", (long long)after);

	std::mt19937 g(3);
	for (int i = 0; i < 2000; i++)
	{
		if (g() % 5 == 0) a.enable(g() & 1);
		a.speed((g() % 6 == 0) ? 0 : (int)(g() % 180001) - 90000);
		dmaPlayer::runMs(1 + g() % 6);
	}
	a.enable(true);
	settle(a);
	a.check("Freigabe wechselt zufällig");
	show("Freigabe wechselt zufällig", a);
}

// Kein Paket mehr: die Überwachung im Servo-Thread stoppt die Bewegung, ohne dass die Hauptschleife mitwirkt.
static void linkLoss()
{
	dmaPlayer::init();
	DmaAxis a(0, 5, 5, 20, 20);
	dmaPlayer::startConnected();
	a.speed(50000);
	dmaPlayer::runMs(100);
	CHECK(comms->getStatus(), "keine Verbindung");
	dmaPlayer::linkUp = false;
	const int64_t before = a.pins.steps;
	dmaPlayer::runMs(50);
	const int64_t after = a.pins.steps - before;
	// TIMEOUT_TICKS + 1 Servo-Takte bis zur Erkennung, dazu höchstens 2 schon gefüllte Puffer und 1 Takt Versatz
	const int limit = (TIMEOUT_TICKS + 1 + 3) * 50;
	CHECK((after > 0) && (after <= limit), "Nachlauf %lld Schritte, erlaubt %d", (long long)after, limit);
	CHECK(!comms->getStatus(), "Verbindungsabbruch nicht erkannt");
	CHECK(a.pins.position == a.feedback(), "Abbruch: ausgegeben %lld, gemeldet %d", (long long)a.pins.position, (int)a.feedback());
	INFO("Verbindungsabbruch bei 50 kHz: noch %lld Schritte (%.1f ms)", (long long)after, after / 50.0);

	// die Hauptschleife stoppt danach den Thread; Wiederanlauf in Gegenrichtung
	dmaPlayer::stopThread();
	CHECK(!a.pins.stepHigh(), "Schrittpin nach dem Stopp high");
	dmaPlayer::linkUp = true;
	dmaPlayer::runMs(10);
	const int64_t position = a.pins.position;
	a.speed(-50000);
	dmaPlayer::startThread();
	dmaPlayer::runMs(100);
	settle(a);
	CHECK(a.pins.position < position - 4800, "Wiederanlauf rückwärts: %lld Schritte", (long long)(a.pins.position - position));
	a.check("Wiederanlauf nach Abbruch");
}

// stopThread() mitten in der Fahrt (reset() der Module) und Neustart, mit und ohne Verbindungsabbruch
static void stopAndRestart()
{
	std::mt19937 g(4);
	int64_t steps = 0;
	for (int k = 0; k < 150; k++)
	{
		const int L = 1 + g() % 12, S = 2 + g() % 12, H = 1 + g() % 60, D = 1 + g() % 60;
		// 10 % Abstand zur Frequenzgrenze: der Fehler an der Grenze (A-1) hat eigene Tests
		const int limit = 900000 / (L + S);
		dmaPlayer::init();
		dmaPlayer::irqLatency = 1 + g() % 400;
		DmaAxis a(0, L, S, H, D);
		dmaPlayer::startConnected();
		for (int j = 0; j < 30; j++)
		{
			a.speed((g() % 6 == 0) ? 0 : (int)(g() % (2 * limit)) - limit);
			dmaPlayer::run(500 + g() % 6000);
			if (g() % 4 == 0)
			{
				if (g() & 1) { dmaPlayer::linkUp = false; dmaPlayer::run(g() % 12000); }
				dmaPlayer::stopThread();
				CHECK(!a.pins.stepHigh(), "Lauf %d: Schrittpin nach stopThread() high", k);
				CHECK(a.pins.position == a.feedback(), "Lauf %d: nach stopThread() ausgegeben %lld, gemeldet %d", k,
					  (long long)a.pins.position, (int)a.feedback());
				dmaPlayer::linkUp = true;
				dmaPlayer::run(2000 + g() % 3000);
				dmaPlayer::startThread();
			}
		}
		settle(a);
		char name[60];
		snprintf(name, sizeof(name), "Stopp/Neustart %d (%d/%d/%d/%d)", k, L, S, H, D);
		a.check(name);
		CHECK(dmaPlayer::safeStops == 0, "%s: Schutzabschaltung", name);
		steps += a.pins.steps;
	}
	INFO("Stopp/Neustart: 150 Läufe, %lld Schritte", (long long)steps);
}

// Ein Interrupt kommt so spät, dass ein Puffer zweimal abgespielt wird: die Firmware muss abschalten.
static void missedInterrupt()
{
	dmaPlayer::init();
	DmaAxis a(0, 5, 5, 5, 5);
	dmaPlayer::startConnected();
	a.speed(20000);
	dmaPlayer::runMs(20);
	dmaPlayer::irqBlocked = true;
	dmaPlayer::run(1100);
	dmaPlayer::irqBlocked = false;
	bool stopped = false;
	try { dmaPlayer::runMs(5); } catch (FakeReset&) { stopped = true; }
	CHECK(stopped && (dmaPlayer::safeStops == 1), "verpasster DMA-Interrupt führt nicht zur Schutzabschaltung");
}

// stopDMA() meldet, ob der Kanal wirklich steht. Lässt er sich nicht abmelden oder bleibt er aktiv, spielt er nur noch Stille.
static void channelCannotBeStopped()
{
	for (int fault = 0; fault < 3; fault++)
	{
		dmaPlayer::init();
		DmaAxis a(0, 5, 5, 5, 5);
		CHECK(dmaThread->DMAptr->isStopped(), "vor dem ersten Start läuft der Kanal");
		dmaPlayer::startConnected();
		CHECK(!dmaThread->DMAptr->isStopped(), "läuft, meldet aber Stillstand");
		a.speed(50000);
		dmaPlayer::runMs(50);
		fakeDma0.ignoreStop = (fault == 1);
		if (fault == 2) fakeDma0.TCD[0].CSR = DMA_CSR_ACTIVE_MASK;
		dmaPlayer::stopThread();
		CHECK(dmaThread->DMAptr->isStopped() == (fault == 0), "Fall %d: falsche Meldung", fault);
		CHECK(a.pins.position == a.feedback(), "Fall %d: ausgegeben %lld, gemeldet %d", fault, (long long)a.pins.position, (int)a.feedback());
		CHECK(!a.pins.stepHigh(), "Fall %d: Schrittpin high", fault);
		const int64_t still = a.pins.steps;
		dmaPlayer::runMs(20);
		CHECK((still > 0) && (a.pins.steps == still), "Fall %d: nach dem Stopp noch %lld Schritte", fault, (long long)(a.pins.steps - still));

		// Upload: das Löschen sperrt die Interrupts für einige 100 ms, das darf nicht als verpasster Interrupt gelten
		dmaPlayer::irqBlocked = true;
		dmaPlayer::runMs(400);
		dmaPlayer::irqBlocked = false;
		try { dmaPlayer::runMs(5); } catch (FakeReset&) {}
		CHECK((dmaPlayer::safeStops == 0) && (a.pins.steps == still), "Fall %d: Schutzabschaltung oder Schritte beim Löschen", fault);
	}
}

static void invalidConfiguration()
{
	dmaPlayer::init();
	struct { const char *step, *dir; int joint, length, space, hold, setup; } bad[] = {
		{"P2_1", "P1_2", 0, 5, 5, 5, 5},   {"P1_1", "P3_2", 0, 5, 5, 5, 5},   {"P1_1", "P1_1", 0, 5, 5, 5, 5},
		{"P1_32", "P1_2", 0, 5, 5, 5, 5},  {"P1_1", "P1_2", 6, 5, 5, 5, 5},   {"P1_1", "P1_2", -1, 5, 5, 5, 5},
		{"P1_1", "P1_2", 0, 256, 5, 5, 5}, {"P1_1", "P1_2", 0, 5, 256, 5, 5}, {"P1_1", "P1_2", 0, 5, 5, -1, 5},
		{"P1_1", "P1_2", 0, 5, 5, 5, 256}};
	for (auto& c : bad)
	{
		g_dmaStepPinMask = 0;
		createFromJson(c.joint, c.step, c.dir, c.length, c.space, c.hold, c.setup);
		CHECK(g_dmaStepPinMask == 0U, "angenommen: %s %s Achse %d Zeiten %d/%d/%d/%d", c.step, c.dir, c.joint, c.length,
			  c.space, c.hold, c.setup);
	}
	createFromJson(0, "P1_1", "P1_2", 0, 0, 0, 0);
	CHECK(g_dmaStepPinMask == (1U << 1), "gültige Konfiguration abgelehnt");
}

int main()
{
	normalOperation();
	limitWithSpace2();
	twoAxes();
	disableWhileMoving();
	linkLoss();
	stopAndRestart();
	missedInterrupt();
	channelCannotBeStopped();
	invalidConfiguration();
	return result();
}
