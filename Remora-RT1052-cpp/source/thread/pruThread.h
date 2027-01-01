#ifndef PRUTHREAD_H
#define PRUTHREAD_H

#include "MIMXRT1052.h"
#include "timer.h"
#include "dma.h"
#include <atomic>

// Standard Template Library (STL) includes
#include <vector>

using namespace std;

class Module;
class DMA;

class pruThread
{

	private:

		pruTimer* 		    TimerPtr = nullptr;
	
		GPT_Type* 	    	timer = nullptr;
		DMA_Type*			DMAn = nullptr;
		IRQn_Type 			irq = (IRQn_Type)0;
		uint32_t 			frequency = 0;

		bool isISRthread = false;		// initialised: objects are heap allocated, memory is random after a cold boot
		bool isDMAthread = false;
		bool hasThreadPost = false;		// run updatePost() vector

		vector<Module*> vThread;		// vector containing pointers to Thread modules
		vector<Module*> vThreadPost;		// vector containing pointers to Thread modules that run after the main vector modules

	public:

		pruThread(GPT_Type*, IRQn_Type, uint32_t);
		pruThread(DMA_Type*, uint32_t);

		void registerModule(Module *module);
		void registerModulePost(Module *module);
		void startThread(void);
        void stopThread(void);
		void run(void);
		void resetModules(void);		// bring module state in line with the hardware after a (DMA) stop

		DMA*				DMAptr = nullptr;
};

#endif

