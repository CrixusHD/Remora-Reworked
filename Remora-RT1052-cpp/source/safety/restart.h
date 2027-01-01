#ifndef RESTART_H
#define RESTART_H

#include <cstdint>

#include "remora.h"

/*
 * What this start knows about the previous one (D-11): the reset cause, the number of DMA late fill shutdowns since the
 * cold start and the previous boot ID. The data is in .noinit RAM, protected by a magic number and a check sum. After a
 * cold start (power-on or reset pin) or if anything does not match, all of it is 0.
 * The boot guard counters are separate (semihost_hardfault.c).
 */

// Once in main(), before the DMA stepgen can run: evaluates the data of the previous start with the value of SRC_SRSR
// (printResetCause()). Before this dmaOverrunCount (dma.cpp) is not valid.
void restartInit(uint32_t srsr);

resetCause_t restartCause(void);
uint8_t restartLateFills(void);						// since the cold start, stops at 255

// before the reset at the end of a config upload: RESET_UPLOAD_STORED, _ABORTED or _TIMEOUT, seen by the next start only
void restartSetUploadCause(resetCause_t cause);

// The ethernet PHY does not answer (B-9): true = restart now, it is counted. At most PHY_RESTARTS_MAX in a row, then the
// board keeps running without a network. A cold start and restartPhyOk() start from 0 again.
#define PHY_RESTARTS_MAX		3U
bool restartPhy(void);
void restartPhyOk(void);

// Random number of this start from the TRNG: never 0, never the one of the previous start. 0 = the TRNG delivered nothing,
// there is no weak substitute (the board locks with LOCK_NO_BOOT_ID). After restartInit(), before the threads and the
// watchdog start: takes about 11 ms, at most BOOT_ID_TRIES * BOOT_ID_TIMEOUT_MS. Needs the DWT cycle counter.
#define BOOT_ID_TRIES			5U
#define BOOT_ID_TIMEOUT_MS		100U
uint32_t restartDrawBootId(void);

#endif
