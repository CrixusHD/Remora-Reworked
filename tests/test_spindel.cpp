// C-4: Spindel-PWM gegen den nachgebildeten Quad Timer (fakes/mcu/fake_timer.h). Start mit einer vollen Low-Zeit, Änderung
// im Lauf ohne überlangen Pegel, FORCE nie bei laufendem Timer, 0 % und 100 %, Grenzen, Verbindungsverlust.
// Jeder Fall läuft für viele Zählerstände, ohne und mit Interrupts zwischen den Registerzugriffen.
#include "modules/pwm/spindlePwm.cpp"
#include "check.h"
#include "fakes/link.h"
#include "firmware_globals.h"
#include <algorithm>
#include <cmath>
#include <vector>

volatile float* ptrSetPoint[VARIABLES];				// legt sonst remora-rt1052.cpp an
static FakeTimerChannel& timer = fakeTmr1.CHANNEL[0];

static constexpr int PERIOD = 24000000 / 32 / PWM_FREQ;		// Timer-Takte, CLOCK_GetFreq() liefert hier 24 MHz (Board: 150 MHz)
static constexpr int SERVO = PERIOD * PWM_FREQ / 1000;		// ein Servo-Takt

// Pegel am Pin als Folge von Längen
struct Run { bool level; int ticks; };
static std::vector<Run> runs;
static void record(bool pin)
{
	if (runs.empty() || (runs.back().level != pin)) runs.push_back({pin, 0});
	runs.back().ticks++;
}

struct Spindle
{
	volatile float request = 0.0f;
	SpindlePWM pwm{request};

	Spindle()
	{
		timer.CNTR.v = timer.COMP1.v = timer.COMP2.v = timer.CMPLD1.v = timer.CMPLD2.v = timer.LOAD.v = 0;
		timer.oflag = false;
		timer.ticksPerAccess = 0;
		timer.forcedWhileRunning = timer.unknownMode = 0;
		timer.onTick = record;
		comms = new RemoraComms();
		fakeLink::startBoard();
		for (int i = 0; i < 3; i++) { fakeLink::send(); comms->runModule(); }
		CHECK(comms->getStatus(), "keine Freigabe");
		pwm.update();
	}
	void set(float percent) { request = percent; pwm.update(); }
};

static int highTicks(float percent) { return (int)((float)PERIOD * percent) / 100; }
static int lowTicks(float percent) { return PERIOD - highTicks(percent); }

// Fehler je Fall zählen, damit der Bericht für jeden Fall eine Zeile zeigt
static int bad;
static int longest[2];									// längster Pegel im Lauf, low und high
static void expect(bool ok, const char* name, const char* what, int phase, int gap)
{
	if (!ok && (bad++ == 0)) CHECK(false, "%s: %s (Zählerstand %d, Zugriffsabstand %d)", name, what, phase, gap);
}

// nach dem Umschalten: runs[0] ist der angefangene Pegel und enthält auch die Zeit davor
static void checkSwitch(const char* name, float from, float to, int phase, int gap)
{
	const bool wasRunning = (from > 0.0f) && (from < 100.0f), runsNow = (to > 0.0f) && (to < 100.0f);
	const int slack = 20 * gap;							// die Registerzugriffe selbst

	expect(timer.forcedWhileRunning == 0, name, "FORCE bei laufendem Timer", phase, gap);
	expect(!fakeIrqLocked, name, "Interrupts bleiben gesperrt", phase, gap);
	expect(timer.unknownMode == 0, name, "falsche Betriebsart", phase, gap);
	expect(timer.running() == runsNow, name, "Timer läuft bzw. steht falsch", phase, gap);
	if (!runsNow)
	{
		expect(timer.pin() == (to > 0.0f), name, "falscher Pegel", phase, gap);
		expect((runs.size() <= (gap > 0 ? 3U : 2U)) && (runs.back().ticks >= 3 * PERIOD), name, "Pegel nicht dauerhaft", phase, gap);
		return;
	}

	int longestHigh = highTicks(to), longestLow = lowTicks(to);
	if (wasRunning)
	{
		longestHigh = std::max(longestHigh, highTicks(from));
		longestLow = std::max(longestLow, lowTicks(from));
	}
	expect(runs.size() >= 6, name, "Ausgang bleibt stehen", phase, gap);
	int newRuns = 0, oldAfterNew = 0;
	for (size_t i = 0; i + 1 < runs.size(); i++)
	{
		const Run& r = runs[i];
		if ((i == 0) && !wasRunning) continue;			// Pegel aus dem Stillstand, dauert beliebig lang
		longest[r.level] = std::max(longest[r.level], r.ticks);
		expect(!r.level || (r.ticks <= longestHigh), name, "zu lange high", phase, gap);
		expect(r.level || (r.ticks <= longestLow + (wasRunning ? 0 : slack)), name, "zu lange low", phase, gap);
		if (!wasRunning)
		{
			if (i >= 2U) expect(r.ticks == (r.level ? highTicks(to) : lowTicks(to)), name, "falsches Verhältnis", phase, gap);
			continue;
		}
		if (i == 0) continue;							// angefangener Pegel, höchstens so lang wie oben geprüft
		// jeder Pegel hat die alte oder die neue Länge, und nach dem ersten neuen folgt höchstens ein alter
		if (r.ticks == (r.level ? highTicks(to) : lowTicks(to))) newRuns++;
		else
		{
			expect(r.ticks == (r.level ? highTicks(from) : lowTicks(from)), name, "falsches Verhältnis", phase, gap);
			if (newRuns > 0) oldAfterNew++;
			expect((gap > 0) || (i <= 2U), name, "neuer Wert kommt zu spät", phase, gap);
		}
	}
	expect(!wasRunning || (newRuns >= 30), name, "neuer Wert kommt nicht an", phase, gap);
	expect(oldAfterNew <= 1, name, "mehr als eine Periode gemischt", phase, gap);
}

