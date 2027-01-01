#include "messageLog.h"

#include <cstddef>

#include "MIMXRT1052.h"
#include "fsl_common.h"


#define RING_MAGIC		0x4D534731U					// "MSG1", change it together with the layout

typedef struct
{
	uint32_t magic;
	uint32_t total;									// bytes written since the start, the next one goes to total % MESSAGE_RING_SIZE
	uint32_t check;									// over both fields above
	uint8_t	 text[MESSAGE_RING_SIZE];
} ring_t;

static_assert((MESSAGE_RING_SIZE & (MESSAGE_RING_SIZE - 1U)) == 0U, "the ring must survive the overflow of total");

// Volatile and in SRAM_DTC (not cached): the last write before the reset is in the RAM, see safety/restart.cpp
__attribute__((section(".noinit.remora_messages"))) static volatile ring_t s_ring;

// Zero from the startup code on, before the first constructor may print. SRAM_OC, they need not survive a reset.
static uint8_t	s_start[MESSAGE_START_SIZE];
static uint32_t	s_startLength;
static bool		s_startDone;
static bool		s_startTruncated;
static uint8_t	s_previous[MESSAGE_RING_SIZE];
static uint32_t	s_previousLength;
static bool		s_previousTruncated;
static bool		s_ringOpen;							// false: the ring still belongs to the previous run

extern "C" int DbgConsole_SendDataReliable(uint8_t* data, size_t size);		// fsl_debug_console.c, blocks


static uint32_t ringCheck(uint32_t magic, uint32_t total)
{
	return ((magic ^ total) * 0x01000193U) ^ 0x811C9DC5U;
}


static bool ringValid(void)
{
	const uint32_t magic = s_ring.magic;
	const uint32_t total = s_ring.total;
	return (magic == RING_MAGIC) && (s_ring.check == ringCheck(magic, total));
}


static void ringAppend(const char* text, uint32_t size)
{
	if (!s_ringOpen || !ringValid())
	{
		return;
	}

	const uint32_t total = s_ring.total;
	// Invalid until everything is written: after a reset in between the next start shows no previous run, not a mixed one.
	s_ring.check = ~ringCheck(RING_MAGIC, total);
	for (uint32_t i = 0U; i < size; i++)
	{
		s_ring.text[(total + i) % MESSAGE_RING_SIZE] = (uint8_t)text[i];		// never outside, whatever total is
	}
	s_ring.total = total + size;
	s_ring.check = ringCheck(RING_MAGIC, total + size);
}


static void store(const char* text, uint32_t size)
{
	uint32_t used = 0U;
	if (!s_startDone)
	{
		while ((used < size) && (s_startLength < MESSAGE_START_SIZE))
		{
			s_start[s_startLength] = (uint8_t)text[used];
			s_startLength = s_startLength + 1U;
			used++;
		}
		if (used == size)
		{
			return;
		}
		s_startDone = true;
		s_startTruncated = true;
	}
	ringAppend(&text[used], size - used);
}


// Called by printf(). Like the original in fsl_debug_console.c, but the text is stored before it goes to the UART.
extern "C" int _write(int handle, char* buffer, int size)
{
	if (buffer == nullptr)
	{
		return -1;
	}
	if ((handle != 1) && (handle != 2))				// stdout and stderr only
	{
		return -1;
	}

	if ((size > 0) && (__get_IPSR() == 0U))			// not in an interrupt, it could interrupt the main loop right here
	{
		store(buffer, (uint32_t)size);
	}
	(void)DbgConsole_SendDataReliable((uint8_t*)buffer, (size_t)size);

	return size;
}


void messageLogBegin(uint32_t srsr)
{
	// as in restartInit(): the RAM is only trusted after a software or watchdog reset
	const bool coldStart = ((srsr & (SRC_SRSR_IPP_RESET_B_MASK | SRC_SRSR_IPP_USER_RESET_B_MASK)) != 0U);
	const bool restarted = ((srsr & (SRC_SRSR_LOCKUP_SYSRESETREQ_MASK | SRC_SRSR_WDOG3_RST_B_MASK)) != 0U);

	s_previousLength = 0U;
	s_previousTruncated = false;
	if (!coldStart && restarted && ringValid())
	{
		const uint32_t total = s_ring.total;
		const uint32_t length = (total < MESSAGE_RING_SIZE) ? total : MESSAGE_RING_SIZE;
		for (uint32_t i = 0U; i < length; i++)
		{
			// the fault may have hit the ring itself: only text goes out
			const uint8_t c = s_ring.text[(total - length + i) % MESSAGE_RING_SIZE];
			const bool readable = ((c >= ' ') && (c <= '~')) || (c == '\n') || (c == '\r') || (c == '\t');
			s_previous[i] = readable ? c : (uint8_t)'?';
		}
		s_previousLength = length;
		s_previousTruncated = (total > MESSAGE_RING_SIZE);
	}

	s_ring.magic = RING_MAGIC;
	s_ring.total = 0U;
	s_ring.check = ringCheck(RING_MAGIC, 0U);
	s_ringOpen = true;
}


void messageLogStartDone(void)
{
	s_startDone = true;
}


bool messageLogRange(uint32_t part, messageRange_t& range)
{
	range.oldest = 0U;
	range.end = 0U;
	range.truncated = false;

	if (part == MESSAGE_PART_START)
	{
		range.end = (s_startLength < MESSAGE_START_SIZE) ? s_startLength : MESSAGE_START_SIZE;	// never read outside
		range.truncated = s_startTruncated;
	}
	else if (part == MESSAGE_PART_LATER)
	{
		if (s_ringOpen && ringValid())
		{
			range.end = s_ring.total;
			range.oldest = (range.end > MESSAGE_RING_SIZE) ? (range.end - MESSAGE_RING_SIZE) : 0U;
		}
	}
	else if (part == MESSAGE_PART_PREVIOUS)
	{
		range.end = (s_previousLength < MESSAGE_RING_SIZE) ? s_previousLength : MESSAGE_RING_SIZE;	// never read outside
		range.truncated = s_previousTruncated;
	}
	else
	{
		return false;
	}
	return true;
}


uint32_t messageLogCopy(uint32_t part, uint32_t offset, uint8_t* to, uint32_t size)
{
	messageRange_t range;
	if (!messageLogRange(part, range) || (offset < range.oldest) || (offset > range.end))
	{
		return 0U;
	}

	const uint32_t left = range.end - offset;
	const uint32_t count = (left < size) ? left : size;
	for (uint32_t i = 0U; i < count; i++)
	{
		if (part == MESSAGE_PART_START)
		{
			to[i] = s_start[offset + i];
		}
		else if (part == MESSAGE_PART_LATER)
		{
			to[i] = s_ring.text[(offset + i) % MESSAGE_RING_SIZE];
		}
		else
		{
			to[i] = s_previous[offset + i];
		}
	}
	return count;
}
