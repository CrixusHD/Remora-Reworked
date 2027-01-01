#include "fsl_common.h"
#include "fsl_gpt.h"
#include "interrupt.h"
#include "../modules/qdc/portInterrupt.h"

extern "C" {

	AT_QUICKACCESS_SECTION_CODE(void GPT1_IRQHandler(void));
	void GPT1_IRQHandler(void)
	{
		if(GPT_GetStatusFlags(GPT1, kGPT_OutputCompare1Flag))
		{
			GPT_ClearStatusFlags(GPT1, kGPT_OutputCompare1Flag);
			Interrupt::TIM1_Wrapper();
		}
		__DSB();
	}

	AT_QUICKACCESS_SECTION_CODE(void GPT2_IRQHandler(void));
	void GPT2_IRQHandler(void)
	{
		if(GPT_GetStatusFlags(GPT2, kGPT_OutputCompare1Flag))
		{
			GPT_ClearStatusFlags(GPT2, kGPT_OutputCompare1Flag);
			Interrupt::TIM2_Wrapper();
		}
		__DSB();
	}

	//GPIO_Combined_IRQHandlers
	AT_QUICKACCESS_SECTION_CODE(void GPIO3_Combined_0_15_IRQHandler(void));
	void GPIO3_Combined_0_15_IRQHandler(void)
	{
		portInterrupt::GPIO34_Combined_Wrapper(GPIO3_Combined_0_15_IRQn);
		__DSB();
	}

	AT_QUICKACCESS_SECTION_CODE(void GPIO3_Combined_16_31_IRQHandler(void));
	void GPIO3_Combined_16_31_IRQHandler(void)
	{
		portInterrupt::GPIO34_Combined_Wrapper(GPIO3_Combined_16_31_IRQn);
		__DSB();
	}

	AT_QUICKACCESS_SECTION_CODE(void GPIO4_Combined_0_15_IRQHandler(void));
	void GPIO4_Combined_0_15_IRQHandler(void)
	{
		portInterrupt::GPIO34_Combined_Wrapper(GPIO4_Combined_0_15_IRQn);
		__DSB();
	}

	AT_QUICKACCESS_SECTION_CODE(void GPIO4_Combined_16_31_IRQHandler(void));
	void GPIO4_Combined_16_31_IRQHandler(void)
	{
		portInterrupt::GPIO34_Combined_Wrapper(GPIO4_Combined_16_31_IRQn);
		__DSB();
	}

}
