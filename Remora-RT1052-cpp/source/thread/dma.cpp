#include <stdio.h>
#include <string.h>

#include "dma.h"
#include "pruThread.h"
#include "../modules/comms/RemoraComms.h"

#include "fsl_common.h"

int32_t* g_stepgenFillBuffer = stepgenDMAbuffer_0;

// .noinit: survives the reset that every count ends in. restartInit() (safety/restart.cpp) checks it and sets the start value.
__attribute__((section(".noinit.remora_latefills"))) std::atomic<uint32_t> dmaOverrunCount;
std::atomic<uint32_t> dmaMaxFillCycles{0};

std::atomic<uint32_t> DMA::period{0};
std::atomic<bool>     DMA::fillEnabled{false};
DMA*                  DMA::instance = nullptr;

// buffer handled by the last interrupt (review H2), nullptr = none since the start
static int32_t*       s_lastProcessed = nullptr;

// DWT cycle count at the entry of the last interrupt (review A4), valid while s_lastProcessed != nullptr
static uint32_t       s_lastIrqCycles = 0;

// one buffer period in CPU cycles: DMA_BUFFER_SIZE slots, the PIT triggers at 2 * DMA_FREQ
#define DMA_BUFFER_PERIOD_CYCLES	((SystemCoreClock / (2U * DMA_FREQ)) * DMA_BUFFER_SIZE)

extern "C" void HardFault_SafeStop(void);		// semihost_hardfault.c: stop the step DMA, step pins low, reset


// DMA constructor
DMA::DMA(DMA_Type* DMAn, uint32_t frequency, pruThread* owner):
	DMAn(DMAn),
	frequency(frequency),
	owner(owner),
	running(false)
{

}


void DMA::configDMA(void)
{
	instance = this;

	// The Periodic Interrupt Timer (PIT) module
	CLOCK_SetMux(kCLOCK_PerclkMux, 1U);
	CLOCK_SetDiv(kCLOCK_PerclkDiv, 0U);
	PIT_GetDefaultConfig(&this->pitConfig);
	PIT_Init(PIT, &this->pitConfig);

	// PIT channel 0
	PIT_SetTimerPeriod(PIT, kPIT_Chnl_0, CLOCK_GetFreq(kCLOCK_OscClk)/(2 * this->frequency));
	PIT_StartTimer(PIT, kPIT_Chnl_0);

	/* Configure DMAMUX */
	DMAMUX_Init(DMAMUX);
	DMAMUX_EnableAlwaysOn(DMAMUX, STPGEN_DMA_CHANNEL, true);
	DMAMUX_EnableChannel(DMAMUX, STPGEN_DMA_CHANNEL);
	DMAMUX_EnablePeriodTrigger(DMAMUX, STPGEN_DMA_CHANNEL);

	// DMA0 is initialised exactly once. Halt-on-error is off: an error on another channel must not stop the stepgen.
	EDMA_GetDefaultConfig(&this->userConfig);
	this->userConfig.enableHaltOnError = false;
	EDMA_Init(this->DMAn, &this->userConfig);
	EDMA_ResetChannel(this->DMAn, STPGEN_DMA_CHANNEL);

	/* prepare descriptor 0 */
	EDMA_PrepareTransfer((edma_transfer_config_t *)&this->transferConfig, stepgenDMAbuffer_0, sizeof(stepgenDMAbuffer_0[0]), (uint32_t*)&GPIO1->DR_TOGGLE, sizeof(GPIO1->DR_TOGGLE),
						 sizeof(stepgenDMAbuffer_0[0]),
						 sizeof(stepgenDMAbuffer_0[0]) * DMA_BUFFER_SIZE,
						 kEDMA_MemoryToPeripheral);
	EDMA_TcdSetTransferConfig(tcdMemoryPoolPtr, &this->transferConfig, &tcdMemoryPoolPtr[1]);
	EDMA_TcdEnableInterrupts(&tcdMemoryPoolPtr[0], kEDMA_MajorInterruptEnable);

	/* prepare descriptor 1 */
	EDMA_PrepareTransfer((edma_transfer_config_t *)&this->transferConfig, stepgenDMAbuffer_1, sizeof(stepgenDMAbuffer_1[0]), (uint32_t*)&GPIO1->DR_TOGGLE, sizeof(GPIO1->DR_TOGGLE),
						 sizeof(stepgenDMAbuffer_1[0]),
						 sizeof(stepgenDMAbuffer_1[0]) * DMA_BUFFER_SIZE,
						 kEDMA_MemoryToPeripheral);
	EDMA_TcdSetTransferConfig(&tcdMemoryPoolPtr[1], &this->transferConfig, &tcdMemoryPoolPtr[0]);
	EDMA_TcdEnableInterrupts(&tcdMemoryPoolPtr[1], kEDMA_MajorInterruptEnable);

	this->clearBuffers();
	this->installTCDs();

	// Our own interrupt handler (DMA0_DMA16_IRQHandler below), the SDK EDMA handle / callback is not used.
	NVIC_SetPriority(DMA0_DMA16_IRQn, 1);
	NVIC_ClearPendingIRQ(DMA0_DMA16_IRQn);
	EnableIRQ(DMA0_DMA16_IRQn);
}


