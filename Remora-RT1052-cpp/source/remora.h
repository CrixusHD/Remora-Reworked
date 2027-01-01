#ifndef REMORA_H
#define REMORA_H

#include "configuration.h"
#include <cstddef>
#include <cstdint>

#pragma pack(push, 1)

typedef union
{
  // this allow structured access to the incoming ethernet packet without having to move it
  struct
  {
    uint8_t rxBuffer[BUFFER_SIZE];
  };
  struct
  {
    int32_t header;
    volatile int32_t jointFreqCmd[JOINTS]; 	// step frequency command in Hz, sign = direction
    float setPoint[VARIABLES];		  // remora.SP.n, e.g. spindle PWM in percent
    uint8_t jointEnable;
    uint32_t outputs;
    uint8_t seq;					// sequence number of this write, echoed in the acknowledge (was spare0)
    uint8_t protoVersion;			// PROTO_VERSION
    uint8_t flags;					// WRITE_FLAG_ENABLE, the other bits are 0
    uint32_t bootId;				// returned from the DATA reply
    uint8_t releaseId;				// returned from the DATA reply
    uint32_t writeNo;				// consecutive number of the writes of this HAL component
  };
} rxData_t;

extern volatile rxData_t rxData;


typedef union
{
  // this allow structured access to the outgoing ethernet packet without having to move it
  struct
  {
    uint8_t txBuffer[BUFFER_SIZE];
  };
  struct
  {
    int32_t header;
    int32_t jointFeedback[JOINTS];	  			// step count of the joint
    float processVariable[VARIABLES];		    // remora.PV.n: encoder count or diagnostics
	uint32_t inputs;
	uint16_t NVMPGinputs;
	uint8_t  seq;								// echo of the sequence number of the request (read: data, write: ackn)
	uint8_t  protoVersion;						// PROTO_VERSION
	uint32_t bootId;							// random number of this start, never 0 once the board can be released
	uint8_t  releaseId;							// number of the current release, counts on (wraps) with every end of a release
	uint8_t  boardState;						// boardState_t
	uint8_t  lockReason;						// lockReason_t
	uint8_t  lockModule;						// position in the JSON list "Modules", from 1, 0 = no module
	uint8_t  resetCause;						// resetCause_t
	uint8_t  lateFills;							// DMA late fill shutdowns since the cold start, stops at 255
  };
} txData_t;

// Request / reply pairing (review M6): a write request carries rxData.seq, a read request carries the sequence
// number in the byte after the header. Every reply echoes it, the acknowledge as byte 4 (5 byte reply), the data
// reply in txData.seq. LinuxCNC only accepts the reply with the matching number.
#define SEQ_OFFSET_READ		4			// byte position of the sequence number in a read request
#define ACK_LEN				5			// header + sequence number
#define VERSION_OFFSET_READ	5			// byte position of the protocol version in a read request

// Release protocol (D-11). The board moves only in BOARD_RELEASED. A WRITE counts only with the current protoVersion,
// bootId and releaseId: old packets from a buffer and a component that does not know the protocol have no effect.
// The acknowledge is PRU_ACKNOWLEDGE (accepted) or PRU_ESTOP (rejected).
#define WRITE_FLAG_ENABLE	0x01U		// rxData.flags: release. Without it no value of the WRITE is taken over
#define WRITE_MIN_LEN		61U			// header ... writeNo

enum boardState_t : uint8_t
{
	BOARD_INVALID	= 0,				// starting
	BOARD_WAITING	= 1,				// waits for a WRITE without WRITE_FLAG_ENABLE
	BOARD_READY		= 2,				// waits for a WRITE with WRITE_FLAG_ENABLE
	BOARD_RELEASED	= 3,
	BOARD_LOCKED	= 4					// ends with the reset only, see lockReason
};

enum lockReason_t : uint8_t
{
	LOCK_NONE			= 0,
	LOCK_JSON_INVALID	= 1,			// JSON not readable
	LOCK_JSON_TOO_LARGE	= 2,
	LOCK_NO_CONFIG		= 3,			// no valid configuration, default loaded, or no modules
	LOCK_SAFE_MODE		= 4,
	LOCK_THREAD			= 5,			// invalid entry in "Threads"
	LOCK_MODULE_TYPE	= 6,			// module without "Thread" / "Type", or unknown type
	LOCK_MODULE_VALUE	= 7,			// invalid value of a module (pin, bit, joint, type)
	LOCK_PIN_ROUTING	= 8,			// pin cannot be connected (QDC)
	LOCK_DUPLICATE		= 9,			// used twice (A-7)
	LOCK_NO_WATCHDOG	= 16,
	LOCK_UPLOAD			= 17,			// config upload, replaces any other reason
	LOCK_NO_BOOT_ID		= 18,
	LOCK_DMA_RUNNING	= 19			// the DMA stepgen cannot be stopped
};

