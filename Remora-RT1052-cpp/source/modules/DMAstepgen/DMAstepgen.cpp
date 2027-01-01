#include "DMAstepgen.h"
#include "fsl_common.h"
#include "../../thread/dma.h"
#include "../../config/moduleConfig.h"
#include "../stepgen/stepgen.h"		// plausibleFrequency()

// the DMA toggles GPIO1 only, so all step/dir pins are on GPIO1
#define DMA_QUIET_PERIODS	4	// periods without steps before the pins are re-synchronised (buffers are certainly drained)
#define FALL_AGE_MAX		(1 << 20)	// saturation for fallAge (slots), far beyond any dir hold time
#define DIR_TIME_MISSING	5	// Dir Hold / Dir Setup in slots (1 us) if the configuration does not give them (A-4)

volatile uint32_t dmaPinResyncCount = 0;
extern "C" { volatile uint32_t g_dmaStepPinMask = 0; }



/***********************************************************************
                MODULE CONFIGURATION AND CREATION FROM JSON     
************************************************************************/

lockReason_t createDMAstepgen()
{
    const char* comment = module["Comment"];
    if (comment != nullptr)
    {
        printf("\n%s\n", comment);
    }

    ModuleConfig config(module);
    const int joint = config.integer("Joint Number", 0, JOINTS - 1);

    // The DMA writes GPIO1->DR_TOGGLE only: both pins must be valid GPIO1 pins. Any other port would toggle an
    // unrelated GPIO1 pin with the same number (review M2).
    const char* step = config.pin("Step Pin", 1U << 1);
    const char* dir = config.pin("Direction Pin", 1U << 1);

    // timings in DMA slots (1 us), stored in 8 bit, 0 = 1 slot. Many drives need more than 1 us around a direction change:
    // a missing direction time is DIR_TIME_MISSING, a given one is used as it is (A-4)
    const int stepLength = config.integer("Step Length", 0, 255);
    const int stepSpace = config.integer("Step Space", 0, 255);
    const int dirHold = config.integerOr("Dir Hold", DIR_TIME_MISSING, 0, 255);
    const int dirSetup = config.integerOr("Dir Setup", DIR_TIME_MISSING, 0, 255);

    config.claimJoint(joint);
    config.claimPin(step);
    config.claimPin(dir);
    if (!config.accept())
    {
        return config.reason();
    }

    for (const char* key : {"Dir Hold", "Dir Setup"})
    {
        if (!module.containsKey(key))
        {
            printf("DMAstepgen joint %d: \"%s\" is missing, using %d us\n", joint, key, DIR_TIME_MISSING);
        }
    }

    // configure pointers to data source and feedback location
    ptrJointFreqCmd[joint] = &rxData.jointFreqCmd[joint];
    ptrJointFeedback[joint] = &txData.jointFeedback[joint];
    ptrJointEnable = &rxData.jointEnable;

    // create the step generator, register it in the thread
    Module* stepgen = new DMAstepgen(DMA_FREQ, joint, step, dir, DMA_BUFFER_SIZE, STEPBIT, *ptrJointFreqCmd[joint], *ptrJointFeedback[joint], *ptrJointEnable, stepLength, stepSpace, dirHold, dirSetup);
    dmaThread->registerModule(stepgen);
    return LOCK_NONE;
}


/***********************************************************************
                METHOD DEFINITIONS
************************************************************************/

