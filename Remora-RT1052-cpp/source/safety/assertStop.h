#ifndef ASSERTSTOP_H
#define ASSERTSTOP_H

/*
 * assert(), the asserts of lwIP and abort() end in HardFault_SafeStop() (semihost_hardfault.c) like every other fault, also
 * before the watchdog runs. The place is kept in .noinit RAM and reported by the next start: at the assert itself nothing
 * goes to the UART, it blocks while the step DMA keeps playing (D-10).
 *
 * assertStop.cpp replaces abort() of the C library and sys_assert() of the lwIP port. The latter is weak in
 * lwip/port/sys_arch.c for this. If that gets lost with a new SDK, the linker reports a double definition.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// From __assert_func() (utilities/fsl_assert.c), not in the Debug build: there the assert halts the core.
void assertStop(const char* file, int line) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

// Once in main() with the value of SRC_SRSR (printResetCause()): prints the place of an assert or abort() that ended the
// previous run and clears it.
void assertReport(uint32_t srsr);

#endif
