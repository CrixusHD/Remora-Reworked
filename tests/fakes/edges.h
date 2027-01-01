// Zeichnet die Flanken eines Schritt-/Richtungspaars auf GPIO1 auf und misst die Zeiten dazwischen.
#pragma once
#include "fake_mcu.h"
#include <algorithm>
#include <vector>

struct EdgeRecorder
{
	static const int NEVER = 1 << 30;
	uint32_t stepMask, dirMask;
	const int64_t* now;
	int64_t rise = -NEVER, fall = -NEVER, dirEdge = -NEVER;

	// Schritte = steigende Flanken, position mit Vorzeichen der Richtung
	int64_t steps = 0, position = 0;
	int dirChanges = 0, dirWhileHigh = 0;
	int minHigh = NEVER, minLow = NEVER, minSetup = NEVER, minHold = NEVER;

	EdgeRecorder(int stepPin, int dirPin, const int64_t* now) : stepMask(1U << stepPin), dirMask(1U << dirPin), now(now)
	{
		all().push_back(this);
		fakeOnGpio = dispatch;
	}
	~EdgeRecorder() { all().erase(std::find(all().begin(), all().end(), this)); }

	bool stepHigh() const { return (GPIO1->DR & stepMask) != 0; }

  private:
	static std::vector<EdgeRecorder*>& all() { static std::vector<EdgeRecorder*> list; return list; }

	static void dispatch(GPIO_Type* gpio, uint32_t before, uint32_t after)
	{
		if (gpio == GPIO1) for (EdgeRecorder* r : all()) r->edge(before ^ after, after);
	}

	static void keepMin(int& min, int64_t value) { if (value < min) min = (int)value; }

	void edge(uint32_t changed, uint32_t level)
	{
		if (changed & dirMask)
		{
			dirChanges++;
			if (level & stepMask) dirWhileHigh++;
			keepMin(minHold, *now - fall);
			dirEdge = *now;
		}
		if (changed & stepMask)
		{
			if (level & stepMask)
			{
				keepMin(minLow, *now - fall);
				keepMin(minSetup, *now - dirEdge);
				rise = *now;
				steps++;
				position += (level & dirMask) ? 1 : -1;
			}
			else
			{
				keepMin(minHigh, *now - rise);
				fall = *now;
			}
		}
	}
};
