#include <cstdio>

#include "pruThread.h"
#include "../modules/module.h"


using namespace std;

// Thread constructor
pruThread::pruThread(GPT_Type* timer, IRQn_Type irq, uint32_t frequency) :
	timer(timer),
	irq(irq),
	frequency(frequency)
{
	printf("Creating timer ISR thread %d\n", (int)this->frequency);
	this->isISRthread = true;
}


pruThread::pruThread(DMA_Type* DMAn, uint32_t frequency) :
	DMAn(DMAn),
	frequency(frequency)
{
	printf("Creating DMA thread %d\n", (int)this->frequency);
	DMAptr = new DMA(this->DMAn, this->frequency, this);
	this->DMAptr->configDMA();
	this->isDMAthread = true;
}


void pruThread::startThread(void)
{
	if (isISRthread)
	{
		TimerPtr = new pruTimer(this->timer, this->irq, this->frequency, this);
	}
	else if (isDMAthread)
	{
		this->DMAptr->startDMA();
	}
}

void pruThread::stopThread(void)
{
	if (isISRthread)
	{
		if (this->TimerPtr != nullptr)		// the thread may not have been started yet (e.g. config upload during boot)
		{
			this->TimerPtr->stopTimer();
		}
	}
	else if (isDMAthread)
	{
		this->DMAptr->stopDMA();		// graceful: waits until all queued steps are output
		this->resetModules();
	}

}


void pruThread::registerModule(Module* module)
{
	this->vThread.push_back(module);
}


void pruThread::registerModulePost(Module* module)
{
	this->vThreadPost.push_back(module);
	this->hasThreadPost = true;
}


// Runs in interrupt context (timer ISR or DMA ISR). Local iterators: no shared state with resetModules().
void pruThread::run(void)
{
	// iterate over the Thread pointer vector to run all instances of Module::runModule()
	for (Module* m : vThread) m->runModule();

	// iterate over the second vector that contains module pointers to run after (post) the main vector
	if (hasThreadPost)
	{
		for (Module* m : vThreadPost) m->runModulePost();
	}
}


void pruThread::resetModules(void)
{
	for (Module* m : vThread) m->reset();
}