void DMA::clearBuffers(void)
{
	memset(stepgenDMAbuffer_0, 0, sizeof(stepgenDMAbuffer_0));
	memset(stepgenDMAbuffer_1, 0, sizeof(stepgenDMAbuffer_1));
	__DSB();
}


// Channel must be idle (request disabled). Buffer_0 is played first after a start.
void DMA::installTCDs(void)
{
	EDMA_InstallTCD(this->DMAn, STPGEN_DMA_CHANNEL, tcdMemoryPoolPtr);
	g_stepgenFillBuffer = stepgenDMAbuffer_0;
}


void DMA::startDMA(void)
{
	if (this->running) return;

	// another EDMA_Init() (e.g. NVMPG) could have switched halt-on-error on again
	this->DMAn->CR &= ~DMA_CR_HOE_MASK;

	s_lastProcessed = nullptr;
	this->stopped = false;
	fillEnabled.store(true, std::memory_order_relaxed);
	std::atomic_signal_fence(std::memory_order_seq_cst);
	this->DMAn->SERQ = DMA_SERQ_SERQ(STPGEN_DMA_CHANNEL);
	this->running = true;

	// no printf: started in ST_RUNNING while LinuxCNC is connected, the debug console blocks the main loop (review A5)
}


// Graceful stop, called from thread mode (main loop / lwIP callback) only.
// When the stop is requested one buffer is playing and the other one is already filled. No new steps are computed from
// now on; after two more periods both buffers have been played completely (and cleared by the interrupt), so every step
// that was counted in the feedback has really been output. Only then the channel is stopped.
void DMA::stopDMA(void)
{
	if (!this->running) return;

	fillEnabled.store(false, std::memory_order_relaxed);
	std::atomic_signal_fence(std::memory_order_seq_cst);

	const uint32_t p0 = period.load(std::memory_order_relaxed);
	const uint32_t t0 = DWT->CYCCNT;
	const uint32_t timeout = (SystemCoreClock / 1000U) * 5U;		// 5 ms, a period is 1 ms

	while (((uint32_t)(period.load(std::memory_order_relaxed) - p0) < 2U) &&
		   ((uint32_t)(DWT->CYCCNT - t0) < timeout))
	{
	}

	// stop only our channel - no EDMA_AbortTransfer / EDMA_Deinit (that would gate the DMA0 clock for all channels)
	this->DMAn->CERQ = DMA_CERQ_CERQ(STPGEN_DMA_CHANNEL);
	for (uint32_t i = 0; (i < 10000U) && ((this->DMAn->TCD[STPGEN_DMA_CHANNEL].CSR & DMA_CSR_ACTIVE_MASK) != 0U); i++)
	{
	}
	this->stopped = ((this->DMAn->ERQ & (1UL << STPGEN_DMA_CHANNEL)) == 0U) &&
					((this->DMAn->TCD[STPGEN_DMA_CHANNEL].CSR & DMA_CSR_ACTIVE_MASK) == 0U);

	this->DMAn->CINT = DMA_CINT_CINT(STPGEN_DMA_CHANNEL);
	this->DMAn->CDNE = DMA_CDNE_CDNE(STPGEN_DMA_CHANNEL);
	NVIC_ClearPendingIRQ(DMA0_DMA16_IRQn);

	// A channel that cannot be stopped plays silence from here on. Its TCD must not be replaced while it runs, and without
	// its interrupt the flash erase of a config upload is not taken for a missed interrupt (reset). The caller locks the
	// board (LOCK_DMA_RUNNING), so there is no start any more.
	if (!this->stopped)
	{
		DisableIRQ(DMA0_DMA16_IRQn);
	}
	this->clearBuffers();
	if (this->stopped)
	{
		this->installTCDs();
	}
	s_lastProcessed = nullptr;
	this->running = false;

	// no printf: LinuxCNC may already be asking for the new state (review A5)
}


