#include "extern.h"


// Interrupt priorities (review M1), lower number = higher priority:
//   0  GPT1  base thread   - short (a few us), must not jitter (step pulses, software encoders)
//   1  DMA0  stepgen fill  - 33 us measured with 3 axes, deadline 1 ms (missed interrupts are detected, see dma.cpp)
//   3  GPT2  servo thread  - comms watchdog, safety watchdog, outputs
//   4  GPIO  QDC index, LPUART DMA (NVMPG)
//   5  ENET
// (previously createThreads() set GPT1 = 2 and pruTimer::startTimer() silently overwrote it with 0)
void createThreads(void)
{
    baseThread = new pruThread(GPT1, GPT1_IRQn, base_freq);
    NVIC_SetPriority(GPT1_IRQn, 0);

    servoThread = new pruThread(GPT2, GPT2_IRQn , servo_freq);
    NVIC_SetPriority(GPT2_IRQn , 3);

    dmaThread = new pruThread(DMA0, dma_freq);
}
