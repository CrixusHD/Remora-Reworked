// Spielt die Puffer ab wie eDMA und PIT (1 Slot = 1 us) und ruft den echten DMA-Interrupt der Firmware auf. Dazu läuft
// jede Millisekunde der Servo-Thread mit der echten Verbindungsüberwachung.
#pragma once
#include "extern.h"

struct FakeReset {};						// HardFault_SafeStop(): die Firmware kehrt daraus nicht zurück

namespace dmaPlayer
{
	extern int64_t slot;					// Zeit in Slots (us)
	extern int	   irqLatency;				// Slots vom Pufferende bis zum Interrupt
	extern bool	   irqBlocked;				// der DMA-Interrupt kommt nicht mehr dran
	extern bool	   linkUp;					// jede Millisekunde kommt ein WRITE von LinuxCNC (fakes/link.h)
	extern int	   safeStops;				// Aufrufe von HardFault_SafeStop()
	extern void	   (*onServo)(void);		// zusätzlich im Servo-Takt

	void init(void);						// Zustand zurücksetzen, neuer DMA-Thread, neue Verbindungsüberwachung
	void startThread(void);					// auf die Freigabe warten, dann den DMA-Thread starten
	void stopThread(void);
	void startConnected(void);				// startThread() und 3 ms Vorlauf
	void run(int64_t slots);
	inline void runMs(int64_t ms) { run(ms * 1000); }
}
