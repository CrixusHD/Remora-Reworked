#ifndef SPINDLEPWM_H
#define SPINDLEPWM_H

#include "fsl_iomuxc.h"
#include "fsl_qtmr.h"

#include "../module.h"

#include "extern.h"

#define QTMR_BASEADDR              	TMR1
#define QTMR_PWM_CHANNEL           	kQTMR_Channel_0
#define QTMR_PRIMARY_SOURCE       	(kQTMR_ClockDivide_32)
#define QTMR_CLOCK_SOURCE_DIVIDER 	(32U)
#define PWM_FREQ					100

lockReason_t createSpindlePWM(void);		// LOCK_NONE = created

class SpindlePWM : public Module
{
	private:

        volatile float*				ptrPwmPulseWidth; 	// pointer to the data source
        float 						pwmPulseWidth = -1.0f;        // Pulse width (%) applied, -1 = nothing applied yet

    	TMR_Type*					base = QTMR_BASEADDR;
    	qtmr_channel_selection_t 	channel = QTMR_PWM_CHANNEL;
    	uint32_t 					pwmFreqHz = PWM_FREQ;
    	bool 						outputPolarity = false;
    	uint32_t 					srcClock_Hz = 0;

        uint32_t 					periodCount = 0;
        uint32_t					highCount;
		uint32_t 					lowCount;
        uint16_t 					reg;

        void forcePwmOutput(uint8_t value);

	public:

		SpindlePWM(volatile float&);
		virtual ~SpindlePWM() = default;

		virtual void update(void);          // Module default interface
		virtual void slowUpdate(void);      // Module default interface
};

#endif

