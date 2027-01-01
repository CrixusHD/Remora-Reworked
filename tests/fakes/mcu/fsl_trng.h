// Attrappe für den Zufallsgenerator und die drei Funktionen aus drivers/fsl_trng.c, die restart.cpp benutzt. Der echte
// Treiber zieht über "fsl_common.h" die SDK-Header nach und lässt sich hier nicht einbinden. Wie er wartet
// TRNG_GetRandomData() ohne Grenze: ein Aufruf ohne fertigen Wert zählt in fakeTrng.hangs.
#pragma once
#include "fake_mcu.h"
#include <vector>

struct FakeTrng
{
	enum Kind { VALUE, ERROR, NOTHING, NOTHING_THEN_VALUE };
	struct Try { Kind kind; uint32_t value; };

	std::vector<Try> tries;					// je TRNG_Init() eines, das letzte gilt weiter
	int		 inits = 0;
	int		 hangs = 0;
	uint64_t startedAt = 0;
	bool	 initFails = false;

	const Try& now() const { return tries[(size_t)inits <= tries.size() ? (size_t)inits - 1 : tries.size() - 1]; }
	bool ready() const
	{
		const uint32_t ms = (uint32_t)((fakeCycles - startedAt) / (FAKE_CPU_HZ / 1000U));
		return (inits > 0) && (now().kind != NOTHING) && (ms >= (now().kind == NOTHING_THEN_VALUE ? 150U : 11U));	// 512 x 3200 Takte
	}
	uint32_t mctl() const { return !ready() ? 0U : (now().kind == ERROR) ? TRNG_MCTL_ERR_MASK : TRNG_MCTL_ENT_VAL_MASK; }
};
inline FakeTrng fakeTrng;

struct FakeTrngRegs { HookedReg MCTL; };
inline FakeTrngRegs fakeTrngRegs = {{[] { return fakeTrng.mctl(); }, [](uint32_t) {}}};
#undef TRNG
#define TRNG (&fakeTrngRegs)

struct trng_config_t {};
inline status_t TRNG_GetDefaultConfig(trng_config_t*) { return kStatus_Success; }
inline status_t TRNG_Init(FakeTrngRegs*, const trng_config_t*)
{
	fakeTrng.inits++;
	fakeTrng.startedAt = fakeCycles;
	return fakeTrng.initFails ? kStatus_Fail : kStatus_Success;
}
inline status_t TRNG_GetRandomData(FakeTrngRegs*, void* data, size_t size)
{
	if ((fakeTrng.mctl() & TRNG_MCTL_ENT_VAL_MASK) == 0U) { fakeTrng.hangs++; return kStatus_Fail; }
	if (size != 4U) return kStatus_Fail;
	*(uint32_t*)data = fakeTrng.now().value;
	return kStatus_Success;
}