DMAstepgen::DMAstepgen(int32_t threadFreq, int jointNumber, std::string step, std::string direction, int DMAbufferSize, int stepBit, volatile int32_t &ptrFrequencyCommand, volatile int32_t &ptrFeedback, volatile uint8_t &ptrJointEnable, uint8_t stepLength, uint8_t stepSpace, uint8_t dirHold, uint8_t dirSetup) :
	jointNumber(jointNumber),
	step(step),
	direction(direction),
	DMAbufferSize(DMAbufferSize),
	stepBit(stepBit),
	ptrFrequencyCommand(&ptrFrequencyCommand),
	ptrFeedback(&ptrFeedback),
	ptrJointEnable(&ptrJointEnable),
	stepLength(stepLength),
	stepSpace(stepSpace),
	dirHold(dirHold),
	dirSetup(dirSetup)
{
	uint8_t pin, pin2;

	stepDMAbuffer = g_stepgenFillBuffer;


	this->stepPin = new Pin(this->step, OUTPUT);
	this->directionPin = new Pin(this->direction, OUTPUT);
	this->accumulator = 0;
	this->remainder = 0;
	this->stepLow = 0;
	this->rawCount = 0;
	this->addValue = 0;
	this->oldaddValue = 0;
	this->prevRemainder = 0;
	this->stepPos = 0;
	this->dirPos = 0;
	this->stepHigh = 0;
	this->isStepping = false;
	this->dirChange = false;
	this->quietCount = 0;
	this->disabledCount = 0;
	this->lastFallPos = -1;
	this->fallAge = 0;					// unknown history: assume a falling edge just happened (full dir hold)
	this->frequencyCommand = 0;
	this->mask = 1 << this->jointNumber;
	this->isEnabled = false;
	this->dir = false;
	this->dirState = false;

	if (this->stepLength == 0) this->stepLength = 1;
	if (this->stepSpace == 0) this->stepSpace = 1;
	if (this->dirHold == 0) this->dirHold = 1;
	if (this->dirSetup == 0) this->dirSetup = 1;

	this->minAddValue = (this->stepLength + this->stepSpace) * (RESOLUTION / 2);

	// pin numbers (validated in createDMAstepgen(): GPIO1, 0 ... 31)
	uint8_t port = 0;
	pin = 0;
	pin2 = 0;
	(void)Pin::parse(this->step, port, pin);
	(void)Pin::parse(this->direction, port, pin2);
	this->stepMask = 1UL << pin;
	this->dirMask = 1UL << pin2;

	g_dmaStepPinMask = g_dmaStepPinMask | this->stepMask;
}

DMAstepgen::~DMAstepgen()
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


void DMAstepgen::update()
{
	// Use the standard Module interface to run makePulses()
	this->makePulses();
}

void DMAstepgen::updatePost()
{
	this->stopPulses();
}

void DMAstepgen::slowUpdate()
{
	return;
}

