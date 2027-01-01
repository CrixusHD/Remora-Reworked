// Software-Stepgen im Base-Thread: Takt, Richtungswechsel, Freigabe weg, Verbindungsabbruch, Rückmeldung.
// Zeiteinheit ist der Base-Takt (25 us bei 40 kHz). Angelegt wie in der Firmware: JSON -> createStepgen().
#include "modules/stepgen/stepgen.h"
#include "check.h"
#include "fakes/edges.h"
#include "fakes/link.h"
#include "firmware_globals.h"
#include <climits>
#include <random>

static int64_t tick = 0;
static bool linkUp = true;

static void run(int64_t ticks)
{
	for (int64_t i = 0; i < ticks; i++)
	{
		if ((tick % (base_freq / servo_freq)) == 0)			// Servo-Thread
		{
			if (linkUp) fakeLink::send();
			comms->runModule();
		}
		baseThread->run();									// update(), danach updatePost()
		tick++;
	}
}

struct Axis
{
	const bool pinsLow = lowerPins();		// vor der Aufzeichnung
	EdgeRecorder pins{16, 17, &tick};

	static bool lowerPins()
	{
		fakeGpio[1].change(0U);
		tick = 0;
		return true;
	}

	Axis()
	{
		linkUp = true;
		txData.jointFeedback[2] = 0;
		comms = new RemoraComms();
		fakeLink::startBoard();
		fakeLink::command.jointEnable = 1U << 2;
		baseThread = new pruThread(GPT1, GPT1_IRQn, base_freq);
		newModuleConfig();
		module["Joint Number"] = 2;
		module["Step Pin"] = "P1_16";
		module["Direction Pin"] = "P1_17";
		createStepgen();
		run(3 * (base_freq / servo_freq) + 1);			// Start, Nullkommando, Freigabe, erste Sollwerte
		CHECK(comms->getStatus() && (rxData.jointEnable == (1U << 2)), "keine Freigabe");
	}
	void speed(int32_t hz) { fakeLink::command.jointFreqCmd[2] = hz; sendNow(); }
	void enable(bool on) { fakeLink::command.jointEnable = on ? (1U << 2) : 0U; sendNow(); }
	static void sendNow() { if (linkUp) fakeLink::send(); }		// nicht erst mit dem nächsten Servo-Takt
	int32_t feedback() const { return txData.jointFeedback[2]; }

	void check(const char* name) const
	{
		CHECK(pins.position == feedback(), "%s: ausgegeben %lld, gemeldet %d", name, (long long)pins.position, (int)feedback());
		CHECK(!pins.stepHigh(), "%s: Schrittpin bleibt high", name);
		CHECK(pins.dirWhileHigh == 0, "%s: Richtungswechsel während eines Schrittpulses", name);
		CHECK((pins.minHigh >= 1) && (pins.minLow >= 1), "%s: Puls %d, Pause %d Takte", name, pins.minHigh, pins.minLow);
		CHECK((pins.minSetup >= 1) && (pins.minHold >= 1), "%s: Setup %d, Hold %d Takte", name, pins.minSetup, pins.minHold);
	}
};

static void rate(int hz, int expected)
{
	Axis a;
	a.speed(hz);
	run(base_freq);
	const int64_t steps = a.pins.steps;
	a.speed(0);
	run(10);
	CHECK((steps >= expected - 2) && (steps <= expected + 2), "%d Hz: %lld Schritte in 1 s, erwartet %d", hz, (long long)steps,
		  expected);
	CHECK((a.feedback() > 0) == (hz > 0), "%d Hz: gemeldet %d", hz, (int)a.feedback());
	a.check("Takt");
	INFO("%6d Hz, 1 s: %lld Schritte", hz, (long long)steps);
}

