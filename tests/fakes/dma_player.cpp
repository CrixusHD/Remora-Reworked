#include "dma_player.h"
#include "link.h"

#define CYCLES_PER_SLOT (FAKE_CPU_HZ / 1000000U)

namespace dmaPlayer
{
	int64_t slot = 0;
	int		irqLatency = 10;
	bool	irqBlocked = false;
	bool	linkUp = true;
	int		safeStops = 0;
	void	(*onServo)(void) = nullptr;

	static uint64_t		nextSlotAt = 0;
	static edma_tcd_t*	tcd = nullptr;
	static uint32_t		slotIndex = 0;
	static int64_t		irqAt = 0;
	static bool			servoPending = false;
}
using namespace dmaPlayer;

extern "C" void DMA0_DMA16_IRQHandler(void);
extern "C" void HardFault_SafeStop(void)
{
	safeStops++;
	fakeDma0.ERQ = 0U;						// hält den Schritt-DMA an, dann Reset
	throw FakeReset();
}

void EDMA_InstallTCD(DMA_Type*, uint32_t channel, edma_tcd_t* first)
{
	if ((channel != 0U) || (first->transfer.destination != (void*)&GPIO1->DR_TOGGLE)) abort();
	tcd = first;
	slotIndex = 0;
}

static void playSlot(void)
{
	auto& hw = fakeDma0.TCD[0];

	if (fakeDma0.ERQ & 1U)
	{
		const uint32_t word = (uint32_t)tcd->transfer.source[slotIndex++];
		if (word != 0U) GPIO1->DR_TOGGLE = word;
		if (slotIndex == tcd->transfer.slots)
		{
			const bool interrupt = tcd->interrupt;
			tcd = tcd->next;
			slotIndex = 0;
			if (interrupt && !fakeDmaIrqPending) { fakeDmaIrqPending = true; irqAt = slot + irqLatency; }
		}
		hw.SADDR = (uint32_t)(uintptr_t)(tcd->transfer.source + slotIndex);
		hw.DLAST_SGA = (int32_t)(uint32_t)(uintptr_t)tcd->next;
	}

	if (fakeDmaIrqPending && fakeDmaIrqEnabled && !irqBlocked && !fakeIrqLocked && (slot >= irqAt))
	{
		fakeDmaIrqPending = false;
		fakeDma0.INT = 1U;
		DMA0_DMA16_IRQHandler();
		fakeDma0.INT = 0U;
	}

	if ((slot % 1000) == 500) servoPending = true;
	if (servoPending && !fakeIrqLocked)
	{
		servoPending = false;
		if (linkUp && (comms != nullptr)) fakeLink::send();
		if (comms != nullptr) comms->runModule();
		if (onServo != nullptr) onServo();
	}
	slot++;
}

// Die Firmware wartet z. B. in stopDMA() auf DWT->CYCCNT: auch dann läuft die Hardware weiter.
static void catchUp(void)
{
	while (nextSlotAt <= fakeCycles)
	{
		nextSlotAt += CYCLES_PER_SLOT;
		playSlot();
	}
}

void dmaPlayer::init(void)
{
	fakeOnAdvance = nullptr;
	fakeIrqLocked = false;
	fakeDmaIrqPending = false;
	fakeDma0.ERQ = 0U;
	fakeDma0.INT = 0U;
	fakeDma0.TCD[0].CSR = 0U;
	fakeDma0.ignoreStop = false;
	fakeGpio[1].change(0U);
	slot = 0;
	irqLatency = 10;
	irqBlocked = false;
	linkUp = true;
	safeStops = 0;
	onServo = nullptr;
	servoPending = false;
	nextSlotAt = fakeCycles;

	for (int i = 0; i < JOINTS; i++) rxData.jointFreqCmd[i] = 0;
	rxData.jointEnable = 0;
	comms = new RemoraComms();
	fakeLink::startBoard();
	dmaThread = new pruThread(DMA0, DMA_FREQ);
	fakeOnAdvance = catchUp;
}

// wie ST_RUNNING und ST_RESET in main(): gestartet wird nur mit Freigabe, eine neue Freigabe gibt es erst nach dem Stopp
void dmaPlayer::startThread(void)
{
	for (int i = 0; !comms->getStatus(); i++)
	{
		if (i == 20) { fprintf(stderr, "  dma_player: keine Freigabe\n"); abort(); }
		runMs(1);
	}
	comms->setStepDmaStopped(false);
	dmaThread->startThread();
}

void dmaPlayer::stopThread(void)
{
	dmaThread->stopThread();
	comms->setStepDmaStopped(dmaThread->DMAptr->isStopped());
}

void dmaPlayer::startConnected(void)
{
	startThread();
	runMs(3);
}

void dmaPlayer::run(int64_t slots)
{
	const int64_t end = slot + slots;
	while (slot < end) fakeAdvance(CYCLES_PER_SLOT);
}
