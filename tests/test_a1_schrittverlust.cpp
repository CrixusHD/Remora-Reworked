// Befund A-1 (behoben): mit Step Space 1 gingen an der Frequenzgrenze Schritte verloren. Sie waren gemeldet, aber nicht ausgegeben.
// Dazu Richtungswechsel, Freigabe weg und Stopp, während Schritte auf der Puffergrenze liegen.
#include "fakes/dma_axis.h"
#include <random>

// Richtungs-Setup 1 wie in den mitgelieferten EC500-Konfigurationen: der erste Schritt liegt dann so, dass immer wieder
// einer genau auf das Pufferende fällt. Bei 1/1 und Setup 5 tritt der Fehler ab Stillstand nicht auf.
// Rückgabe: gemeldete minus ausgegebene Schritte
static int64_t lost(int length, int hz)
{
	dmaPlayer::init();
	DmaAxis a(0, length, 1, 1, 1);
	dmaPlayer::startConnected();
	a.speed(hz);
	dmaPlayer::runMs(1000);
	a.speed(0);
	dmaPlayer::runMs(8);
	INFO("%d/1, 1 s mit %d Hz: gemeldet %d, ausgegeben %lld", length, hz, (int)a.feedback(), (long long)a.pins.steps);
	CHECK((a.feedback() > hz - 100) && (a.feedback() < hz + 1000), "gemeldet %d, erwartet rund %d", (int)a.feedback(), hz);
	CHECK(a.pins.steps > hz * 0.99, "nur %lld Schritte ausgegeben", (long long)a.pins.steps);
	CHECK(dmaPlayer::safeStops == 0, "Schutzabschaltung");
	return a.feedback() - a.pins.steps;
}

// Nur Frequenzen, deren Schrittabstand die Pufferlänge (1000 us) teilt, dazu Vollgas: so liegt oft ein Schritt genau auf der Grenze.
// Rückgabe: Läufe, in denen gemeldet und ausgegeben nicht übereinstimmen
static int border()
{
	std::mt19937 g(6);
	int wrong = 0;
	int64_t steps = 0;
	for (int k = 0; k < 400; k++)
	{
		const int length = 1 + g() % 4, hold = 1 + g() % 12, setup = 1 + g() % 12;
		const int speeds[] = {1000, 2000, 10000, 40000, 100000, 125000, 200000, 500000};
		dmaPlayer::init();
		DmaAxis a(0, length, 1, hold, setup);
		dmaPlayer::startConnected();
		bool ok = true;
		for (int j = 0; j < 40; j++)
		{
			const int hz = speeds[g() % 8];
			a.speed((g() % 6 == 0) ? 0 : (g() % 3 == 0) ? -hz : hz);
			dmaPlayer::runMs(1 + g() % 5);
			if (g() % 6 == 0)
			{
				a.enable(false);
				dmaPlayer::runMs(1 + g() % 8);
				a.enable(true);
			}
			if (g() % 12 == 0)
			{
				dmaPlayer::stopThread();
				ok = ok && !a.pins.stepHigh() && (a.pins.position == a.feedback());
				dmaPlayer::runMs(2);
				dmaPlayer::startThread();
			}
		}
		a.speed(0);
		dmaPlayer::runMs(8);
		ok = ok && !a.pins.stepHigh() && (a.pins.position == a.feedback()) && (a.pins.dirWhileHigh == 0) && (dmaPinResyncCount == 0U);
		ok = ok && (a.pins.minHigh >= length) && (a.pins.minLow >= 1) && (a.pins.minSetup >= setup) && (a.pins.minHold >= hold);
		CHECK(dmaPlayer::safeStops == 0, "Lauf %d: Schutzabschaltung", k);
		if (!ok && (wrong++ < 3))
		{
			INFO("Lauf %d (%d/1/%d/%d): gemeldet %d, ausgegeben %lld, high>=%d low>=%d setup>=%d hold>=%d", k, length, hold, setup,
				 (int)a.feedback(), (long long)a.pins.position, a.pins.minHigh, a.pins.minLow, a.pins.minSetup, a.pins.minHold);
		}
		steps += a.pins.steps;
	}
	INFO("Puffergrenze mit Umkehr, Freigabe weg und Stopp: 400 Läufe, %lld Schritte, %d falsch", (long long)steps, wrong);
	return wrong;
}

int main()
{
	const int64_t below = lost(1, 498000);
	CHECK(below == 0, "schon unter der Grenze %lld Schritte Unterschied: das ist nicht A-1", (long long)below);
	const int64_t a = lost(1, 500000), b = lost(4, 200000);
	CHECK((a >= 0) && (b >= 0), "mehr ausgegeben als gemeldet: das ist nicht A-1");
	const int c = border();
	return resultKnownBug("A-1", (a > 0) || (b > 0) || (c > 0));
}
