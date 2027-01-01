#ifndef DMASTEPGEN_H
#define DMASTEPGEN_H

#include <cstdint>
#include <string>
#include <cstring>
#include <sys/errno.h>

#include "../module.h"
#include "../../drivers/pin/pin.h"

#include "extern.h"

lockReason_t createDMAstepgen(void);		// LOCK_NONE = created

// diagnostic: number of times the pin state had to be corrected at standstill
extern volatile uint32_t dmaPinResyncCount;

// all GPIO1 step pin masks of the DMA stepgens (used by the HardFault handler to force the step outputs low)
extern "C" volatile uint32_t g_dmaStepPinMask;

class DMAstepgen : public Module
{
  private:

    int mask;

    int jointNumber;              			// LinuxCNC joint number
    std::string step, direction;	 		// physical pins connections
    uint16_t DMAbufferSize;					// DMA buffer size
    int32_t stepBit;
    volatile int32_t *ptrFrequencyCommand; 	// pointer to frequency command
    volatile int32_t *ptrFeedback;       	// pointer to feedback
    volatile uint8_t *ptrJointEnable;

    uint8_t stepLength;						// step time in DMA periods
    uint8_t stepSpace;						// step space in DMA periods
    uint8_t dirHold;						// direction hold in DMA periods
    uint8_t dirSetup;						// direction setup in DMA periods

    int32_t *stepDMAbuffer;					// buffer to fill in this period (g_stepgenFillBuffer, set by the DMA ISR)

    uint32_t stepMask;						// step pin mask
    uint32_t dirMask;						// direction pin mask

    bool isEnabled;
    bool dir;								// direction of this period
    bool oldDir;							// direction of previous period
    bool dirState;							// direction level as queued into the DMA buffer (not yet necessarily on the pin)
    bool holdDDS;
    bool isStepping;
    bool dirChange;
    uint8_t quietCount;						// consecutive periods without any step output
    uint8_t disabledCount;					// periods without queued toggles while disabled (pins forced once drained)
    int16_t lastFallPos;					// slot of the last step falling edge written into the current buffer, -1 = none
    int32_t fallAge;						// slots from the last step falling edge to the start of the buffer being filled

    int32_t frequencyCommand;
    int32_t rawCount;
    int32_t DDSaccumulator;
    int32_t accumulator;
  	int32_t	addValue;
  	int32_t	minAddValue;
  	int32_t oldaddValue;
  	int32_t remainder;
  	int32_t prevRemainder;
  	// int32: (dirPos + dirSetup) * RESOLUTION/2 reaches ~380000 and overflowed the former int16_t (review K4):
  	// the first step after a direction change then came BEFORE the direction toggle
  	int32_t stepPos;
  	int32_t dirPos;
  	int32_t stepHigh;
  	int32_t stepLow;

  	void makeStep();
  	void resyncPins();

  public:

    DMAstepgen(int32_t, int, std::string, std::string, int, int, volatile int32_t&, volatile int32_t&, volatile uint8_t&, uint8_t, uint8_t, uint8_t, uint8_t);
    virtual ~DMAstepgen(); // Destruktor hinzugefügt

    Pin *stepPin, *directionPin, *debug;

    virtual void update(void);
    virtual void updatePost(void);
    virtual void slowUpdate(void);
    virtual void reset(void);
    void makePulses();
    void stopPulses();
    void setEnabled(bool);
};

#endif