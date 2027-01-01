// Befund A-1 (behoben), Nebenwirkung: fiel ein Schritt auf das Pufferende, war die Pause davor 1 us kürzer als eingestellt.
#include "fakes/dma_axis.h"

static int shortBy(int length, int space)
{
	const int hz = 1000000 / (length + space);
	dmaPlayer::init();
	DmaAxis a(0, length, space, 5, 5);
	dmaPlayer::startConnected();
	a.speed(hz);
	dmaPlayer::runMs(1000);
	a.speed(0);
	dmaPlayer::runMs(8);
	INFO("%d/%d, 1 s mit %d Hz: kürzeste Pause %d us", length, space, hz, a.pins.minLow);
	a.checkSteps("Pause an der Grenze");
	CHECK(a.pins.minHigh >= length, "Pulsbreite %d < %d", a.pins.minHigh, length);
	CHECK(a.pins.minLow >= space - 1, "Pause %d: mehr als 1 us zu kurz, das ist nicht A-1", a.pins.minLow);
	return space - a.pins.minLow;
}

int main()
{
	const int a = shortBy(1, 2), b = shortBy(5, 5);
	return resultKnownBug("A-1", (a > 0) || (b > 0));
}
