#ifndef REMORACOMMS_H
#define REMORACOMMS_H

#include <cstdio>
#include <atomic>

#include "configuration.h"
#include "remora.h"

#include "../module.h"
#include "../../drivers/pin/pin.h"

// Sender of a WRITE (B-11). Both values are only compared, the byte order does not matter.
struct commsSender_t
{
	uint32_t	ip;
	uint16_t	port;

	bool operator==(const commsSender_t& other) const { return (this->ip == other.ip) && (this->port == other.port); }
};

class RemoraComms : public Module
{
  private:

	// Release state machine (D-11). Changed by the UDP receive callback (main loop) and update() (servo ISR), always
	// with all interrupts disabled or in the servo ISR. The base and the DMA ISR only read it (getStatus()).
	// There is deliberately no way out of BOARD_LOCKED (D-7).
	std::atomic<uint8_t>	state{BOARD_INVALID};
	std::atomic<uint32_t>	servoTicks{0};			// completed or running update() calls, 0 = servo thread never ran

	// main loop and servo ISR, the main loop disables the interrupts for the access
	bool		data = false;				// an accepted WRITE waits for the next servo tick
	uint32_t	noDataCount = 0;
	uint8_t		releaseId = 0;

	uint32_t	noDataMax;					// COMMS_TIMEOUT_MS in servo periods, rounded up, never 0

	// main loop only (started: read by the servo ISR)
	std::atomic<bool>	started{false};
	bool		stepDmaStopped = true;		// the DMA thread is not started during the boot
	uint32_t	bootId = 0;					// 0 = none, no release
	uint32_t	lastWriteNo = 0;
	commsSender_t	peer = {};				// BOARD_READY / BOARD_RELEASED: only this sender counts (B-11)
	uint8_t		lockReason = LOCK_NONE;
	uint8_t		lockModule = 0;
	uint8_t		resetCause = RESET_UNKNOWN;
	uint8_t		lateFills = 0;

	void		endRelease();

	Pin*		CommsPin = nullptr;

  public:

	RemoraComms(void);

	virtual void update(void);
	bool getStatus();			// true only while the board is released

	// main loop only
	void setBootId(uint32_t id);			// before start(), 0 = none
	void setResetCause(uint8_t cause);		// resetCause_t
	void setLateFills(uint8_t count);
	void start();							// setup done and watchdog running: the next servo tick starts BOARD_WAITING
	void setStepDmaStopped(bool stopped);	// false before the DMA stepgen starts, true when its channel stands still
	bool writeReceived(const uint8_t* packet, uint32_t len, const commsSender_t& from);	// the complete WRITE, false = rejected, no effect
	void getState(txData_t& reply);			// fields protoVersion ... lateFills, call with all interrupts disabled
	bool inUse();							// ready, released, or the DMA stepgen still plays the last steps

	// status false from now on, LinuxCNC gets PRU_ESTOP, ends with the reset only. The first reason is kept.
	void lock(lockReason_t reason, uint8_t module = 0);
	bool isLocked();
	uint32_t getServoTicks();
};




#endif
