#ifndef SHAREDBITS_H
#define SHAREDBITS_H

#include <cstdint>

#include "fsl_common.h"

// Bit update of a data word that is written from more than one interrupt (review A1).
// txData.inputs is written bit by bit by the base thread (encoder / QDC index bit, GPT1 priority 0) and by the servo
// thread (digital inputs, GPT2 priority 3). A plain |= / &= is read-modify-write: a base thread tick between the read
// and the write of the servo thread was overwritten with the old value (lost index pulse). The IRQ lock covers a few
// cycles only. PRIMASK is saved / restored, so it can be used from any context.
static inline void sharedBitsWrite(volatile uint32_t* word, uint32_t mask, bool set)
{
	const uint32_t primask = DisableGlobalIRQ();
	if (set)
	{
		*word |= mask;
	}
	else
	{
		*word &= ~mask;
	}
	EnableGlobalIRQ(primask);
}

#endif
