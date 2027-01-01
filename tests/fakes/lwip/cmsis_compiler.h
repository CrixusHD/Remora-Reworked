// Attrappe für den lwIP-Port (sys_arch.c): SysTick, wie SysTick_Config() in core_cm7.h ihn einrichtet.
#pragma once
#include "fake_mcu.h"

struct FakeSysTick { uint32_t ticks; int configs; };
extern FakeSysTick fakeSysTick;					// legt der Test an

// aus drivers/fsl_common_arm.h
#define USEC_TO_COUNT(us, clockFreqInHz) (uint64_t)(((uint64_t)(us) * (clockFreqInHz)) / 1000000U)

inline uint32_t SysTick_Config(uint32_t ticks)
{
	if ((ticks - 1U) > 0xFFFFFFU) return 1U;	// Zähler hat 24 Bit
	fakeSysTick.ticks = ticks;
	fakeSysTick.configs++;
	return 0U;
}
inline uint32_t __get_IPSR(void) { return 0U; }
