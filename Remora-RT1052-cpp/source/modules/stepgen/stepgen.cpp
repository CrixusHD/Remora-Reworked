#include "stepgen.h"
#include "fsl_common.h"
#include "../../config/moduleConfig.h"


/***********************************************************************
                MODULE CONFIGURATION AND CREATION FROM JSON     
************************************************************************/

lockReason_t createStepgen()
{
    const char* comment = module["Comment"];
    if (comment != nullptr)
    {
        printf("\n%s\n", comment);
    }

    ModuleConfig config(module);
    const int joint = config.integer("Joint Number", 0, JOINTS - 1);
    const char* step = config.pin("Step Pin");
    const char* dir = config.pin("Direction Pin");

    config.claimJoint(joint);
    config.claimPin(step);
    config.claimPin(dir);
    if (!config.accept())
    {
        return config.reason();
    }

    // configure pointers to data source and feedback location
    ptrJointFreqCmd[joint] = &rxData.jointFreqCmd[joint];
    ptrJointFeedback[joint] = &txData.jointFeedback[joint];
    ptrJointEnable = &rxData.jointEnable;

    // create the step generator, register it in the thread
    Module* stepgen = new Stepgen(base_freq, joint, step, dir, STEPBIT, *ptrJointFreqCmd[joint], *ptrJointFeedback[joint], *ptrJointEnable);
    baseThread->registerModule(stepgen);
    baseThread->registerModulePost(stepgen);
    return LOCK_NONE;
}


/***********************************************************************
                METHOD DEFINITIONS
************************************************************************/

Stepgen::Stepgen(int32_t threadFreq, int jointNumber, std::string step, std::string direction, int stepBit, volatile int32_t &ptrFrequencyCommand, volatile int32_t &ptrFeedback, volatile uint8_t &ptrJointEnable) :
	jointNumber(jointNumber),
	step(step),
	direction(direction),
	stepBit(stepBit),
	ptrFrequencyCommand(&ptrFrequencyCommand),
	ptrFeedback(&ptrFeedback),
	ptrJointEnable(&ptrJointEnable)
{
	this->stepPin = new Pin(this->step, OUTPUT);
	this->directionPin = new Pin(this->direction, OUTPUT);
	this->DDSaccumulator = 0;
	this->rawCount = 0;
	this->DDSaddValue = 0;
	this->frequencyCommand = 0;
	this->frequencyScale = (float)(1 << this->stepBit) / (float)threadFreq;
	this->mask = 1 << this->jointNumber;
	this->isEnabled = false;
	this->isForward = false;
	this->pending = 0;
	this->stepIsHigh = false;
	this->stepSetNow = false;
	this->dirPinState = false;			// Pin() initialises outputs low
}

Stepgen::~Stepgen()
{
	if (this->stepPin)
	{
		delete this->stepPin;
		this->stepPin = nullptr;
	}
	if (this->directionPin)
	{
		delete this->directionPin;
		this->directionPin = nullptr;
	}
}


void Stepgen::update()
{
	// Use the standard Module interface to run makePulses()
	this->makePulses();
}

void Stepgen::updatePost()
{
	this->stopPulses();
}

void Stepgen::slowUpdate()
{
	return;
}

AT_QUICKACCESS_SECTION_CODE(void Stepgen::makePulses())
{
	int32_t stepNow = 0;

	// no command from LinuxCNC (comms watchdog in the servo thread) -> no new steps, independent of the main loop
	const bool commsOk = (comms != nullptr) && comms->getStatus();

	this->isEnabled = ((*(this->ptrJointEnable) & this->mask) != 0) && commsOk;

	if (this->isEnabled == true)  												// this Step generator is enables so make the pulses
	{
		this->frequencyCommand = plausibleFrequency(*(this->ptrFrequencyCommand));	// Get the latest frequency command via pointer to the data source
		float addValue = (float)this->frequencyCommand * this->frequencyScale;	// Scale the frequency command to get the DDS add value

		// at most one step every 2nd period: one period high, at least one period low (review K5)
		const float maxAdd = (float)(1L << (this->stepBit - 1));
		if (addValue > maxAdd) addValue = maxAdd;
		if (addValue < -maxAdd) addValue = -maxAdd;
		this->DDSaddValue = (int32_t)addValue;

		stepNow = this->DDSaccumulator;                           				// Save the current DDS accumulator value
		// Update the DDS accumulator with the new add value. It wraps around on purpose: unsigned, a signed overflow is undefined
		this->DDSaccumulator = (int32_t)((uint32_t)this->DDSaccumulator + (uint32_t)this->DDSaddValue);
		stepNow ^= this->DDSaccumulator;                          				// Test for changes in the low half of the DDS accumulator
		stepNow &= (1L << this->stepBit);                         				// Check for the step bit

		if (this->DDSaddValue > 0)												// The sign of the DDS add value indicates the desired direction
		{
			this->isForward = true;
		}
		else if (this->DDSaddValue < 0)
		{
			this->isForward = false;
		}

		if (stepNow)
		{
			// queue the step; a backlog is limited (steps that are never output are never counted either)
			if (this->isForward)
			{
				if (this->pending < 2) this->pending++;
			}
			else
			{
				if (this->pending > -2) this->pending--;
			}
		}

		if (!this->stepIsHigh && (this->pending != 0))
		{
			const bool wantForward = (this->pending > 0);

			if (wantForward != this->dirPinState)
			{
				// direction first, the step follows in the next period (dir setup >= 1 base period)
				this->directionPin->set(wantForward);
				this->dirPinState = wantForward;
			}
			else
			{
				this->stepPin->set(true);
				this->stepIsHigh = true;
				this->stepSetNow = true;
				if (wantForward)
				{
					++this->rawCount;
					--this->pending;
				}
				else
				{
					--this->rawCount;
					++this->pending;
				}
			}
		}

		*(this->ptrFeedback) = this->rawCount;									// Update position feedback every cycle, independent of generated steps
	}
	else
	{
		this->pending = 0;
	}
}


AT_QUICKACCESS_SECTION_CODE(void Stepgen::stopPulses())
{
	// the pulse set in this period stays high until the next period (pulse width = 1 base period, e.g. 25 us)
	if (this->stepSetNow)
	{
		this->stepSetNow = false;
		return;
	}

	if (this->stepIsHigh)
	{
		this->stepPin->set(false);	// Reset step pin
		this->stepIsHigh = false;
	}
}


void Stepgen::setEnabled(bool state)
{
	this->isEnabled = state;
}