AT_QUICKACCESS_SECTION_CODE(void DMAstepgen::makePulses())
{
	/*
	(1) steplen
	(2) stepspace
	(3) dirhold
	(4) dirsetup

			   _____         _____               _____
	STEP  ____/     \_______/     \_____________/     \______
			  |     |       |     |             |     |
	Time      |-(1)-|--(2)--|-(1)-|--(3)--|-(4)-|-(1)-|
										  |__________________
	DIR   ________________________________/

	 */


	// runs inside the DMA interrupt: the buffer to fill is the one the DMA has just finished (already cleared)
	stepDMAbuffer = g_stepgenFillBuffer;
	this->lastFallPos = -1;

	this->isEnabled = ((*(this->ptrJointEnable) & this->mask) != 0);

	if (this->isEnabled)  									// this Step generator is enabled so make the pulses
	{
		this->disabledCount = 0;
		this->frequencyCommand = plausibleFrequency(*(this->ptrFrequencyCommand));	// Get the latest frequency command via pointer to the data source
		if (this->frequencyCommand != 0)
		{
			this->quietCount = 0;
			this->oldaddValue = this->addValue;

			// Schutz vor Division durch 0
			int32_t absFreq = std::abs(this->frequencyCommand);
			if (absFreq == 0) absFreq = 1;

			this->addValue = (BUFFER_COUNTS * PRU_SERVOFREQ) / absFreq;

			if (this->addValue < this->minAddValue)
			{
				this->addValue = this->minAddValue;			// limit the frequency to step requirements
			}

			// get the current dir output
			// Software-Zustand statt GPIO lesen: der Pin hinkt dem DMA-Puffer 1-2 Zyklen hinterher,
			// ein bereits eingereihter Toggle wuerde sonst erneut eingereiht (Richtung kippt zurueck)
			this->oldDir = this->dirState;
			this->dir = (this->frequencyCommand >= 0);

			if (this->dir != this->oldDir)
			{
				this->dirChange = true;
			}

			if (this->dirChange)
			{
				if (this->isStepping)
				{
					this->dirPos = this->stepLow + this->dirHold;
				}
				else if (this->fallAge < this->dirHold)
				{
					// the last falling edge was in the previous buffer(s): respect dir hold across the buffer border
					// (all in DMA slots - the former code compared prevRemainder [counts] with dirHold [slots])
					this->dirPos = this->dirHold - this->fallAge;
				}
				else
				{
					this->dirPos = 0;
				}

				// BUGFIX: Out of Bounds Absicherung für DMA Buffer
				if (this->dirPos >= DMA_BUFFER_SIZE)
				{
					this->dirPos = DMA_BUFFER_SIZE - 1;
				}

				*(stepDMAbuffer + this->dirPos) |= this->dirMask;
				this->dirState = this->dir;
			}

			// finish the step from the previous period if needed
			if (this->isStepping)
			{
				if (this->stepLow < DMA_BUFFER_SIZE)
				{
					*(stepDMAbuffer + this->stepLow) |= this->stepMask;
					this->lastFallPos = this->stepLow;
				}
				this->stepLow = 0;
				this->isStepping = false;
			}

			// accumulator cannot go negative, so keep prevRemainder within limits
			if (this->prevRemainder > this->addValue)
			{
				this->prevRemainder = this->addValue;
			}

			// A step exactly on the buffer border belongs to slot 0 of the next buffer. Pulled forward to the last slot it
			// could meet the falling edge of the step before: two toggles in one slot are none, the step is lost (A-1).
			if (this->addValue - this->prevRemainder < BUFFER_COUNTS)
			{
				// at least one step in this period
				this->accumulator = this->addValue - this->prevRemainder;

				if (this->dirChange)
				{
					// OPTIMIERUNG: Shift >> 1 statt / 2
					this->stepPos = (this->dirPos + this->dirSetup) * (RESOLUTION >> 1);
					if (this->accumulator < this->stepPos)
					{
						this->accumulator = this->stepPos;
					}
				}

				this->remainder = BUFFER_COUNTS - this->accumulator;

				this->makeStep();

				while (this->remainder > this->addValue)
				{
					// we can still step in this period
					this->accumulator = this->accumulator + this->addValue;
					this->remainder = BUFFER_COUNTS - this->accumulator;
					this->makeStep();
				}

				// reset accumulator and carry remainder into the next period
				this->accumulator = 0;
				this->prevRemainder = this->remainder;
				this->dirChange = false;
			}
			else
			{
				this->prevRemainder = this->prevRemainder + BUFFER_COUNTS;
				this->dirChange = false;
			}
		}
		else
		{
			// Stillstand: ausstehende fallende Flanke noch ausgeben, dann Phase (prevRemainder) zuruecksetzen
			if (this->isStepping)
			{
				if (this->stepLow < DMA_BUFFER_SIZE)
				{
					*(stepDMAbuffer + this->stepLow) |= this->stepMask;
					this->lastFallPos = this->stepLow;
				}
				this->stepLow = 0;
				this->isStepping = false;
				this->quietCount = 0;		// toggles were queued in this period
			}
			this->prevRemainder = 0;
			this->addValue = 0;

			// at standstill all toggles are played out after a few periods: heal any pin/software mismatch
			if (this->quietCount < DMA_QUIET_PERIODS)
			{
				this->quietCount++;
				if (this->quietCount == DMA_QUIET_PERIODS)
				{
					this->resyncPins();
				}
			}
		}

		// age of the last falling edge, seen from the start of the next buffer
		if (this->lastFallPos >= 0)
		{
			this->fallAge = DMA_BUFFER_SIZE - this->lastFallPos;
		}
		else if (this->fallAge < FALL_AGE_MAX)
		{
			this->fallAge = this->fallAge + DMA_BUFFER_SIZE;
		}

		// Feedback in jedem Zyklus an LinuxCNC melden, unabhaengig von erzeugten Schritten
		*(this->ptrFeedback) = this->rawCount;
	}
	else
	{
		// Disabled (review H3): the buffer that is playing right now may still contain toggles of this axis (a step
		// edge or a direction change). Forcing the pins immediately would let these toggles invert step / direction
		// afterwards. So: no new steps, finish a pending falling edge, and only force the pins to their rest level
		// when every queued toggle has certainly been played (DMA_QUIET_PERIODS periods later).
		if (this->isStepping)
		{
			if (this->stepLow < DMA_BUFFER_SIZE)
			{
				*(stepDMAbuffer + this->stepLow) |= this->stepMask;
				this->lastFallPos = this->stepLow;
			}
			this->disabledCount = 0;		// toggles were queued in this period
		}
		this->stepLow = 0;
		this->isStepping = false;
		this->dirChange = false;
		this->prevRemainder = 0;
		this->addValue = 0;
		this->quietCount = 0;

		if (this->disabledCount < DMA_QUIET_PERIODS)
		{
			this->disabledCount++;
			if (this->disabledCount == DMA_QUIET_PERIODS)
			{
				// atomic DR_CLEAR: cannot race with the DMA toggles of the other axes
				GPIO1->DR_CLEAR = this->stepMask | this->dirMask;
				this->dirState = false;
				this->dir = false;
				this->fallAge = 0;		// the pin was just forced low: full dir hold before the next direction change
			}
		}

		if (this->disabledCount < DMA_QUIET_PERIODS)
		{
			if (this->lastFallPos >= 0)
			{
				this->fallAge = DMA_BUFFER_SIZE - this->lastFallPos;
			}
			else if (this->fallAge < FALL_AGE_MAX)
			{
				this->fallAge = this->fallAge + DMA_BUFFER_SIZE;
			}
		}
	}
}


