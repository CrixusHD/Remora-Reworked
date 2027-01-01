// Eine Achse mit DMA-Stepgen, angelegt wie in der Firmware: JSON -> createDMAstepgen() -> DMA-Thread.
#pragma once
#include "modules/DMAstepgen/DMAstepgen.h"
#include "../check.h"
#include "dma_player.h"
#include "edges.h"
#include "firmware_globals.h"
#include "link.h"

static inline void createFromJson(int joint, const char* step, const char* dir, int length, int space, int hold, int setup)
{
	newModuleConfig();
	module["Joint Number"] = joint;
	module["Step Pin"] = step;
	module["Direction Pin"] = dir;
	module["Step Length"] = length;
	module["Step Space"] = space;
	module["Dir Hold"] = hold;
	module["Dir Setup"] = setup;
	createDMAstepgen();
}

struct DmaAxis
{
	int joint, length, space, hold, setup;		// Zeiten in us
	int32_t countAtStart;
	EdgeRecorder pins;

	// Pins fest je Achse: Achse 0 = P1_12 / P1_20, Achse 1 = P1_13 / P1_21 ...
	DmaAxis(int joint, int length, int space, int hold, int setup) :
		joint(joint), length(length), space(space), hold(hold), setup(setup), countAtStart(0),
		pins(12 + joint, 20 + joint, &dmaPlayer::slot)
	{
		const std::string step = "P1_" + std::to_string(12 + joint), dir = "P1_" + std::to_string(20 + joint);
		txData.jointFeedback[joint] = 0;
		createFromJson(joint, step.c_str(), dir.c_str(), length, space, hold, setup);
		enable(true);
	}

	void enable(bool on)
	{
		uint8_t& enabled = fakeLink::command.jointEnable;
		enabled = (uint8_t)(on ? (enabled | (1U << joint)) : (enabled & ~(1U << joint)));
		sendNow();
	}
	void speed(int32_t hz) { fakeLink::command.jointFreqCmd[joint] = hz; sendNow(); }
	static void sendNow() { if (dmaPlayer::linkUp) fakeLink::send(); }		// nicht erst mit dem nächsten Servo-Takt
	int32_t feedback() const { return txData.jointFeedback[joint]; }

	void checkSteps(const char* name) const
	{
		CHECK(pins.position == feedback(), "%s: ausgegeben %lld, gemeldet %d", name, (long long)pins.position, (int)feedback());
		CHECK(!pins.stepHigh(), "%s: Schrittpin bleibt high", name);
		CHECK(pins.dirWhileHigh == 0, "%s: %d Richtungswechsel während eines Schrittpulses", name, pins.dirWhileHigh);
	}
	void checkTimes(const char* name) const
	{
		CHECK(pins.minHigh >= length, "%s: Pulsbreite %d < %d", name, pins.minHigh, length);
		CHECK(pins.minLow >= space, "%s: Pause %d < %d", name, pins.minLow, space);
		CHECK(pins.minSetup >= setup, "%s: Richtungs-Setup %d < %d", name, pins.minSetup, setup);
		CHECK(pins.minHold >= hold, "%s: Richtungs-Hold %d < %d", name, pins.minHold, hold);
	}
	void check(const char* name) const { checkSteps(name); checkTimes(name); }
};
