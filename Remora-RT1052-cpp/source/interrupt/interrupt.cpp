#include "interrupt.h"
#include "MIMXRT1052.h"
#include "fsl_common.h"

#include <cstdio>

// Define the vector table, it is only declared in the class declaration
Interrupt* Interrupt::ISRVectorTable[] = {0};

// Constructor
Interrupt::Interrupt(void){}


// Methods

void Interrupt::Register(int interruptNumber, Interrupt* intThisPtr)
{
	printf("Registering interrupt for interrupt number = %d\n", interruptNumber);
	ISRVectorTable[interruptNumber] = intThisPtr;
}

AT_QUICKACCESS_SECTION_CODE(void Interrupt::TIM1_Wrapper(void))
{
	ISRVectorTable[GPT1_IRQn]->ISR_Handler();
}

AT_QUICKACCESS_SECTION_CODE(void Interrupt::TIM2_Wrapper(void))
{
	ISRVectorTable[GPT2_IRQn]->ISR_Handler();
}