// von from nach to, beim Zählerstand phase
static void change(const char* name, float from, float to)
{
	bad = longest[0] = longest[1] = 0;
	for (int gap : {0, 1, 40})
	{
		// um die Pegelwechsel herum jeder Takt: ein Wechsel auch genau zwischen zwei Registerzugriffen
		const auto next = [&](int phase) { return phase + (((PERIOD - phase <= 20) || (abs(phase - lowTicks(from)) <= 20)) ? 1 : 17); };
		for (int phase = 0; phase < PERIOD; phase = next(phase))
		{
			Spindle s;
			// ein früherer Lauf lässt den Zähler irgendwo stehen, auch hinter dem nächsten Vergleichswert
			if ((from <= 0.0f) || (from >= 100.0f)) { s.set(90.0f); timer.advance(2 * PERIOD + phase); }
			s.set(from);
			timer.advance(2 * PERIOD + phase);
			timer.forcedWhileRunning = 0;
			timer.ticksPerAccess = gap;

			const bool startLevel = timer.pin(), wasRunning = (from > 0.0f) && (from < 100.0f);
			const int before = (runs.back().level == startLevel) ? runs.back().ticks : 0;		// 0: der Pegel beginnt gerade erst
			runs.clear();
			if (wasRunning) runs.push_back({startLevel, before});
			s.set(to);
			timer.ticksPerAccess = 0;
			timer.advance(20 * PERIOD);
			// nach dem Stillstand: der erste Pegel muss low sein und genau eine Low-Zeit dauern
			if (!wasRunning && (to > 0.0f) && (to < 100.0f))
			{
				size_t first = 0;
				if (startLevel && (gap > 0)) first = 1;		// high nur, solange die Firmware den Timer noch einrichtet
				expect((runs.size() > first) && !runs[first].level, name, "Start nicht mit low", phase, gap);
				if (startLevel && (gap > 0)) expect(runs[0].ticks <= 20 * gap, name, "bleibt vor dem Start high", phase, gap);
				if (runs.size() > first) expect((runs[first].ticks >= lowTicks(to)) && (runs[first].ticks <= lowTicks(to) + 20 * gap), name,
												"erste Low-Zeit falsch", phase, gap);
			}
			checkSwitch(name, from, to, phase, gap);
		}
	}
	INFO("%-12s %-10s längster Pegel low %d, high %d (Periode %d)", name, bad ? "FEHLER" : "in Ordnung", longest[0], longest[1], PERIOD);
}

