#include "restart.h"

#include <atomic>
#include <cstdio>

#include "MIMXRT1052.h"
#include "fsl_common.h"
#include "fsl_trng.h"

#include "../thread/dma.h"


#define RESTART_MAGIC		0x52535432U				// "RST2", change it together with the layout
#define LATE_FILLS_MAX		255U

typedef struct
{
	uint32_t magic;
	uint32_t bootId;								// 0 = none yet
	uint32_t lateFillsSeen;							// dmaOverrunCount at the last start
	uint32_t uploadCause;							// resetCause_t, 0 = no upload
	uint32_t phyRestarts;							// in a row, because the ethernet PHY did not answer
	uint32_t check;									// over all fields above
} restartData_t;

// Volatile: the last write before the reset must not be optimised away. SRAM_DTC is tightly coupled and not cached
// (and set to non-cacheable in BOARD_ConfigMPU()), so it is in the RAM when the reset comes.
__attribute__((section(".noinit.remora_restart"))) static volatile restartData_t s_data;

static resetCause_t s_cause = RESET_UNKNOWN;


static uint32_t checkSum(void)						// FNV-1a over words
{
	const uint32_t words[] = {s_data.magic, s_data.bootId, s_data.lateFillsSeen, s_data.uploadCause, s_data.phyRestarts};
	uint32_t sum = 0x811C9DC5U;
	for (uint32_t word : words)
	{
		sum = (sum ^ word) * 0x01000193U;
		sum ^= sum >> 15;							// the upper bits count, too
	}
	return sum;
}


static void store(uint32_t bootId, uint32_t lateFillsSeen, uint32_t uploadCause, uint32_t phyRestarts)
{
	s_data.magic = RESTART_MAGIC;
	s_data.bootId = bootId;
	s_data.lateFillsSeen = lateFillsSeen;
	s_data.uploadCause = uploadCause;
	s_data.phyRestarts = phyRestarts;
	s_data.check = checkSum();
}


void restartInit(uint32_t srsr)
{
	// ipp_user_reset_b is "qualified as COLD reset event" (MIMXRT1052.h), too
	const bool coldStart = ((srsr & (SRC_SRSR_IPP_RESET_B_MASK | SRC_SRSR_IPP_USER_RESET_B_MASK)) != 0U);
	const bool software = ((srsr & SRC_SRSR_LOCKUP_SYSRESETREQ_MASK) != 0U);
	const bool watchdog = ((srsr & SRC_SRSR_WDOG3_RST_B_MASK) != 0U);

	// The DMA interrupt counts without the check sum. Every count ends in a reset (HardFault_SafeStop()), so one start
	// can add one at most.
	const uint32_t added = dmaOverrunCount.load(std::memory_order_relaxed) - s_data.lateFillsSeen;

	const bool valid = !coldStart && (s_data.magic == RESTART_MAGIC) && (s_data.check == checkSum()) &&
					   (s_data.lateFillsSeen <= LATE_FILLS_MAX) && (added <= 1U);

	const bool lateFill = valid && (added == 1U);
	const uint32_t uploadCause = valid ? s_data.uploadCause : (uint32_t)RESET_UNKNOWN;
	uint32_t lateFills = valid ? (s_data.lateFillsSeen + added) : 0U;
	if (lateFills > LATE_FILLS_MAX)
	{
		lateFills = LATE_FILLS_MAX;
	}

	if (coldStart)
	{
		s_cause = RESET_POWER_ON;
	}
	else if (lateFill && (software || watchdog))
	{
		s_cause = RESET_DMA;
	}
	else if (software && (uploadCause != RESET_UNKNOWN))
	{
		s_cause = (resetCause_t)uploadCause;
	}
	else if (watchdog)
	{
		s_cause = RESET_WATCHDOG;
	}
	else if (software)
	{
		s_cause = RESET_SOFTWARE;
	}
	else
	{
		s_cause = (srsr != 0U) ? RESET_OTHER : RESET_UNKNOWN;
	}

	dmaOverrunCount.store(lateFills, std::memory_order_relaxed);
	store(valid ? s_data.bootId : 0U, lateFills, RESET_UNKNOWN, valid ? s_data.phyRestarts : 0U);

	printf("Restart: cause %u (resetCause_t in remora.h), %lu DMA late fill shutdowns since the cold start\n",
			s_cause, (unsigned long)lateFills);
}


resetCause_t restartCause(void)
{
	return s_cause;
}


uint8_t restartLateFills(void)
{
	return (uint8_t)s_data.lateFillsSeen;
}


void restartSetUploadCause(resetCause_t cause)
{
	store(s_data.bootId, s_data.lateFillsSeen, cause, s_data.phyRestarts);
}


bool restartPhy(void)
{
	if (s_data.phyRestarts >= PHY_RESTARTS_MAX)
	{
		return false;
	}
	store(s_data.bootId, s_data.lateFillsSeen, s_data.uploadCause, s_data.phyRestarts + 1U);
	return true;
}


void restartPhyOk(void)
{
	if (s_data.phyRestarts != 0U)
	{
		store(s_data.bootId, s_data.lateFillsSeen, s_data.uploadCause, 0U);
	}
}


// One word from the TRNG. The driver waits without a limit for the end of the generation, so it is only called when that
// is over and without an error. For the same reason TRNG_Deinit() is not used: the TRNG stops its oscillator itself.
static bool drawWord(uint32_t* word)
{
	trng_config_t config;

	// every time from the start: also clears an error of the last try
	if ((TRNG_GetDefaultConfig(&config) != kStatus_Success) || (TRNG_Init(TRNG, &config) != kStatus_Success))
	{
		return false;
	}

	const uint32_t limit = (SystemCoreClock / 1000U) * BOOT_ID_TIMEOUT_MS;
	const uint32_t start = DWT->CYCCNT;
	uint32_t status;
	do
	{
		status = TRNG->MCTL;
		if ((uint32_t)(DWT->CYCCNT - start) > limit)
		{
			return false;
		}
	}
	while ((status & (TRNG_MCTL_ENT_VAL_MASK | TRNG_MCTL_ERR_MASK)) == 0U);

	return ((status & TRNG_MCTL_ERR_MASK) == 0U) && (TRNG_GetRandomData(TRNG, word, sizeof(*word)) == kStatus_Success);
}


uint32_t restartDrawBootId(void)
{
	for (uint32_t i = 0; i < BOOT_ID_TRIES; i++)
	{
		uint32_t id = 0U;
		if (drawWord(&id) && (id != 0U) && (id != s_data.bootId))
		{
			store(id, s_data.lateFillsSeen, s_data.uploadCause, s_data.phyRestarts);
			printf("Boot ID 0x%08lx\n", (unsigned long)id);
			return id;
		}
	}

	printf("Error - the random number generator (TRNG) delivers no boot ID\n");
	return 0U;
}
