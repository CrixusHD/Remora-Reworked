#ifndef DMA_H
#define DMA_H

#include "MIMXRT1052.h"
#include <stdint.h>
#include <atomic>

#include "fsl_pit.h"
#include "fsl_dmamux.h"
#include "fsl_edma.h"

#include "extern.h"

#define STPGEN_DMA_CHANNEL       0U	// NVMGP uses channel 1 and 2

class pruThread;

// Buffer the DMA stepgen modules have to fill in the current run of the DMA thread.
// Written and read only inside DMA0_DMA16_IRQHandler (the modules run in that ISR).
extern int32_t* g_stepgenFillBuffer;

// Diagnostics (written in the DMA ISR, read in the main loop)
extern std::atomic<uint32_t> dmaOverrunCount;		// fills that were not finished before the DMA started to play the buffer
extern std::atomic<uint32_t> dmaMaxFillCycles;		// longest buffer fill (zeroing + modules) in CPU cycles


/*
 * DMA step generator timing source.
 *
 * Two TCDs play stepgenDMAbuffer_0 / _1 in a scatter/gather ping-pong to GPIO1->DR_TOGGLE, one 32 bit word per PIT
 * trigger. When one buffer has been played completely, the major loop interrupt
 *   1. clears that buffer immediately  -> a period that is not refilled in time plays silence, never stale toggles
 *   2. lets the DMA thread modules fill it (only while the stepgen is running and the ethernet link is up)
 * The fill therefore does not depend on the main loop (lwIP, printf, flash) any more.
 *
 * Only channel STPGEN_DMA_CHANNEL is ever started / stopped; DMA0 is initialised once and never de-initialised,
 * other users of DMA0 (NVMPG LPUART on channel 1 and 2) are not affected.
 */
class DMA
{
	private:

		DMA_Type* 	    		DMAn;
		uint32_t 				frequency;
		pruThread*				owner;			// thread whose modules are run from the DMA interrupt
		volatile bool			running;		// written in thread mode, read by the safety watchdog in the servo ISR
		bool					stopped = true;	// channel really stands still, set by stopDMA() (thread mode only)

		edma_transfer_config_t 	transferConfig;
		edma_config_t 			userConfig;
		pit_config_t 			pitConfig;

		static DMA*				instance;

		void installTCDs(void);
		void clearBuffers(void);

	public:

		DMA(DMA_Type*, uint32_t, pruThread*);
		void configDMA(void);		// once, at boot
		void startDMA(void);		// start playing (buffers are empty, the first fill happens on the first interrupt)
        void stopDMA(void);			// graceful stop: all steps already put into the buffers are output before the channel stops
        bool isRunning(void) const { return this->running; }
        bool isStopped(void) const { return this->stopped; }	// false after stopDMA(): the channel cannot be stopped

        static void irqHandler(void);

		static std::atomic<uint32_t>	period;			// number of buffers played completely
		static std::atomic<bool>		fillEnabled;	// fill the free buffer from the interrupt
};

#endif