// 100 -> 75 -> 50 und eine Rampe wie bei LinuxCNC (jeder Servo-Takt ein neuer Wert)
static void sequence()
{
	bad = 0;
	for (int phase = 0; phase < PERIOD; phase += 53)
	{
		Spindle s;
		s.set(100.0f);
		timer.advance(PERIOD);
		runs.clear();
		s.set(75.0f);
		timer.advance(2 * PERIOD + phase);
		s.set(50.0f);
		timer.advance(5 * PERIOD);
		expect(timer.forcedWhileRunning == 0, "100->75->50", "FORCE bei laufendem Timer", phase, 0);
		expect((runs.size() > 8) && !runs[0].level, "100->75->50", "Start nicht mit low", phase, 0);
		if (runs.size() <= 8) continue;
		expect((runs[0].ticks == lowTicks(75.0f)) && (runs[1].ticks == highTicks(75.0f)), "100->75->50", "75 % nicht ausgegeben", phase, 0);
		for (size_t i = 0; i + 1 < runs.size(); i++)
		{
			expect(runs[i].ticks <= (runs[i].level ? highTicks(75.0f) : lowTicks(50.0f)), "100->75->50", "Pegel zu lang", phase, 0);
		}
		const Run& last = runs[runs.size() - 2];
		expect(last.ticks == PERIOD / 2, "100->75->50", "am Ende nicht 50 %", phase, 0);
	}
	INFO("%-12s %s", "100->75->50", bad ? "FEHLER" : "in Ordnung");

	bad = 0;
	Spindle s;
	s.set(5.0f);
	timer.advance(PERIOD);
	runs.clear();
	for (int i = 0; i < 1800; i++)
	{
		const float percent = 5.0f + 0.1f * (float)(i < 900 ? i : 1800 - i);
		s.set(percent);
		timer.advance(SERVO);
	}
	int high = highTicks(5.0f), highest = 0;			// der Ausgang folgt der Rampe: 1 % je Periode, höchstens 95 %, am Ende wieder 5 %
	for (size_t i = 1; i + 1 < runs.size(); i++)
	{
		expect(runs[i].ticks <= lowTicks(5.0f), "Rampe", "Pegel zu lang", (int)i, 0);
		if (!runs[i].level) continue;
		expect(abs(runs[i].ticks - high) <= PERIOD / 40, "Rampe", "Sprung", (int)i, 0);
		high = runs[i].ticks;
		highest = std::max(highest, high);
	}
	expect((highest >= highTicks(92.0f)) && (high <= highTicks(8.0f)), "Rampe", "Ausgang folgt nicht", highest, high);
	expect(timer.forcedWhileRunning == 0, "Rampe", "FORCE bei laufendem Timer", 0, 0);
	expect(runs.size() > 2 * 170, "Rampe", "Perioden fehlen", (int)runs.size(), 0);
	INFO("%-12s %s", "Rampe", bad ? "FEHLER" : "in Ordnung");
}

// Kein Paket mehr: sofort low und Stillstand. Nach dem Wiederverbinden beginnt der Ausgang mit einer vollen Low-Zeit des neuen Werts.
static void linkLoss()
{
	bad = 0;
	const char* name = "Verbindung";
	for (int phase = 0; phase < PERIOD; phase += 53)
	{
		Spindle s;
		s.set(75.0f);
		timer.advance(2 * PERIOD + phase);
		for (int i = 0; i < TIMEOUT_TICKS + 2; i++) { comms->runModule(); s.pwm.update(); }
		expect(!comms->getStatus(), name, "Abbruch nicht erkannt", phase, 0);
		expect(!timer.running() && !timer.pin(), name, "nach dem Abbruch nicht low", phase, 0);
		runs.clear();
		timer.advance(3 * PERIOD);
		s.pwm.update();
		expect((runs.size() == 1) && !runs[0].level, name, "bleibt nicht low", phase, 0);

		s.request = 25.0f;
		for (int i = 0; (i < 10) && !comms->getStatus(); i++) { fakeLink::send(); comms->runModule(); }
		CHECK(comms->getStatus(), "keine neue Freigabe");
		runs.clear();
		s.pwm.update();
		timer.advance(3 * PERIOD);
		expect(runs.size() >= 5, name, "läuft nicht wieder an", phase, 0);
		for (size_t i = 0; i + 1 < runs.size(); i++)
		{
			expect((runs[i].level == ((i & 1) != 0U)) && (runs[i].ticks == (runs[i].level ? highTicks(25.0f) : lowTicks(25.0f))), name,
				   "läuft mit alten Werten an", phase, 0);
		}
		expect(timer.forcedWhileRunning == 0, name, "FORCE bei laufendem Timer", phase, 0);
	}
	INFO("%-12s %s", name, bad ? "FEHLER" : "in Ordnung");
}

// Werte außerhalb 0 ... 100 % und NaN: Verhalten wie bisher, ohne den Timer anzufassen, wenn sich nichts ändert
static void limits()
{
	Spindle s;
	s.set(50.0f);
	timer.advance(PERIOD);
	for (float bad : {NAN, -5.0f, 0.0f})
	{
		s.set(50.0f);
		s.set(bad);
		CHECK(!timer.running() && !timer.pin(), "%f: Ausgang nicht low", (double)bad);
	}
	s.set(50.0f);
	s.set(150.0f);
	CHECK(!timer.running() && timer.pin(), "150 %%: Ausgang nicht high");
	s.set(100.0f);
	CHECK(!timer.running() && timer.pin(), "100 %%: Ausgang nicht high");
	CHECK(timer.forcedWhileRunning == 0, "FORCE bei laufendem Timer");
}

int main()
{
	change("0->25", 0.0f, 25.0f);
	change("100->25", 100.0f, 25.0f);
	change("25->75", 25.0f, 75.0f);
	change("75->25", 75.0f, 25.0f);
	change("0,1->99,9", 0.1f, 99.9f);
	change("99,9->0,1", 99.9f, 0.1f);
	change("50->0", 50.0f, 0.0f);
	change("50->100", 50.0f, 100.0f);
	sequence();
	linkLoss();
	limits();
	return result();
}
