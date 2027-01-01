#ifndef MESSAGELOG_H
#define MESSAGELOG_H

#include <cstdint>

/*
 * Keeps the text of printf() for reading it over the network (messageServer.cpp), long after it was sent to the UART. The
 * text on the UART stays the same. messageLog.cpp replaces _write() of utilities/fsl_debug_console.c, which is weak.
 *
 * start:    everything from the first message to the end of ST_START, never overwritten
 * later:    a ring with everything after that and with what did not fit into the start part
 * previous: the ring of the previous run, .noinit RAM like in safety/restart.cpp. Empty after a cold start
 *
 * Only the main loop prints and reads, there is no lock. Nothing is stored in an interrupt.
 */

#define MESSAGE_START_SIZE		16384U
#define MESSAGE_RING_SIZE		2048U				// also the size of the previous run

typedef enum
{
	MESSAGE_PART_START		= 1,
	MESSAGE_PART_LATER		= 2,
	MESSAGE_PART_PREVIOUS	= 3
} messagePart_t;

// Offsets count bytes since the first one of the part.
typedef struct
{
	uint32_t oldest;								// first byte that is still there
	uint32_t end;									// behind the last byte
	bool	 truncated;								// start: the rest is in the later part, previous: its beginning is lost
} messageRange_t;

// Once in main() with the value of SRC_SRSR (printResetCause()): saves the ring of the previous run and starts a new one.
void messageLogBegin(uint32_t srsr);

// At the end of ST_START: everything from now on goes to the later part.
void messageLogStartDone(void);

bool messageLogRange(uint32_t part, messageRange_t& range);		// false = there is no such part

// Copies at most size bytes from this offset, returns their number. 0 also for an offset outside of the range.
uint32_t messageLogCopy(uint32_t part, uint32_t offset, uint8_t* to, uint32_t size);

#endif
