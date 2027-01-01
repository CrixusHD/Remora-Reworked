#include <cstring>

#include "RemoraComms.h"

#include "fsl_common.h"
#include "extern.h"


RemoraComms::RemoraComms()
{
	printf("Creating an Ethernet communication monitoring module\n");


	this->CommsPin = new Pin(LED, OUTPUT);
	this->CommsPin->set(!this->getStatus());	// LED is active low

	// servo_freq is final here (configThreads() ran before loadModules()), 5 periods at 1 kHz
	this->noDataMax = ((COMMS_TIMEOUT_MS * servo_freq) + 999U) / 1000U;
	if (this->noDataMax < 1U)
	{
		this->noDataMax = 1U;
	}
}


void RemoraComms::update()
{
	this->servoTicks.store(this->servoTicks.load(std::memory_order_relaxed) + 1U, std::memory_order_relaxed);	// single writer

	const uint8_t now = this->state.load(std::memory_order_relaxed);

	if (now == BOARD_INVALID)
	{
		// here and not in start(): without the servo thread there is no timeout, so no release either
		if (this->started.load(std::memory_order_relaxed))
		{
			this->state.store(BOARD_WAITING, std::memory_order_relaxed);
		}
	}
	else if ((now == BOARD_READY) || (now == BOARD_RELEASED))
	{
		if (this->data)
		{
			this->data = false;
			this->noDataCount = 0;
		}
		else if (++this->noDataCount > this->noDataMax)
		{
			this->endRelease();
		}
	}

	this->CommsPin->set(!this->getStatus());
}


// Back to BOARD_WAITING. The number counts on, so every WRITE that is still on its way is rejected. rxData is written only
// while the board is released and cleared here: a new release always starts with all commands 0.
void RemoraComms::endRelease()
{
	const uint32_t primask = DisableGlobalIRQ();
	this->state.store(BOARD_WAITING, std::memory_order_relaxed);
	this->data = false;
	this->releaseId++;
	for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++)
	{
		rxData.rxBuffer[i] = 0;
	}
	EnableGlobalIRQ(primask);
}


// Check, take over and state change are ONE section with respect to ALL interrupts: the timeout runs in the servo ISR and
// must not end the release between the check and the copy, and the base / DMA ISR must see a complete command set.
// 64 bytes take well below 1 us. PRIMASK is saved and restored, so no NVIC enable state is touched.
// The WRITE that starts a connection binds the board to its sender (IP and port) until the board is BOARD_WAITING again
// (B-11). A WRITE of anybody else is rejected before it can change anything, so it does not keep the connection alive either.
bool RemoraComms::writeReceived(const uint8_t* packet, uint32_t len, const commsSender_t& from)
{
	rxData_t write;

	if ((len < WRITE_MIN_LEN) || (len > sizeof(write.rxBuffer)))
	{
		return false;
	}
	memset(write.rxBuffer, 0, sizeof(write.rxBuffer));
	memcpy(write.rxBuffer, packet, len);
	if ((write.protoVersion != PROTO_VERSION) || ((write.flags & ~WRITE_FLAG_ENABLE) != 0U))		// reserved flags: unknown meaning
	{
		return false;
	}

	const bool enable = ((write.flags & WRITE_FLAG_ENABLE) != 0U);
	bool accepted = false;

	const uint32_t primask = DisableGlobalIRQ();
	const uint8_t now = this->state.load(std::memory_order_relaxed);

	if ((write.bootId == this->bootId) && (write.releaseId == this->releaseId))
	{
		if (now == BOARD_WAITING)
		{
			accepted = !enable && this->stepDmaStopped;
		}
		else if ((now == BOARD_READY) || (now == BOARD_RELEASED))
		{
			accepted = (from == this->peer) &&
					   ((int32_t)(write.writeNo - this->lastWriteNo) > 0);		// not a repeated or late one, survives a wrap
		}
	}

	if (accepted)
	{
		this->lastWriteNo = write.writeNo;
		this->data = true;

		if (now == BOARD_WAITING)
		{
			this->peer = from;
			this->state.store(BOARD_READY, std::memory_order_relaxed);
		}
		else if (now == BOARD_READY)
		{
			if (enable)
			{
				this->state.store(BOARD_RELEASED, std::memory_order_relaxed);	// moves nothing, the values count from the next WRITE on
			}
		}
		else if (enable)
		{
			for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++)
			{
				rxData.rxBuffer[i] = write.rxBuffer[i];
			}
		}
		else
		{
			this->endRelease();
		}
	}
	EnableGlobalIRQ(primask);

	return accepted;
}


void RemoraComms::getState(txData_t& reply)
{
	reply.protoVersion = PROTO_VERSION;
	reply.bootId = this->bootId;
	reply.releaseId = this->releaseId;
	reply.boardState = this->state.load(std::memory_order_relaxed);
	reply.lockReason = this->lockReason;
	reply.lockModule = this->lockModule;
	reply.resetCause = this->resetCause;
	reply.lateFills = this->lateFills;
}


bool RemoraComms::getStatus()
{
	return this->state.load(std::memory_order_relaxed) == BOARD_RELEASED;
}


// not when locked: the config upload must stay possible then
bool RemoraComms::inUse()
{
	const uint8_t now = this->state.load(std::memory_order_relaxed);
	return (now == BOARD_READY) || (now == BOARD_RELEASED) || ((now == BOARD_WAITING) && !this->stepDmaStopped);
}


void RemoraComms::setBootId(uint32_t id)
{
	this->bootId = id;
}


void RemoraComms::setResetCause(uint8_t cause)
{
	this->resetCause = cause;
}


void RemoraComms::setLateFills(uint8_t count)
{
	this->lateFills = count;
}


void RemoraComms::setStepDmaStopped(bool stopped)
{
	this->stepDmaStopped = stopped;
}


void RemoraComms::start()
{
	if (this->bootId == 0U)
	{
		this->lock(LOCK_NO_BOOT_ID);
	}
	this->started.store(true, std::memory_order_relaxed);
}


void RemoraComms::lock(lockReason_t reason, uint8_t module)
{
	const uint32_t primask = DisableGlobalIRQ();
	if (this->getStatus() || (this->state.load(std::memory_order_relaxed) == BOARD_READY))
	{
		this->endRelease();
	}
	if (!this->isLocked() || (reason == LOCK_UPLOAD))
	{
		this->lockReason = reason;
		this->lockModule = module;
	}
	this->state.store(BOARD_LOCKED, std::memory_order_relaxed);
	EnableGlobalIRQ(primask);
}


bool RemoraComms::isLocked()
{
	return this->state.load(std::memory_order_relaxed) == BOARD_LOCKED;
}


uint32_t RemoraComms::getServoTicks()
{
	return this->servoTicks.load(std::memory_order_relaxed);
}