// Called by the DMA thread after a graceful stop (DMA channel idle, both buffers played and cleared).
// The software state is taken over from the real pins, so a restart never inverts step or direction.
void DMAstepgen::reset()
{
	GPIO1->DR_CLEAR = this->stepMask;							// step pin rests low
	this->dirState = ((GPIO1->DR & this->dirMask) != 0);		// keep the direction the pin really has
	this->dir = this->dirState;
	this->isStepping = false;
	this->stepLow = 0;
	this->dirChange = false;
	this->prevRemainder = 0;
	this->accumulator = 0;
	this->addValue = 0;
	this->quietCount = 0;
	this->lastFallPos = -1;
	this->fallAge = 0;			// step pin was just cleared: full dir hold before the next direction change
}


// Called at standstill only, when no toggles of this axis are in flight any more.
// The pins are driven with DR_TOGGLE, so one lost or replayed toggle would otherwise stay in the
// pin state until the next reset. Atomic DR_SET / DR_CLEAR cannot race with the DMA toggles of other axes.
void DMAstepgen::resyncPins()
{
	uint32_t dr = GPIO1->DR;

	if (dr & this->stepMask)
	{
		GPIO1->DR_CLEAR = this->stepMask;		// step pin must rest low
		dmaPinResyncCount = dmaPinResyncCount + 1;
	}

	bool dirPinLevel = ((dr & this->dirMask) != 0);
	if (dirPinLevel != this->dirState)
	{
		if (this->dirState)
		{
			GPIO1->DR_SET = this->dirMask;
		}
		else
		{
			GPIO1->DR_CLEAR = this->dirMask;
		}
		dmaPinResyncCount = dmaPinResyncCount + 1;
	}
}


AT_QUICKACCESS_SECTION_CODE(void DMAstepgen::makeStep())
{
	// OPTIMIERUNG: Bitshift statt Division
	this->stepPos = this->accumulator / (RESOLUTION >> 1);
	this->stepHigh = this->stepPos;

	// respect direction setup time
	if (this->dirChange && this->stepHigh == 0)
	{
		this->stepHigh = this->dirSetup;
	}

	this->stepLow = this->stepHigh + this->stepLength;

	// BUGFIX: Bounds checking gegen DMA Buffer Size
	if (this->stepHigh < DMA_BUFFER_SIZE)
	{
		*(stepDMAbuffer + this->stepHigh) |= this->stepMask;
	}

	this->stepHigh = 0;
	this->isStepping = true;

	// update the raw step count
	if (this->dir)
	{
		this->rawCount++;
	}
	else
	{
		this->rawCount--;
	}

	// put step low into DMA buffer
	// step low could be in the next period (buffer)
	if (this->stepLow <= DMA_BUFFER_SIZE - 1)
	{
		// put step low into DMA buffer
		*(stepDMAbuffer + this->stepLow) |= this->stepMask;
		this->lastFallPos = this->stepLow;
		this->stepLow = 0;
		this->isStepping = false;
	}
	else
	{
		this->stepLow = this->stepLow - DMA_BUFFER_SIZE;
	}
}


void DMAstepgen::stopPulses()
{

}


void DMAstepgen::setEnabled(bool state)
{
	this->isEnabled = state;
}
