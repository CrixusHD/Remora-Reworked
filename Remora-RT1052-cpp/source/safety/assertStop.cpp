#include "assertStop.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "MIMXRT1052.h"
#include "fsl_common.h"


#define ASSERT_MAGIC		0x41535431U				// "AST1", change it together with the layout
#define ASSERT_TEXT_LEN		96U						// with the 0 at the end
#define ASSERT_PATH_MAX		1024U					// longer: something else than a file name, do not search its end

typedef enum
{
	STOP_ASSERT	= 1,								// text = file
	STOP_LWIP	= 2,								// text = message
	STOP_ABORT	= 3
} stopKind_t;

typedef struct
{
	uint32_t magic;
	uint32_t kind;									// stopKind_t
	uint32_t line;
	uint32_t caller;								// address inside of the call, for addr2line
	char	 text[ASSERT_TEXT_LEN];
	uint32_t check;									// over all fields above
} stopData_t;

// Volatile and in SRAM_DTC (not cached): the last write before the reset is in the RAM, see restart.cpp
__attribute__((section(".noinit.remora_assert"))) static volatile stopData_t s_stop;

extern "C" void HardFault_SafeStop(void) __attribute__((noreturn));


static uint32_t stopCheckSum(void)					// FNV-1a over bytes: every single changed byte is found
{
	const volatile uint8_t* data = (const volatile uint8_t*)&s_stop;
	uint32_t sum = 0x811C9DC5U;
	for (size_t i = 0; i < offsetof(stopData_t, check); i++)
	{
		sum = (sum ^ data[i]) * 0x01000193U;
	}
	return sum;
}


// Only a few us until the step DMA stops. If text points nowhere, the read ends in HardFault_SafeStop(), too: only the
// report is missing then.
__attribute__((noreturn)) static void storeAndStop(stopKind_t kind, const char* text, uint32_t line, const void* returnAddress)
{
	(void)DisableGlobalIRQ();						// no interrupt between here and the stop

	if (text == nullptr)
	{
		text = "";
	}
	if (kind == STOP_ASSERT)						// the end of a long path says more than its start
	{
		size_t length = 0U;
		while ((length < ASSERT_PATH_MAX) && (text[length] != '\0'))
		{
			length++;
		}
		if ((length < ASSERT_PATH_MAX) && (length >= ASSERT_TEXT_LEN))
		{
			text += length - (ASSERT_TEXT_LEN - 1U);
		}
	}

	s_stop.magic = ASSERT_MAGIC;
	s_stop.kind = kind;
	s_stop.line = line;
	// the return address has bit 0 set (Thumb) and is behind the call
	s_stop.caller = (returnAddress != nullptr) ? (((uint32_t)(uintptr_t)returnAddress & ~1U) - 2U) : 0U;

	size_t used = 0U;
	while ((used < (ASSERT_TEXT_LEN - 1U)) && (text[used] != '\0'))
	{
		const char c = text[used];
		s_stop.text[used] = ((c >= ' ') && (c <= '~')) ? c : ' ';		// messages of the lwIP port contain line breaks
		used++;
	}
	while (used < ASSERT_TEXT_LEN)
	{
		s_stop.text[used] = '\0';
		used++;
	}
	s_stop.check = stopCheckSum();

	HardFault_SafeStop();
}


extern "C" void assertStop(const char* file, int line)
{
	storeAndStop(STOP_ASSERT, file, (uint32_t)line, nullptr);
}


// LWIP_ASSERT. The original in the lwIP port prints on the UART and stays in an endless loop: the step DMA keeps playing
// until the watchdog resets, without the watchdog for ever.
extern "C" void sys_assert(const char* message)
{
	storeAndStop(STOP_LWIP, message, 0U, __builtin_return_address(0));
}


// Instead of the endless loop in the C library. Called by the C++ library (std::__throw_...()).
extern "C" void abort(void)
{
	storeAndStop(STOP_ABORT, nullptr, 0U, __builtin_return_address(0));
}


void assertReport(uint32_t srsr)
{
	// Every stop ends in a software reset, at worst in one by the watchdog. Without either the RAM is random (power-on) or
	// not trusted (reset pin). The power-on bit may be set as well: an assert before printResetCause() has cleared it.
	const bool restarted = ((srsr & (SRC_SRSR_LOCKUP_SYSRESETREQ_MASK | SRC_SRSR_WDOG3_RST_B_MASK)) != 0U);
	const bool valid = restarted && (s_stop.magic == ASSERT_MAGIC) && (s_stop.check == stopCheckSum());

	const uint32_t kind = s_stop.kind;
	const unsigned long line = s_stop.line;
	const unsigned long caller = s_stop.caller;
	char text[ASSERT_TEXT_LEN];
	for (size_t i = 0; i < ASSERT_TEXT_LEN; i++)
	{
		text[i] = s_stop.text[i];
	}
	text[ASSERT_TEXT_LEN - 1U] = '\0';

	s_stop.magic = 0U;								// first, so that every stop is reported once only
	s_stop.check = 0U;

	if (!valid)
	{
		return;
	}
	if (kind == STOP_ASSERT)
	{
		printf("!! The previous run was stopped by an assert: %s, line %lu\n", text, line);
	}
	else if (kind == STOP_LWIP)
	{
		printf("!! The previous run was stopped by an lwIP assert: \"%s\", called at 0x%08lx\n", text, caller);
	}
	else
	{
		printf("!! The previous run was stopped by abort(), called at 0x%08lx\n", caller);
	}
}