static void reversal()
{
	Axis a;
	for (int i = 0; i < 200; i++) { a.speed((i & 1) ? -15000 : 15000); run(400); }
	a.speed(0);
	run(10);
	a.check("Richtungswechsel");
	CHECK(a.pins.dirChanges >= 200, "nur %d Richtungswechsel", a.pins.dirChanges);
	CHECK(a.pins.steps > 200 * 145, "nur %lld Schritte", (long long)a.pins.steps);
	CHECK(llabs(a.pins.position) <= 200, "Position nach gleich vielen Wegen vor und zurück: %lld", (long long)a.pins.position);
}

static void disableAndLinkLoss()
{
	Axis a;
	a.speed(10000);
	run(4000);
	int64_t before = a.pins.steps;
	a.enable(false);
	run(4000);
	CHECK(a.pins.steps == before, "Freigabe weg: noch %lld Schritte", (long long)(a.pins.steps - before));
	a.check("Freigabe weg");
	a.enable(true);
	run(4000);
	CHECK(a.pins.steps > before + 900, "nach neuer Freigabe keine Bewegung");

	before = a.pins.steps;
	linkUp = false;
	run(4000);
	const int64_t after = a.pins.steps - before;
	const int limit = (TIMEOUT_TICKS + 1) * 10 + 1;			// 10 Schritte je ms bis zur Erkennung
	CHECK((after > 0) && (after <= limit), "Verbindungsabbruch: noch %lld Schritte, erlaubt %d", (long long)after, limit);
	a.check("Verbindungsabbruch");
	INFO("Verbindungsabbruch bei 10 kHz: noch %lld Schritte (%.1f ms)", (long long)after, after / 10.0);
	linkUp = true;
	run(4000);
	CHECK(a.pins.steps > before + after + 900, "nach Wiederverbindung keine Bewegung");
}

static void randomRuns()
{
	std::mt19937 g(5);
	int64_t steps = 0;
	for (int k = 0; k < 500; k++)
	{
		Axis a;
		for (int j = 0; j < 80; j++)
		{
			a.speed((g() % 6 == 0) ? 0 : (g() % 4 == 0) ? ((g() & 1) ? 90000 : -90000) : (int)(g() % 50000) - 25000);
			if (g() % 7 == 0) a.enable(g() & 1);
			if (g() % 9 == 0) linkUp = !linkUp;
			run(1 + g() % 400);
		}
		a.enable(true);
		linkUp = true;
		a.speed(0);
		run(100);
		char name[20];
		snprintf(name, sizeof(name), "Zufall %d", k);
		a.check(name);
		steps += a.pins.steps;
	}
	INFO("Zufall: 500 Läufe, %lld Schritte", (long long)steps);
}

// A-3: INT32_MIN (aus NaN) und Werte über 1 MHz gelten als 0. DMA-Stepgen: test_a3_frequenz.cpp
static void invalidCommand()
{
	for (int32_t hz : {(int32_t)INT32_MIN, (int32_t)INT32_MAX, 1000001, -1000001})
	{
		Axis a;
		a.speed(10000);
		run(4000);
		a.speed(hz);
		run(4);												// ein schon begonnener Schritt
		const int64_t still = a.pins.steps;
		run(4000);
		CHECK(a.pins.steps == still, "Befehl %d: noch %lld Schritte in 0,1 s", (int)hz, (long long)(a.pins.steps - still));
		a.speed(10000);
		run(4000);
		CHECK(a.pins.steps > still + 990, "Befehl %d: danach keine Bewegung", (int)hz);
		a.speed(0);
		run(10);
		a.check("ungültiger Befehl");
	}
}

int main()
{
	rate(1000, 1000);
	rate(-1000, 1000);
	rate(17, 17);
	rate(20000, 20000);
	rate(90000, 20000);					// Grenze: halbe Base-Frequenz
	rate(-90000, 20000);
	rate(1000000, 20000);				// darüber gilt der Befehl als ungültig
	rate(-1000000, 20000);
	invalidCommand();
	reversal();
	disableAndLinkLoss();
	randomRuns();
	return result();
}