AT_QUICKACCESS_SECTION_CODE(void DMA::irqHandler(void))
{
	DMA_Type* const base = DMA0;

	if ((base->INT & (1UL << STPGEN_DMA_CHANNEL)) == 0U)
	{
		return;																// channel 16 is not used
	}
	base->CINT = DMA_CINT_CINT(STPGEN_DMA_CHANNEL);

	// The engine loads the next TCD (scatter/gather) as part of the major loop completion. Make sure the load is
	// finished before DLAST_SGA is evaluated: DONE is set at completion and cleared by the TCD load.
	for (uint32_t i = 0; (i < 64U) && ((base->TCD[STPGEN_DMA_CHANNEL].CSR & DMA_CSR_DONE_MASK) != 0U); i++)
	{
	}

	// DLAST_SGA of the TCD now playing points to the TCD of the buffer that just finished -> that buffer is free
	const uint32_t nextTcd = base->TCD[STPGEN_DMA_CHANNEL].DLAST_SGA;
	int32_t* const freeBuffer = (nextTcd == (uint32_t)&tcdMemoryPoolPtr[0]) ? stepgenDMAbuffer_0 : stepgenDMAbuffer_1;

	// Missed interrupt (review H2): the buffers alternate, so the free buffer is never the one handled last time.
	// If it is, two major loops completed with ONE interrupt (latency > one buffer period): the other buffer has
	// been played again with its old toggles - steps that are not in the feedback, and it is playing them right now.
	// That position error cannot be repaired: stop the step output and reset (LinuxCNC sees the link loss).
	if (freeBuffer == s_lastProcessed)
	{
		dmaOverrunCount.fetch_add(1U, std::memory_order_relaxed);
		HardFault_SafeStop();
	}

	// The buffer comparison above only sees an EVEN number of extra major loops (2 completions, 1 interrupt). With 3
	// completions the free buffer alternates back and both buffers have been replayed unnoticed (review A4). Between two
	// interrupts that each handled exactly one completion less than 2 buffer periods pass (the later one started less
	// than a period late), 3 completions take more than 2 periods. The threshold 1.75 periods catches every odd
	// case and only trips on an interrupt that is already more than 0.75 periods late (a late fill anyway).
	const uint32_t t0 = DWT->CYCCNT;
	if (s_lastProcessed != nullptr)
	{
		const uint32_t periodCycles = DMA_BUFFER_PERIOD_CYCLES;
		if ((uint32_t)(t0 - s_lastIrqCycles) > (periodCycles + (periodCycles * 3U) / 4U))
		{
			dmaOverrunCount.fetch_add(1U, std::memory_order_relaxed);
			HardFault_SafeStop();
		}
	}
	s_lastIrqCycles = t0;
	s_lastProcessed = freeBuffer;

	// clear first: if nothing (or not everything) is filled in time, silence is played - never old toggles again
	for (uint32_t i = 0; i < DMA_BUFFER_SIZE; i++)
	{
		freeBuffer[i] = 0;
	}

	period.fetch_add(1U, std::memory_order_relaxed);

	// Only compute new steps while the stepgen runs and LinuxCNC is talking to us. The comms monitor runs in the servo
	// interrupt, so a hanging main loop / lost link ends the release after COMMS_TIMEOUT_MS (in servo periods).
	const bool commsOk = (comms != nullptr) && comms->getStatus();

	if (fillEnabled.load(std::memory_order_relaxed) && commsOk && (instance != nullptr) && (instance->owner != nullptr))
	{
		g_stepgenFillBuffer = freeBuffer;
		instance->owner->run();
	}

	__DSB();		// all buffer writes are complete before the DMA can read them

	// Late fill: the DMA has already started to play the buffer we were writing. Toggles written behind its read
	// position are lost although the steps are counted in the feedback (or a falling edge is played without its rising
	// edge -> inverted step pin). That position error cannot be repaired: same reaction as a missed interrupt (review A4).
	const uint32_t saddr = base->TCD[STPGEN_DMA_CHANNEL].SADDR;
	if ((saddr >= (uint32_t)freeBuffer) && (saddr < (uint32_t)(freeBuffer + DMA_BUFFER_SIZE)))
	{
		dmaOverrunCount.fetch_add(1U, std::memory_order_relaxed);
		HardFault_SafeStop();
	}

	const uint32_t used = DWT->CYCCNT - t0;
	if (used > dmaMaxFillCycles.load(std::memory_order_relaxed))
	{
		dmaMaxFillCycles.store(used, std::memory_order_relaxed);
	}
}


// Replaces the weak handler from the startup code (which would call the SDK EDMA driver handler).
extern "C" AT_QUICKACCESS_SECTION_CODE(void DMA0_DMA16_IRQHandler(void));
extern "C" void DMA0_DMA16_IRQHandler(void)
{
	DMA::irqHandler();
	__DSB();
}
