#include "spindlePwm.h"
#include "../../config/moduleConfig.h"

// Module for RT1052 spindle RPM on pin GPIO1_IO08

/***********************************************************************
                MODULE CONFIGURATION AND CREATION FROM JSON
************************************************************************/

lockReason_t createSpindlePWM()
{
    const char* comment = module["Comment"];
    if (comment != nullptr)
    {
        printf("\n%s\n", comment);
    }

    ModuleConfig config(module);
    const int sp = config.integer("SP[i]", 0, VARIABLES - 1);
    config.ignore("Max RPM");

    config.claimSetPoint(sp);
    config.claimPin("P2_00");		// GPIO_B0_00, fixed in the constructor below: only one spindle
    if (!config.accept())
    {
        return config.reason();
    }

    ptrSetPoint[sp] = &rxData.setPoint[sp];
    Module* spindle = new SpindlePWM(*ptrSetPoint[sp]);
    servoThread->registerModule(spindle);
    return LOCK_NONE;
}


/***********************************************************************
                METHOD DEFINITIONS
************************************************************************/

SpindlePWM::SpindlePWM(volatile float &ptrPwmPulseWidth) :
    ptrPwmPulseWidth(&ptrPwmPulseWidth)
{
    this->srcClock_Hz = (CLOCK_GetFreq(kCLOCK_IpgClk) / QTMR_CLOCK_SOURCE_DIVIDER);
    this->periodCount = this->srcClock_Hz / this->pwmFreqHz;

	// VSD PWM -> Analog 0-10V
	IOMUXC_SetPinMux(IOMUXC_GPIO_B0_00_TMR1_TIMER0, 0U);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_B0_00_TMR1_TIMER0, 0x10B0U);

    qtmr_config_t qtmrConfig;

    QTMR_GetDefaultConfig(&qtmrConfig);
    qtmrConfig.primarySource = QTMR_PRIMARY_SOURCE;
    QTMR_Init(QTMR_BASEADDR, QTMR_PWM_CHANNEL, &qtmrConfig);
}



void SpindlePWM::update()
{

    // Safe state without the main loop (review H1): no valid command from LinuxCNC -> spindle off.
    // The request is clamped BEFORE it is compared: a set point outside 0..100 % (or NaN) no longer restarts the
    // timer in every servo period.
    const bool commsOk = (comms != nullptr) && comms->getStatus();
    float request = commsOk ? *(this->ptrPwmPulseWidth) : 0.0f;

    if (!(request == request))			// NaN
    {
    	request = 0.0f;
    }
    if (request > 100.0f)
    {
    	request = 100.0f;
    }
    if (request < 0.0f)
    {
    	request = 0.0f;
    }

    if (request != this->pwmPulseWidth)
    {
        // PWM duty has changed
        this->pwmPulseWidth = request;


        // manage the Quad Timer inability to handle 0 and 100% conditions
        if (this->pwmPulseWidth == 0.0f)
        {
        	forcePwmOutput(0);
        }
        else if (this->pwmPulseWidth == 100.0f)
        {
        	forcePwmOutput(1);
        }
        else
        {
            /* Counter values to generate a PWM signal */
            this->highCount   = (uint32_t) ((float)this->periodCount * this->pwmPulseWidth) / 100;
            this->lowCount    = this->periodCount - this->highCount;

            if (this->highCount > 0U)
            {
            	this->highCount -= 1U;
            }
            if (this->lowCount > 0U)
            {
            	this->lowCount -= 1U;
            }

            if ((this->base->CHANNEL[this->channel].CTRL & TMR_CTRL_CM_MASK) != 0U)
            {
                /* The timer is running: write the pre-load registers only. The timer takes over COMP1 at the end of the
                 * high time and COMP2 at the end of the low time, when the counter restarts at 0. A compare value written
                 * directly could already be behind the counter, which then runs on to 0xFFFF (C-4). FORCE is not allowed here.
                 * Without interrupts in between: the DMA interrupt could otherwise hold up the second value for several periods.
                 */
                const uint32_t primask = DisableGlobalIRQ();
                this->base->CHANNEL[this->channel].CMPLD1 = (uint16_t)this->lowCount;
                this->base->CHANNEL[this->channel].CMPLD2 = (uint16_t)this->highCount;
                EnableGlobalIRQ(primask);
                return;
            }

            /* The timer is stopped (first start, after 0 % or 100 %): begin with a complete low time, OFLAG low selects COMP1 */
            forcePwmOutput(0);
            this->base->CHANNEL[this->channel].LOAD = 0U;
            this->base->CHANNEL[this->channel].CNTR = 0U;

            /* Setup the compare registers for PWM output: COMP1 = low time, COMP2 = high time */
            this->base->CHANNEL[this->channel].COMP1 = (uint16_t)this->lowCount;
            this->base->CHANNEL[this->channel].COMP2 = (uint16_t)this->highCount;

            /* Setup the pre-load registers for PWM output */
            this->base->CHANNEL[this->channel].CMPLD1 = (uint16_t)this->lowCount;
            this->base->CHANNEL[this->channel].CMPLD2 = (uint16_t)this->highCount;

            this->reg = base->CHANNEL[this->channel].CSCTRL;
            /* Setup the compare load control for COMP1 and COMP2.
             * Load COMP1 when CSCTRL[TCF2] is asserted, load COMP2 when CSCTRL[TCF1] is asserted
             * Both flags are cleared by writing 0
             */
            this->reg &= (uint16_t)(~(TMR_CSCTRL_CL1_MASK | TMR_CSCTRL_CL2_MASK | TMR_CSCTRL_TCF1_MASK | TMR_CSCTRL_TCF2_MASK));
            this->reg |= (TMR_CSCTRL_CL1(kQTMR_LoadOnComp2) | TMR_CSCTRL_CL2(kQTMR_LoadOnComp1));
            this->base->CHANNEL[this->channel].CSCTRL = reg;

            if (this->outputPolarity)
            {
                /* Invert the polarity */
            	this->base->CHANNEL[this->channel].SCTRL |= TMR_SCTRL_OPS_MASK;
            }
            else
            {
                /* True polarity, no inversion */
            	this->base->CHANNEL[this->channel].SCTRL &= ~(uint16_t)TMR_SCTRL_OPS_MASK;
            }

            this->reg =this-> base->CHANNEL[this->channel].CTRL;
            this->reg &= ~(uint16_t)TMR_CTRL_OUTMODE_MASK;
            /* Count until compare value is  reached and re-initialize the counter, toggle OFLAG output
             * using alternating compare register
             */
            this->reg |= (TMR_CTRL_LENGTH_MASK | TMR_CTRL_OUTMODE(kQTMR_ToggleOnAltCompareReg));
            this->base->CHANNEL[this->channel].CTRL = this->reg;

            QTMR_StartTimer(QTMR_BASEADDR, QTMR_PWM_CHANNEL, kQTMR_PriSrcRiseEdge);
        }
    }

    return;
}


void SpindlePWM::slowUpdate()
{
	return;
}

void SpindlePWM::forcePwmOutput(uint8_t value) {
    QTMR_StopTimer(QTMR_BASEADDR, QTMR_PWM_CHANNEL);

    // Set output value using FORCE and VAL
    this->base->CHANNEL[this->channel].SCTRL =
        (TMR_SCTRL_FORCE_MASK | TMR_SCTRL_OEN_MASK | TMR_SCTRL_VAL(value));
}