enum resetCause_t : uint8_t
{
	RESET_UNKNOWN			= 0,
	RESET_POWER_ON			= 1,		// or reset pin
	RESET_WATCHDOG			= 2,
	RESET_DMA				= 3,		// DMA late fill shutdown (lateFills)
	RESET_SOFTWARE			= 4,		// SafeStop / hard fault or another software reset (debug probe, too)
	RESET_UPLOAD_STORED		= 5,
	RESET_UPLOAD_ABORTED	= 6,
	RESET_UPLOAD_TIMEOUT	= 7,
	RESET_OTHER				= 8			// temperature, JTAG, WDOG1/2
};

extern volatile txData_t txData;


typedef union
{
	struct
	{
		uint8_t payload[57];
	};
	struct
	{
		int32_t	header;
		int8_t	byte0;
		int8_t	byte1;
		int32_t xPos;
		int32_t yPos;
		int32_t zPos;
		int32_t aPos;
		int32_t bPos;
		int32_t cPos;
		int8_t	byte24;
		int8_t	reset;
		int8_t	byte26;
		int32_t spindle_rpm;
		int8_t	spindle_on;
		int8_t	feed_rate_override;
		int8_t	slow_jog_rate;
		int8_t	spindle_rate_override;
		int8_t	spare35;
		int8_t	parameter_select;
		int8_t	axis_select;
		int8_t	mpg_multiplier;
		int8_t	spare39;
		int8_t	spare40;
		int8_t	spare41;
		int8_t	spare42;
		int8_t	spare43;
		int8_t	spare44;
		int8_t	spare45;
		int8_t	spare46;
		int8_t	spare47;
		int8_t	spare48;
		int8_t	spare49;
		int8_t	spare50;
	};
} mpgData_t;

extern mpgData_t mpgData;

#pragma pack(pop)

// Wire format of the UDP packets. The numbers are fixed on purpose (not derived from JOINTS, VARIABLES, BUFFER_SIZE):
// if one of these fails, the packet layout has changed: change remora-eth-3.0.c (rx/tx) or nvmpg.c (mpg) together with it.
static_assert(sizeof(rxData_t) == 64, "rxData_t: size changed");
static_assert(sizeof(rxData_t::rxBuffer) == 64, "rxData_t: rxBuffer size changed");
static_assert(offsetof(rxData_t, header) == 0, "rxData_t: header moved");
static_assert(offsetof(rxData_t, jointFreqCmd) == 4, "rxData_t: jointFreqCmd moved");
static_assert(offsetof(rxData_t, setPoint) == 28, "rxData_t: setPoint moved");
static_assert(offsetof(rxData_t, jointEnable) == 44, "rxData_t: jointEnable moved");
static_assert(offsetof(rxData_t, outputs) == 45, "rxData_t: outputs moved");
static_assert(offsetof(rxData_t, seq) == 49, "rxData_t: seq moved");
static_assert(offsetof(rxData_t, protoVersion) == 50, "rxData_t: protoVersion moved");
static_assert(offsetof(rxData_t, flags) == 51, "rxData_t: flags moved");
static_assert(offsetof(rxData_t, bootId) == 52, "rxData_t: bootId moved");
static_assert(offsetof(rxData_t, releaseId) == 56, "rxData_t: releaseId moved");
static_assert(offsetof(rxData_t, writeNo) == 57, "rxData_t: writeNo moved");
static_assert(offsetof(rxData_t, writeNo) + sizeof(rxData_t::writeNo) == WRITE_MIN_LEN, "WRITE_MIN_LEN does not cover all fields");

