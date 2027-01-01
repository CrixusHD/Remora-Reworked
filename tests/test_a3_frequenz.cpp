// A-3: ein ungültiger Frequenzbefehl (INT32_MIN aus NaN, über 1 MHz) hält die Achse an, statt sie mit Höchstgeschwindigkeit zu
// fahren. Hier der DMA-Stepgen, der Software-Stepgen steht in test_stepgen.cpp.
#include "fakes/dma_axis.h"
#include <climits>

static void invalid(int32_t hz)
{
	for (int before : {0, 20000, -20000})
	{
		dmaPlayer::init();
		DmaAxis a(0, 5, 5, 5, 5);
		dmaPlayer::startConnected();
		a.speed(before);
		dmaPlayer::runMs(50);
		a.speed(hz);
		dmaPlayer::runMs(4);							// zwei Puffer sind schon gefüllt, dazu 1 ms Versatz
		const int64_t still = a.pins.steps;
		dmaPlayer::runMs(100);
		CHECK(a.pins.steps == still, "Befehl %d nach %d Hz: noch %lld Schritte in 100 ms", (int)hz, before, (long long)(a.pins.steps - still));
		CHECK(!a.pins.stepHigh(), "Befehl %d: Schrittpin bleibt high", (int)hz);
		a.speed(20000);									// danach fährt die Achse normal weiter
		dmaPlayer::runMs(100);
		CHECK(a.pins.steps > still + 1900, "Befehl %d: danach keine Bewegung", (int)hz);
		a.speed(0);
		dmaPlayer::runMs(8);
		a.check("ungültiger Befehl");
	}
}

// Bis 1 MHz gilt weiter die Begrenzung auf die Frequenz, die die Schrittzeiten zulassen
static void valid(int32_t hz)
{
	dmaPlayer::init();
	DmaAxis a(0, 5, 5, 5, 5);
	dmaPlayer::startConnected();
	a.speed(hz);
	dmaPlayer::runMs(100);
	a.speed(0);
	dmaPlayer::runMs(8);
	a.check("Begrenzung");
	CHECK((a.pins.steps >= 9900) && (a.pins.steps <= 10200), "%d Hz: %lld Schritte in 100 ms, erwartet 10000", (int)hz, (long long)a.pins.steps);
	CHECK((a.feedback() > 0) == (hz > 0), "%d Hz: falsche Richtung", (int)hz);
}

int main()
{
	for (int32_t hz : {(int32_t)INT32_MIN, (int32_t)INT32_MAX, 1000001, -1000001}) invalid(hz);
	for (int32_t hz : {100000, -100000, 500000, 1000000, -1000000}) valid(hz);
	return result();
}