static_assert(sizeof(txData_t) == 64, "txData_t: size changed");
static_assert(sizeof(txData_t::txBuffer) == 64, "txData_t: txBuffer size changed");
static_assert(offsetof(txData_t, header) == 0, "txData_t: header moved");
static_assert(offsetof(txData_t, jointFeedback) == 4, "txData_t: jointFeedback moved");
static_assert(offsetof(txData_t, processVariable) == 28, "txData_t: processVariable moved");
static_assert(offsetof(txData_t, inputs) == 44, "txData_t: inputs moved");
static_assert(offsetof(txData_t, NVMPGinputs) == 48, "txData_t: NVMPGinputs moved");
static_assert(offsetof(txData_t, seq) == 50, "txData_t: seq moved");
static_assert(offsetof(txData_t, protoVersion) == 51, "txData_t: protoVersion moved");
static_assert(offsetof(txData_t, bootId) == 52, "txData_t: bootId moved");
static_assert(offsetof(txData_t, releaseId) == 56, "txData_t: releaseId moved");
static_assert(offsetof(txData_t, boardState) == 57, "txData_t: boardState moved");
static_assert(offsetof(txData_t, lockReason) == 58, "txData_t: lockReason moved");
static_assert(offsetof(txData_t, lockModule) == 59, "txData_t: lockModule moved");
static_assert(offsetof(txData_t, resetCause) == 60, "txData_t: resetCause moved");
static_assert(offsetof(txData_t, lateFills) == 61, "txData_t: lateFills moved");

static_assert(sizeof(mpgData_t) == 57, "mpgData_t: size changed");
static_assert(sizeof(mpgData_t::payload) == 57, "mpgData_t: payload size changed");
static_assert(offsetof(mpgData_t, header) == 0, "mpgData_t: header moved");
static_assert(offsetof(mpgData_t, byte0) == 4, "mpgData_t: byte0 moved");
static_assert(offsetof(mpgData_t, byte1) == 5, "mpgData_t: byte1 moved");
static_assert(offsetof(mpgData_t, xPos) == 6, "mpgData_t: xPos moved");
static_assert(offsetof(mpgData_t, yPos) == 10, "mpgData_t: yPos moved");
static_assert(offsetof(mpgData_t, zPos) == 14, "mpgData_t: zPos moved");
static_assert(offsetof(mpgData_t, aPos) == 18, "mpgData_t: aPos moved");
static_assert(offsetof(mpgData_t, bPos) == 22, "mpgData_t: bPos moved");
static_assert(offsetof(mpgData_t, cPos) == 26, "mpgData_t: cPos moved");
static_assert(offsetof(mpgData_t, byte24) == 30, "mpgData_t: byte24 moved");
static_assert(offsetof(mpgData_t, reset) == 31, "mpgData_t: reset moved");
static_assert(offsetof(mpgData_t, byte26) == 32, "mpgData_t: byte26 moved");
static_assert(offsetof(mpgData_t, spindle_rpm) == 33, "mpgData_t: spindle_rpm moved");
static_assert(offsetof(mpgData_t, spindle_on) == 37, "mpgData_t: spindle_on moved");
static_assert(offsetof(mpgData_t, feed_rate_override) == 38, "mpgData_t: feed_rate_override moved");
static_assert(offsetof(mpgData_t, slow_jog_rate) == 39, "mpgData_t: slow_jog_rate moved");
static_assert(offsetof(mpgData_t, spindle_rate_override) == 40, "mpgData_t: spindle_rate_override moved");
static_assert(offsetof(mpgData_t, spare35) == 41, "mpgData_t: spare35 moved");
static_assert(offsetof(mpgData_t, parameter_select) == 42, "mpgData_t: parameter_select moved");
static_assert(offsetof(mpgData_t, axis_select) == 43, "mpgData_t: axis_select moved");
static_assert(offsetof(mpgData_t, mpg_multiplier) == 44, "mpgData_t: mpg_multiplier moved");
static_assert(offsetof(mpgData_t, spare39) == 45, "mpgData_t: spare39 moved");
static_assert(offsetof(mpgData_t, spare40) == 46, "mpgData_t: spare40 moved");
static_assert(offsetof(mpgData_t, spare41) == 47, "mpgData_t: spare41 moved");
static_assert(offsetof(mpgData_t, spare42) == 48, "mpgData_t: spare42 moved");
static_assert(offsetof(mpgData_t, spare43) == 49, "mpgData_t: spare43 moved");
static_assert(offsetof(mpgData_t, spare44) == 50, "mpgData_t: spare44 moved");
static_assert(offsetof(mpgData_t, spare45) == 51, "mpgData_t: spare45 moved");
static_assert(offsetof(mpgData_t, spare46) == 52, "mpgData_t: spare46 moved");
static_assert(offsetof(mpgData_t, spare47) == 53, "mpgData_t: spare47 moved");
static_assert(offsetof(mpgData_t, spare48) == 54, "mpgData_t: spare48 moved");
static_assert(offsetof(mpgData_t, spare49) == 55, "mpgData_t: spare49 moved");
static_assert(offsetof(mpgData_t, spare50) == 56, "mpgData_t: spare50 moved");

#endif
