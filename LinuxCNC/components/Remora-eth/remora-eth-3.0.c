/********************************************************************
* Description:  remora-eth.c
*               This file, 'remora-eth.c', is a HAL component that
*               provides an ethernet connection to a external Enthernet
* 			 	controller running Remora PRU firmware.
*  				
*
* Author: Scott Alford
* License: GPL Version 2
*
*		Credit to GP Orcullo and PICnc V2 which originally inspired this
*		and portions of this code is based on stepgen.c by John Kasunich
*		and hm2_rpspi.c by Matsche
*
* Copyright (c) 2023 All rights reserved.
*
* Last change:
********************************************************************/


#include "rtapi.h"			/* RTAPI realtime OS API */
#include "rtapi_app.h"		/* RTAPI realtime module decls */
#include "hal.h"			/* HAL public API decls */

#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <errno.h>

#include <math.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>


#include "remora-eth-3.0.h"

#define MODNAME "remora-eth-3.0"
#define PREFIX "remora"

MODULE_AUTHOR("Scott Alford AKA scotta");
MODULE_DESCRIPTION("Driver for Remora Ethernet capable control board");
MODULE_LICENSE("GPL v2");


/***********************************************************************
*                STRUCTURES AND GLOBAL VARIABLES                       *
************************************************************************/

typedef struct {
	hal_bit_t		*enable;
	hal_bit_t		*reset;
	hal_bit_t		*motionEnabled;				// pin: motion.motion-enabled, 0 = machine off or not connected
	hal_bit_t		*PRUreset;
	bool			resetOld;
	hal_bit_t		*status;
	hal_bit_t 		*stepperEnable[JOINTS];
	int				pos_mode[JOINTS];
	hal_float_t 	*pos_cmd[JOINTS];			// pin: position command (position units)
	hal_float_t 	*vel_cmd[JOINTS];			// pin: velocity command (position units/sec)
	hal_float_t 	*pos_fb[JOINTS];			// pin: position feedback (position units)
	hal_s32_t		*count[JOINTS];				// pin: psition feedback (raw counts)
	hal_float_t 	pos_scale[JOINTS];			// param: steps per position unit
	double 			freq[JOINTS];				// frequency command sent to PRU (double: no rounding of the loop state)
	hal_float_t 	*freq_cmd[JOINTS];			// pin: frequency command monitoring, available in LinuxCNC
	hal_float_t 	maxvel[JOINTS];				// param: max velocity, (pos units/sec)
	hal_float_t 	maxaccel[JOINTS];			// param: max accel (pos units/sec^2)
	hal_float_t		*pgain[JOINTS];
	hal_float_t		*ff1gain[JOINTS];
	hal_float_t		*deadband[JOINTS];
	// double, like the HAL pins: a float prev_cmd turned (cmd - (float)cmd) into a permanent velocity
	// offset at standstill (up to 0.03 mm/s at 500..1000 mm) and a position dependent steady state error
	double 			old_pos_cmd[JOINTS];		// previous position command (counts)
	double 			old_pos_cmd_raw[JOINTS];	// previous position command (counts)
	double 			old_scale[JOINTS];			// stored scale value
	double 			scale_recip[JOINTS];		// reciprocal value used for scaling
	double			prev_cmd[JOINTS];
	double			cmd_d[JOINTS];				// command derivative
	hal_float_t 	*setPoint[VARIABLES];
	hal_float_t 	*processVariable[VARIABLES];
	hal_bit_t   	*outputs[DIGITAL_OUTPUTS];
	hal_bit_t   	*inputs[DIGITAL_INPUTS*2];
	hal_bit_t   	*NVMPGinputs[NVMPG_INPUTS];
	hal_bit_t		*homed[JOINTS];				// pin: home reference of the joint, from joint.N.homed (default 1)
	hal_bit_t		*unhome;					// pin: pulses that clear the home reference, to halui.joint.N.unhome
	hal_bit_t		*positionLost;
	hal_bit_t		*configError;
	hal_bit_t		*versionError;
	hal_bit_t		*boardLocked;
	hal_u32_t		*boardState;				// pin: last answer of the board, BOARD_...
	hal_u32_t		*lockReason;
	hal_u32_t		*lockModule;				// pin: number in the JSON list "Modules", starting at 1, 0 = no module
	hal_u32_t		*resetCause;
	hal_u32_t		*lateFills;
} data_t;

static data_t *data;


#pragma pack(push, 1)

typedef union
{
  // this allow structured access to the outgoing data without having to move it
  // this is the same structure as the Remora rxData structure
  struct
  {
    uint8_t txBuffer[BUFFER_SIZE];
  };
  struct
  {
	int32_t header;
    int32_t jointFreqCmd[JOINTS];
    float 	setPoint[VARIABLES];
	uint8_t jointEnable;
	uint32_t outputs;
    uint8_t seq;							// sequence number of this write, echoed by the firmware in the acknowledge
    uint8_t protoVersion;					// PROTO_VERSION
    uint8_t flags;							// WRITE_FLAG_ENABLE
    uint32_t bootId;						// returned from the last DATA
    uint8_t releaseId;						// returned from the last DATA
    uint32_t writeNo;						// counts every write of this component
  };
} txData_t;


typedef union
{
  // this allow structured access to the incoming data without having to move it
  // this is the same structure as the Remora txData structure
  struct
  {
    uint8_t rxBuffer[BUFFER_SIZE];
  };
  struct
  {
    int32_t header;
    int32_t jointFeedback[JOINTS];
    float 	processVariable[VARIABLES];
    uint32_t inputs;
	uint16_t NVMPGinputs;
	uint8_t  seq;							// echo of the sequence number of the read request
	uint8_t  protoVersion;					// PROTO_VERSION
	uint32_t bootId;						// random number of this start of the board, never 0
	uint8_t  releaseId;						// counted up at every end of a release
	uint8_t  boardState;					// BOARD_...
	uint8_t  lockReason;					// 0 = not locked
	uint8_t  lockModule;
	uint8_t  resetCause;
	uint8_t  lateFills;						// stops by the DMA protection since power up, stays at 255
  };
} rxData_t;

#pragma pack(pop)

// Wire format of the UDP packets, fixed numbers on purpose (not derived from JOINTS, VARIABLES, BUFFER_SIZE): if one of
// these fails, the firmware (source/remora.h) must be changed together with it. txData_t here = rxData_t there.
_Static_assert(sizeof(txData_t) == 64, "txData_t: size changed");
_Static_assert(sizeof(((txData_t *)0)->txBuffer) == 64, "txData_t: txBuffer size changed");
_Static_assert(offsetof(txData_t, header) == 0, "txData_t: header moved");
_Static_assert(offsetof(txData_t, jointFreqCmd) == 4, "txData_t: jointFreqCmd moved");
_Static_assert(offsetof(txData_t, setPoint) == 28, "txData_t: setPoint moved");
_Static_assert(offsetof(txData_t, jointEnable) == 44, "txData_t: jointEnable moved");
_Static_assert(offsetof(txData_t, outputs) == 45, "txData_t: outputs moved");
_Static_assert(offsetof(txData_t, seq) == 49, "txData_t: seq moved");
_Static_assert(offsetof(txData_t, protoVersion) == 50, "txData_t: protoVersion moved");
_Static_assert(offsetof(txData_t, flags) == 51, "txData_t: flags moved");
_Static_assert(offsetof(txData_t, bootId) == 52, "txData_t: bootId moved");
_Static_assert(offsetof(txData_t, releaseId) == 56, "txData_t: releaseId moved");
_Static_assert(offsetof(txData_t, writeNo) == 57, "txData_t: writeNo moved");
_Static_assert(offsetof(txData_t, writeNo) + sizeof(((txData_t *)0)->writeNo) == 61, "txData_t: end of the used bytes moved");

_Static_assert(sizeof(rxData_t) == 64, "rxData_t: size changed");
_Static_assert(sizeof(((rxData_t *)0)->rxBuffer) == 64, "rxData_t: rxBuffer size changed");
_Static_assert(offsetof(rxData_t, header) == 0, "rxData_t: header moved");
_Static_assert(offsetof(rxData_t, jointFeedback) == 4, "rxData_t: jointFeedback moved");
_Static_assert(offsetof(rxData_t, processVariable) == 28, "rxData_t: processVariable moved");
_Static_assert(offsetof(rxData_t, inputs) == 44, "rxData_t: inputs moved");
_Static_assert(offsetof(rxData_t, NVMPGinputs) == 48, "rxData_t: NVMPGinputs moved");
_Static_assert(offsetof(rxData_t, seq) == 50, "rxData_t: seq moved");
_Static_assert(offsetof(rxData_t, protoVersion) == 51, "rxData_t: protoVersion moved");
_Static_assert(offsetof(rxData_t, bootId) == 52, "rxData_t: bootId moved");
_Static_assert(offsetof(rxData_t, releaseId) == 56, "rxData_t: releaseId moved");
_Static_assert(offsetof(rxData_t, boardState) == 57, "rxData_t: boardState moved");
_Static_assert(offsetof(rxData_t, lockReason) == 58, "rxData_t: lockReason moved");
_Static_assert(offsetof(rxData_t, lockModule) == 59, "rxData_t: lockModule moved");
_Static_assert(offsetof(rxData_t, resetCause) == 60, "rxData_t: resetCause moved");
_Static_assert(offsetof(rxData_t, lateFills) == 61, "rxData_t: lateFills moved");
_Static_assert(offsetof(rxData_t, lateFills) + sizeof(((rxData_t *)0)->lateFills) == 62, "rxData_t: end of the used bytes moved");

static txData_t txData;
static rxData_t rxData;


/* other globals */
static int 			comp_id;				// component ID
static const char 	*modname = MODNAME;
static const char 	*prefix = PREFIX;
static int 			num_chan = 0;			// number of step generators configured
static long 		old_dtns;				// update_freq function period in nsec - (THIS IS RUNNING IN THE PI)
static double		dt;						// update_freq period in seconds  - (THIS IS RUNNING IN THE PI)
static double 		recip_dt;				// recprocal of period, avoids divides

static int64_t 		count[JOINTS] = { 0 };	// position in steps, continues when the 32 bit counter of the board overflows
static int32_t 		old_count[JOINTS] = { 0 };	// last accepted counter value of the board
static int32_t		accum_diff = 0;
static int 			invalidPause[JOINTS];		// periods until an invalid value of this joint is reported again

static int 			reset_gpio_pin = 25;				// debug pin

typedef enum CONTROL { POSITION, VELOCITY, INVALID } CONTROL;
char *ctrl_type[JOINTS] = { "p" };
RTAPI_MP_ARRAY_STRING(ctrl_type,JOINTS,"control type (pos or vel)");

int PRU_base_freq = -1;
RTAPI_MP_INT(PRU_base_freq, "PRU base thread frequency");

char *ip_addr = "10.10.10.10";
RTAPI_MP_STRING(ip_addr, "IP address of Remora board");

#define DST_PORT 27181
#define SRC_PORT 27181
#define SEND_TIMEOUT_US 10
#define RECV_TIMEOUT_US 10
#define READ_PCK_DELAY_NS 10000

int reply_timeout_us = 250;
RTAPI_MP_INT(reply_timeout_us, "max. wait for one reply in us (read + write together must fit into the servo period, limited to half of it)");

#define SEQ_OFFSET_READ		4			// position of the sequence number in a read request (behind the header)
#define VERSION_OFFSET_READ	5			// position of the protocol version in a read request
#define READ_REQ_LEN		6			// read request: header + sequence number + protocol version
#define ACK_LEN				5			// acknowledge: header + echoed sequence number
#define ACK_SEQ_POS			4			// position of the echoed sequence number in the acknowledge

static long reply_wait_us;				// reply_timeout_us, limited to half a servo period: limit_reply_wait()
static long reply_wait_period;			// servo period in nsec for which reply_wait_us was calculated, 0 = not yet

static int udpSocket = -1;
// Separate error counters: a successful read must not hide failing writes (the firmware would keep running on an
// old command set while LinuxCNC still reports status = 1).
static int readErrCount;
static int writeErrCount;
static uint8_t txSeq;					// sequence number of the last request
struct sockaddr_in dstAddr, srcAddr;
struct hostent *server;

// Release sequence. A release always starts with a rising edge of reset: the board gets a stop command, then the release
// with all values 0, and status only becomes 1 when the board reports that it runs with the release number used here.
typedef enum {
	LINK_OFF,							// nothing is sent
	LINK_CONNECTING,					// status = 0, one read per period, stop command and release as the board asks for them
	LINK_ENABLED,						// status = 1
	LINK_DISABLING						// status = 0, one stop command per period
} linkState_t;

#define CONNECT_CYCLES		50			// periods until an attempt to connect is given up
#define STOP_ATTEMPTS		3			// stop commands until an acknowledge is no longer waited for
#define INVALID_PAUSE		1000		// valid periods until the next invalid value counts as a new event
#define MOTION_CYCLES		10			// periods without frequency until a joint counts as standing still
#define UNHOME_DELAY_NS		500000000LL	// after status = 0, LinuxCNC must have reached the e-stop first
#define UNHOME_PERIOD_NS	500000000LL
#define UNHOME_PULSE_NS		200000000LL

static linkState_t	linkState = LINK_OFF;
static int 			connectCycles;		// periods since the edge of reset
static int 			stopCount;			// stop commands sent since the end of the release
static bool 		boardKnown;			// bootId is valid, there was contact since the component was loaded
static bool 		boardAnswered;		// valid answer during this attempt to connect: a write is allowed
static uint8_t 		boardAsksFor;		// answer of this period while connecting: BOARD_WAITING, BOARD_READY or 0
static uint32_t 	bootId;				// from the last valid answer
static uint8_t 		releaseId;			// from the last valid answer
static bool 		releaseAccepted;	// the board has acknowledged a release of this attempt, with the number ...
static uint8_t 		acceptedReleaseId;
static uint32_t 	writeNo;
static int 			cyclesSinceMotion;	// periods since the last write with a frequency
static uint32_t 	movingJoints;		// joints with a frequency in the last write, or in one before it as long as none is acknowledged
static uint32_t 	invalidJoints;		// joints whose frequency could not be calculated in the last update_freq()
static uint32_t 	invalidFeedback;	// joints whose pos-fb was calculated with an invalid scale in the last valid read
static uint32_t 	usedJoints;			// joints that were enabled at status = 1 at least once
static bool 		homePossible;		// there was a release since the position was lost, joints can be homed
static long long 	releaseEndTime;		// last change of status from 1 to 0
static long long 	unhomeStartTime;

/***********************************************************************
*                  LOCAL FUNCTION DECLARATIONS                         *
************************************************************************/

static int UDP_init(void);
static void unload(void);

static void update_freq(void *arg, long period);
static void pru_write(void *arg, long period);
static void pru_read(void *arg, long period);
static void limit_reply_wait(long period);
static int pru_transfer(int txSize, int rxSize, int32_t expected, int seqPos, uint8_t seq, int *errCount);
static void update_position_lost(void);
static const char *end_release(linkState_t next, bool lost);
static void disabled_by_linuxcnc(void);
static void joint_enabled_at_machine_off(void);
static void joint_disabled_in_motion(void);
static void joint_invalid_in_motion(void);
static void joint_enabled_while_connecting(void);
static double check_scale(data_t *data, int i);
static void stop_invalid(data_t *data, int i);
static bool update_position(bool newBoot);
static void update_inputs(void);
static void read_connecting(uint8_t state, bool newBoot, bool moved);
static int write_command(uint8_t flags);
static void write_stop(void);
static const char *lock_text(uint8_t reason);
static const char *reset_text(uint8_t cause);
static CONTROL parse_ctrl_type(const char *ctrl);



/***********************************************************************
*                       INIT AND EXIT CODE                             *
************************************************************************/

int rtapi_app_main(void)
{
    char name[HAL_NAME_LEN + 1];
	int n, retval;

	// parse stepgen control type
	for (n = 0; n < JOINTS; n++) {
		if(parse_ctrl_type(ctrl_type[n]) == INVALID) {
			rtapi_print_msg(RTAPI_MSG_ERR,
					"STEPGEN: ERROR: bad control type '%s' for axis %i (must be 'p' or 'v')\n",
					ctrl_type[n], n);
			return -1;
		}
    }
	

	// check to see if the PRU base frequency has been set at the command line
	if (PRU_base_freq != -1)
	{
		if ((PRU_base_freq < 40000) || (PRU_base_freq > 500000))
		{
			rtapi_print_msg(RTAPI_MSG_ERR, "ERROR: PRU base frequency incorrect\n");
			return -1;
		}
	}
	else
	{
		PRU_base_freq = PRU_BASEFREQ;
	}

	// read and write wait for their reply one after the other in the servo thread
	if ((reply_timeout_us < 50) || (reply_timeout_us > 2000))
	{
		rtapi_print_msg(RTAPI_MSG_ERR, "ERROR: reply_timeout_us must be 50 ... 2000\n");
		return -1;
	}
	

    // connect to the HAL, initialise the driver
    comp_id = hal_init(modname);
    if (comp_id < 0)
	{
		rtapi_print_msg(RTAPI_MSG_ERR, "%s ERROR: hal_init() failed \n", modname);
		return -1;
    }

	// allocate shared memory
	data = hal_malloc(sizeof(data_t));
	if (data == 0) {
		rtapi_print_msg(RTAPI_MSG_ERR,
			"%s: ERROR: hal_malloc() failed\n", modname);
		hal_exit(comp_id);
		return -1;
	}
	
	// Initialize the UDP socket
	if (UDP_init() < 0)
	{
		rtapi_print_msg(RTAPI_MSG_ERR, "Error: The board is unreachable\n");
		unload();
		return -1;
	}

	// export spiPRU SPI enable and status bits
	retval = hal_pin_bit_newf(HAL_IN, &(data->enable),
			comp_id, "%s.enable", prefix);
	if (retval != 0) goto error;
	
	retval = hal_pin_bit_newf(HAL_IN, &(data->reset),
			comp_id, "%s.reset", prefix);
	if (retval != 0) goto error;

	retval = hal_pin_bit_newf(HAL_IN, &(data->motionEnabled),
			comp_id, "%s.motion-enabled", prefix);
	if (retval != 0) goto error;
	*(data->motionEnabled) = 0;

	retval = hal_pin_bit_newf(HAL_OUT, &(data->status),
			comp_id, "%s.status", prefix);
	if (retval != 0) goto error;

	// loss of the position reference
	retval = hal_pin_bit_newf(HAL_OUT, &(data->unhome),
			comp_id, "%s.unhome", prefix);
	if (retval != 0) goto error;
	*(data->unhome) = 0;

	retval = hal_pin_bit_newf(HAL_OUT, &(data->positionLost),
			comp_id, "%s.position-lost", prefix);
	if (retval != 0) goto error;
	*(data->positionLost) = 0;

	// diagnosis, from the last answer of the board
	retval = hal_pin_bit_newf(HAL_OUT, &(data->configError),
			comp_id, "%s.config-error", prefix);
	if (retval != 0) goto error;
	*(data->configError) = 0;

	retval = hal_pin_bit_newf(HAL_OUT, &(data->versionError),
			comp_id, "%s.version-error", prefix);
	if (retval != 0) goto error;
	*(data->versionError) = 0;

	retval = hal_pin_bit_newf(HAL_OUT, &(data->boardLocked),
			comp_id, "%s.board-locked", prefix);
	if (retval != 0) goto error;
	*(data->boardLocked) = 0;

	retval = hal_pin_u32_newf(HAL_OUT, &(data->boardState),
			comp_id, "%s.board-state", prefix);
	if (retval != 0) goto error;
	*(data->boardState) = 0;

	retval = hal_pin_u32_newf(HAL_OUT, &(data->lockReason),
			comp_id, "%s.lock-reason", prefix);
	if (retval != 0) goto error;
	*(data->lockReason) = 0;

	retval = hal_pin_u32_newf(HAL_OUT, &(data->lockModule),
			comp_id, "%s.lock-module", prefix);
	if (retval != 0) goto error;
	*(data->lockModule) = 0;

	retval = hal_pin_u32_newf(HAL_OUT, &(data->resetCause),
			comp_id, "%s.reset-cause", prefix);
	if (retval != 0) goto error;
	*(data->resetCause) = 0;

	retval = hal_pin_u32_newf(HAL_OUT, &(data->lateFills),
			comp_id, "%s.late-fills", prefix);
	if (retval != 0) goto error;
	*(data->lateFills) = 0;


    // export all the variables for each joint
    for (n = 0; n < JOINTS; n++) {
		// export pins

		data->pos_mode[n] = (parse_ctrl_type(ctrl_type[n]) == POSITION);
/*
This is throwing errors from axis.py for some reason...
		
		if (data->pos_mode[n]){
			rtapi_print_msg(RTAPI_MSG_ERR, "Creating pos_mode[%d] = %d\n", n, data->pos_mode[n]);
			retval = hal_pin_float_newf(HAL_IN, &(data->pos_cmd[n]),
					comp_id, "%s.joint.%01d.pos-cmd", prefix, n);
			if (retval < 0) goto error;
			*(data->pos_cmd[n]) = 0.0;
		} else {
			rtapi_print_msg(RTAPI_MSG_ERR, "Creating vel_mode[%d] = %d\n", n, data->pos_mode[n]);
			retval = hal_pin_float_newf(HAL_IN, &(data->vel_cmd[n]),
					comp_id, "%s.joint.%01d.vel-cmd", prefix, n);
			if (retval < 0) goto error;
			*(data->vel_cmd[n]) = 0.0;			
		}
*/

		retval = hal_pin_bit_newf(HAL_IN, &(data->stepperEnable[n]),
				comp_id, "%s.joint.%01d.enable", prefix, n);
		if (retval != 0) goto error;

		retval = hal_pin_bit_newf(HAL_IN, &(data->homed[n]),
				comp_id, "%s.joint.%01d.homed", prefix, n);
		if (retval != 0) goto error;
		*(data->homed[n]) = 1;				// not connected: a lost position stays lost until LinuxCNC is restarted

		retval = hal_pin_float_newf(HAL_IN, &(data->pos_cmd[n]),
				comp_id, "%s.joint.%01d.pos-cmd", prefix, n);
		if (retval < 0) goto error;
		*(data->pos_cmd[n]) = 0.0;
		
		if (data->pos_mode[n] == 0){
			retval = hal_pin_float_newf(HAL_IN, &(data->vel_cmd[n]),
					comp_id, "%s.joint.%01d.vel-cmd", prefix, n);
			if (retval < 0) goto error;
			*(data->vel_cmd[n]) = 0.0;			
		}

		retval = hal_pin_float_newf(HAL_OUT, &(data->freq_cmd[n]),
		        comp_id, "%s.joint.%01d.freq-cmd", prefix, n);
		if (retval < 0) goto error;
		*(data->freq_cmd[n]) = 0.0;

		retval = hal_pin_float_newf(HAL_OUT, &(data->pos_fb[n]),
		        comp_id, "%s.joint.%01d.pos-fb", prefix, n);
		if (retval < 0) goto error;
		*(data->pos_fb[n]) = 0.0;
		
		retval = hal_param_float_newf(HAL_RW, &(data->pos_scale[n]),
		        comp_id, "%s.joint.%01d.scale", prefix, n);
		if (retval < 0) goto error;
		data->pos_scale[n] = 1.0;

		retval = hal_pin_s32_newf(HAL_OUT, &(data->count[n]),
		        comp_id, "%s.joint.%01d.counts", prefix, n);
		if (retval < 0) goto error;
		*(data->count[n]) = 0;
		
		retval = hal_pin_float_newf(HAL_IN, &(data->pgain[n]),
				comp_id, "%s.joint.%01d.pgain", prefix, n);
		if (retval < 0) goto error;
		*(data->pgain[n]) = 1.0;			// default 1.0, the value is used as it is (0 is no longer replaced by 1.0)
		
		retval = hal_pin_float_newf(HAL_IN, &(data->ff1gain[n]),
				comp_id, "%s.joint.%01d.ff1gain", prefix, n);
		if (retval < 0) goto error;
		*(data->ff1gain[n]) = 1.0;			// default 1.0, the value is used as it is
		
		retval = hal_pin_float_newf(HAL_IN, &(data->deadband[n]),
				comp_id, "%s.joint.%01d.deadband", prefix, n);
		if (retval < 0) goto error;
		*(data->deadband[n]) = 0.0;
		
		retval = hal_param_float_newf(HAL_RW, &(data->maxaccel[n]),
		        comp_id, "%s.joint.%01d.maxaccel", prefix, n);
		if (retval < 0) goto error;
		data->maxaccel[n] = 1.0;

		// 0 = limited by the PRU base frequency only (update_freq() always handled it, it was just never exported)
		retval = hal_param_float_newf(HAL_RW, &(data->maxvel[n]),
		        comp_id, "%s.joint.%01d.maxvel", prefix, n);
		if (retval < 0) goto error;
		data->maxvel[n] = 0.0;
	}

	for (n = 0; n < VARIABLES; n++) {
	// export pins

		retval = hal_pin_float_newf(HAL_IN, &(data->setPoint[n]),
		        comp_id, "%s.SP.%01d", prefix, n);
		if (retval < 0) goto error;
		*(data->setPoint[n]) = 0.0;

		retval = hal_pin_float_newf(HAL_OUT, &(data->processVariable[n]),
		        comp_id, "%s.PV.%01d", prefix, n);
		if (retval < 0) goto error;
		*(data->processVariable[n]) = 0.0;
	}

	for (n = 0; n < DIGITAL_OUTPUTS; n++) {
		retval = hal_pin_bit_newf(HAL_IN, &(data->outputs[n]),
				comp_id, "%s.output.%02d", prefix, n);
		if (retval != 0) goto error;
		*(data->outputs[n])=0;
	}

	for (n = 0; n < DIGITAL_INPUTS; n++) {
		retval = hal_pin_bit_newf(HAL_OUT, &(data->inputs[n]),
				comp_id, "%s.input.%02d", prefix, n);
		if (retval != 0) goto error;
		*(data->inputs[n])=0;

		retval = hal_pin_bit_newf(HAL_OUT, &(data->inputs[n+DIGITAL_INPUTS]),
				comp_id, "%s.input.%02d.not", prefix, n);
		if (retval != 0) goto error;
		*(data->inputs[n+DIGITAL_INPUTS])=1;

	}
	
	for (n = 0; n < NVMPG_INPUTS; n++) {
		retval = hal_pin_bit_newf(HAL_OUT, &(data->NVMPGinputs[n]),
				comp_id, "%s.NVMPGinput.%01d", prefix, n);
		if (retval != 0) goto error;
		*(data->NVMPGinputs[n])=0;
	}

	error:
	if (retval < 0) {
		rtapi_print_msg(RTAPI_MSG_ERR,
		        "%s: ERROR: pin export failed with err=%i\n",
		        modname, retval);
		unload();
		return -1;
	}


	// Export functions
	rtapi_snprintf(name, sizeof(name), "%s.update-freq", prefix);
	retval = hal_export_funct(name, update_freq, data, 1, 0, comp_id);
	if (retval < 0) {
		rtapi_print_msg(RTAPI_MSG_ERR,
		        "%s: ERROR: update function export failed\n", modname);
		unload();
		return -1;
	}

	rtapi_snprintf(name, sizeof(name), "%s.write", prefix);
	/* uses FP: frequency rounding and set points */
	retval = hal_export_funct(name, pru_write, 0, 1, 0, comp_id);
	if (retval < 0) {
		rtapi_print_msg(RTAPI_MSG_ERR,
		        "%s: ERROR: write function export failed\n", modname);
		unload();
		return -1;
	}

	rtapi_snprintf(name, sizeof(name), "%s.read", prefix);
	retval = hal_export_funct(name, pru_read, data, 1, 0, comp_id);
	if (retval < 0) {
		rtapi_print_msg(RTAPI_MSG_ERR,
		        "%s: ERROR: read function export failed\n", modname);
		unload();
		return -1;
	}

	retval = hal_ready(comp_id);
	if (retval < 0) {
		rtapi_print_msg(RTAPI_MSG_ERR,
		        "%s: ERROR: hal_ready() failed with err=%i\n", modname, retval);
		unload();
		return -1;
	}

	rtapi_print_msg(RTAPI_MSG_INFO, "%s: installed driver\n", modname);
    return 0;
}

void rtapi_app_exit(void)
{
	unload();
}

// also after an error while loading: LinuxCNC does not call rtapi_app_exit() then
static void unload(void)
{
	if (udpSocket >= 0)
	{
		shutdown(udpSocket, SHUT_RDWR);
		close(udpSocket);
		udpSocket = -1;
	}
	
    hal_exit(comp_id);
}


/***********************************************************************
*                   LOCAL FUNCTION DEFINITIONS                         *
************************************************************************/

int UDP_init(void)
{
	int ret;

	// Create a UDP socket
	udpSocket = socket(PF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (udpSocket < 0)
	{
		rtapi_print("ERROR: can't open socket: %s\n", strerror(errno));
		return -errno;
	}

	bzero((char*) &dstAddr, sizeof(dstAddr));
	dstAddr.sin_family = AF_INET;
	dstAddr.sin_addr.s_addr = inet_addr(ip_addr);
	dstAddr.sin_port = htons(DST_PORT);

	bzero((char*) &srcAddr, sizeof(srcAddr));
	srcAddr.sin_family = AF_INET;
	srcAddr.sin_addr.s_addr = htonl(INADDR_ANY);
	srcAddr.sin_port = htons(SRC_PORT);
	
	// bind the local socket to SCR_PORT
	ret = bind(udpSocket, (struct sockaddr *) &srcAddr, sizeof(srcAddr));
	if (ret < 0)
	{
		rtapi_print("ERROR: can't bind: %s\n", strerror(errno));
		return -errno;
	}
	
	// Connect to send and receive only to the server_addr
	ret = connect(udpSocket, (struct sockaddr*) &dstAddr, sizeof(struct sockaddr_in));
	if (ret < 0)
	{
		rtapi_print("ERROR: can't connect: %s\n", strerror(errno));
		return -errno;
	}

	struct timeval timeout;
	timeout.tv_sec = 0;
	timeout.tv_usec = RECV_TIMEOUT_US;

	ret = setsockopt(udpSocket, SOL_SOCKET, SO_RCVTIMEO, (char*) &timeout, sizeof(timeout));
	if (ret < 0) {
	rtapi_print("ERROR: can't set receive timeout socket option: %s\n",
		strerror(errno));
	return -errno;
	}

	timeout.tv_usec = SEND_TIMEOUT_US;
	ret = setsockopt(udpSocket, SOL_SOCKET, SO_SNDTIMEO, (char*) &timeout,
	  sizeof(timeout));
	if (ret < 0) {
	rtapi_print("ERROR: can't set send timeout socket option: %s\n",
		strerror(errno));
	return -errno;
	}

	return 0;
}

// scale must not be 0, no matter whether it is changed later or already 0 before the first period. NaN and infinity stay:
// update_freq() does not move the joint with them. Returns the value to calculate with: setp can change the parameter at any time.
static double check_scale(data_t *data, int i)
{
	double scale = data->pos_scale[i];

	if ((scale < 1e-20) && (scale > -1e-20))	// validate the new scale value
	{
		scale = 1.0;							// value too small, divide by zero is a bad thing
		data->pos_scale[i] = scale;
	}
	return scale;
}


// The frequency cannot be calculated (NaN or infinity): 0 instead. Every comparison with NaN is false, so it would pass all
// limits, and its conversion to int32 is undefined (it was sent as the highest frequency backwards). If the joint was moving,
// pru_write() ends the release: joint_invalid_in_motion().
static void stop_invalid(data_t *data, int i)
{
	data->freq[i] = 0.0;
	*(data->freq_cmd[i]) = 0.0;
	data->prev_cmd[i] = NAN;		// none, update_freq() starts again with the command of the next valid period
	invalidJoints |= (1U << i);

	if ((invalidPause[i] == 0) || (movingJoints & (1U << i)))		// always with the end of the release
	{
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: joint %d stopped, a value is NaN or infinite. Check pos-cmd or vel-cmd, pgain, ff1gain, "
				"deadband, scale, maxvel and maxaccel\n", modname, i);
	}
	invalidPause[i] = INVALID_PAUSE;
}


void update_freq(void *arg, long period)
{
	int i;
	data_t *data = (data_t *)arg;
	double max_ac, vel_cmd, dv, new_vel, max_freq, desired_freq;
		   
	double error, command, feedback;
	double periodfp, periodrecip;
	double pgain, ff1gain, deadband, scale;

	// precalculate timing constants
    periodfp = period * 0.000000001;
    periodrecip = 1.0 / periodfp;

    // calc constants related to the period of this function (LinuxCNC SERVO_THREAD)
    // only recalc constants if period changes
    if (period != old_dtns) 			// Note!! period = LinuxCNC SERVO_PERIOD
	{
		old_dtns = period;				// get ready to detect future period changes
		dt = period * 0.000000001; 		// dt is the period of this thread, used for the position loop
		recip_dt = 1.0 / dt;			// calc the reciprocal once here, to avoid multiple divides later
    }

    invalidJoints = 0;

    // loop through generators
	for (i = 0; i < JOINTS; i++)
	{
		scale = check_scale(data, i);

		// check for scale change
		if (scale != data->old_scale[i])
		{
			data->old_scale[i] = scale;		// get ready to detect future scale changes
				// we will need the reciprocal, and the accum is fixed point with
				//fractional bits, so we precalc some stuff
			data->scale_recip[i] = (1.0 / STEP_MASK) / scale;
		}

		// No connection (review B7): nothing is sent to the PRU, so the loop must not wind up either. Otherwise the
		// first write after a reset edge carried a frequency computed from the frozen feedback. prev_cmd follows the
		// command, so the feed forward derivative does not jump on the first period after the reconnect.
		if (*(data->status) == 0)
		{
			data->freq[i] = 0.0;
			*(data->freq_cmd[i]) = 0.0;
			data->prev_cmd[i] = *(data->pos_cmd[i]);
			invalidPause[i] = 0;
			continue;
		}

		// invalidFeedback: LinuxCNC (and in velocity mode its own control loop) works with this pos-fb until the next valid
		// read, even if scale has been corrected since then. With an infinite scale pos-fb is 0 and looks valid.
		// Before the limits: they would overwrite maxvel and maxaccel. Infinity is no problem there, it is limited
		if (!isfinite(scale) || (invalidFeedback & (1U << i)) || isnan(data->maxvel[i]) || isnan(data->maxaccel[i]))
		{
			stop_invalid(data, i);
			continue;
		}

		// calculate frequency limit
		max_freq = PRU_base_freq;

		// check for user specified frequency limit parameter
		if (data->maxvel[i] <= 0.0)
		{
			// set to zero if negative
			data->maxvel[i] = 0.0;
		}
		else
		{
			// parameter is non-zero, compare to max_freq
			desired_freq = data->maxvel[i] * fabs(scale);

			if (desired_freq > max_freq)
			{
				// parameter is too high, limit it
				data->maxvel[i] = max_freq / fabs(scale);
			}
			else
			{
				// lower max_freq to match parameter
				max_freq = data->maxvel[i] * fabs(scale);
			}
		}
		
		/* set internal accel limit to its absolute max, which is
		zero to full speed in one thread period */
		max_ac = max_freq * recip_dt;
		
		// check for user specified accel limit parameter
		if (data->maxaccel[i] <= 0.0)
		{
			// set to zero if negative
			data->maxaccel[i] = 0.0;
		}
		else 
		{
			// parameter is non-zero, compare to max_ac
			if ((data->maxaccel[i] * fabs(scale)) > max_ac)
			{
				// parameter is too high, lower it
				data->maxaccel[i] = max_ac / fabs(scale);
			}
			else
			{
				// lower limit to match parameter
				max_ac = data->maxaccel[i] * fabs(scale);
			}
		}

		/* at this point, all scaling, limits, and other parameter
		changes have been handled - time for the main control */

		

		if (data->pos_mode[i]) {

			/* POSITION CONTROL MODE */

			// use Proportional control with feed forward (pgain, ff1gain and deadband)
			
			pgain = *(data->pgain[i]);
			
			ff1gain = *(data->ff1gain[i]);
			
			if (*(data->deadband[i]) != 0)
			{
				deadband = *(data->deadband[i]);
			}
			else
			{
				deadband = fabs(1.0 / scale);
			}	
			
			// read the command and feedback
			command = *(data->pos_cmd[i]);
			feedback = *(data->pos_fb[i]);
			
			// calcuate the error
			error = command - feedback;

			// not left to the check below: the deadband would turn NaN into error = 0
			if (!isfinite(error) || !isfinite(deadband))
			{
				stop_invalid(data, i);
				continue;
			}
			
			// apply the deadband
			if (error > deadband)
			{
				error -= deadband;
			}
			else if (error < -deadband)
			{
				error += deadband;
			}
			else
			{
				error = 0;
			}
			
			// the last period was not valid: no feed forward in this one
			if (!isfinite(data->prev_cmd[i]))
			{
				data->prev_cmd[i] = command;
			}

			// calcuate command and derivatives
			data->cmd_d[i] = (command - data->prev_cmd[i]) * periodrecip;
			
			// save old values
			data->prev_cmd[i] = command;
				
			// calculate the output value
			vel_cmd = pgain * error + data->cmd_d[i] * ff1gain;
		
		} else {

			/* VELOCITY CONTROL MODE */
			
			// calculate velocity command in counts/sec
			vel_cmd = *(data->vel_cmd[i]);
		}	
			
		vel_cmd = vel_cmd * scale;

		if (!isfinite(vel_cmd))
		{
			stop_invalid(data, i);
			continue;
		}
		if (invalidPause[i] > 0)
		{
			invalidPause[i]--;
		}
			
		// apply frequency limit
		if (vel_cmd > max_freq) 
		{
			vel_cmd = max_freq;
		} 
		else if (vel_cmd < -max_freq) 
		{
			vel_cmd = -max_freq;
		}
		
		// calc max change in frequency in one period
		dv = max_ac * dt;
		
		// apply accel limit
		if ( vel_cmd > (data->freq[i] + dv) )
		{
			new_vel = data->freq[i] + dv;
		} 
		else if ( vel_cmd < (data->freq[i] - dv) ) 
		{
			new_vel = data->freq[i] - dv;
		}
		else
		{
			new_vel = vel_cmd;
		}
		
		// test for disabled stepgen
		if (*(data->stepperEnable[i]) == 0) {
			// set velocity to zero
			new_vel = 0; 
		}
		
		data->freq[i] = new_vel;				// to be sent to the PRU
		*(data->freq_cmd[i]) = data->freq[i];	// feedback to LinuxCNC
	}

}


// Read and write wait for their reply one after the other in the servo thread: with a longer wait lost replies would stop
// the thread for more than one period. The period is not known before the first call, so reply_timeout_us is only limited here.
static void limit_reply_wait(long period)
{
	const long max_us = period / 2000;		// half a period in us

	reply_wait_us = reply_timeout_us;
	if (reply_wait_us > max_us)
	{
		reply_wait_us = max_us;
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: reply_timeout_us=%d is too long, read and write must fit into the servo period of %ld us: using %ld us\n",
				modname, reply_timeout_us, period / 1000, max_us);
	}
	reply_wait_period = period;
}


void pru_read(void *arg, long period)
{
	const bool resetEdge = *(data->reset) && !(data->resetOld);
	uint8_t state;
	bool newBoot, moved, released;		// released: with the number of this component

	if (period != reply_wait_period)
	{
		limit_reply_wait(period);
	}

	data->resetOld = *(data->reset);
	boardAsksFor = 0;

	update_position_lost();

	if (!*(data->enable))
	{
		disabled_by_linuxcnc();
	}
	else if ((linkState == LINK_OFF) && resetEdge)
	{
		linkState = LINK_CONNECTING;
		connectCycles = 0;
		boardAnswered = false;
		releaseAccepted = false;
	}
	joint_enabled_while_connecting();

	if ((linkState != LINK_CONNECTING) && (linkState != LINK_ENABLED))
	{
		return;
	}
	if (linkState == LINK_CONNECTING)
	{
		connectCycles++;
	}

	// Only a matching reply is processed; on a timeout the old buffer must NOT be evaluated again.
	// read request: header + sequence number + version (pru_write builds its complete packet again)
	txData.header = PRU_READ;
	txData.txBuffer[SEQ_OFFSET_READ] = ++txSeq;
	txData.txBuffer[VERSION_OFFSET_READ] = PROTO_VERSION;

	if (!pru_transfer(READ_REQ_LEN, BUFFER_SIZE, PRU_DATA, (int)offsetof(rxData_t, seq), txSeq, &readErrCount))
	{
		if ((linkState == LINK_ENABLED) && (readErrCount > 2))
		{
			const char *lost = end_release(LINK_DISABLING, false);
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: connection lost, 3 read requests without reply%s\n", modname, lost);
		}
		else if ((linkState == LINK_CONNECTING) && (connectCycles >= CONNECT_CYCLES))
		{
			end_release(LINK_OFF, false);
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, %s\n", modname, boardAnswered ?
					"the board stopped answering" : "no reply from the board (power, cable, IP address or a firmware that is too old)");
		}
		return;
	}

	// The version decides whether the other bytes mean anything at all
	if (rxData.protoVersion != PROTO_VERSION)
	{
		const char *lost = end_release(LINK_OFF, false);
		*(data->versionError) = 1;
		*(data->configError) = 0;
		*(data->boardLocked) = 0;
		*(data->boardState) = BOARD_INVALID;
		*(data->lockReason) = 0;
		*(data->lockModule) = 0;
		*(data->resetCause) = 0;
		*(data->lateFills) = 0;
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: firmware too %s (protocol %d, this component %d), update both together%s\n", modname,
				(rxData.protoVersion < PROTO_VERSION) ? "old" : "new", rxData.protoVersion, PROTO_VERSION, lost);
		return;
	}

	state = rxData.boardState;
	*(data->versionError) = 0;
	*(data->boardLocked) = (state == BOARD_LOCKED);
	*(data->configError) = (state == BOARD_LOCKED) && (rxData.lockReason >= 1) && (rxData.lockReason <= 9);
	*(data->boardState) = state;
	*(data->lockReason) = rxData.lockReason;
	*(data->lockModule) = rxData.lockModule;
	*(data->resetCause) = rxData.resetCause;
	*(data->lateFills) = rxData.lateFills;

	// an e-stop answer to a read of the right version only comes from a locked board; without boot ID it can only be locked
	if ((((rxData.header != PRU_DATA) || (rxData.bootId == 0)) && (state != BOARD_LOCKED)) || (state > BOARD_LOCKED))
	{
		state = BOARD_INVALID;
	}

	newBoot = false;
	moved = false;
	released = (state == BOARD_RELEASED) && boardKnown && (rxData.bootId == bootId) && (rxData.releaseId == releaseId);
	if ((state != BOARD_INVALID) && (rxData.bootId != 0))
	{
		newBoot = boardKnown && (rxData.bootId != bootId);
		moved = update_position(newBoot);
		bootId = rxData.bootId;
		releaseId = rxData.releaseId;
		boardKnown = true;
		boardAnswered = true;
	}
	// Not before the board runs (state 0): an input that has not been read yet looks like "not triggered". The same is true
	// for a locked board, whose modules can be missing (it answers with PRU_ESTOP). The last values stay.
	if ((state != BOARD_INVALID) && (rxData.header == PRU_DATA))
	{
		update_inputs();
	}

	if (linkState == LINK_CONNECTING)
	{
		read_connecting(state, newBoot, moved);
	}
	else if (!released)
	{
		const char *lost = end_release(LINK_OFF, newBoot || moved);
		if (state == BOARD_LOCKED)
		{
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: board locked until restart: %s (reason %d, module %d)%s\n", modname,
					lock_text(rxData.lockReason), rxData.lockReason, rxData.lockModule, lost);
		}
		else if (newBoot)
		{
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: board has restarted: %s (cause %d, late fills %d)%s\n", modname,
					reset_text(rxData.resetCause), rxData.resetCause, rxData.lateFills, lost);
		}
		else
		{
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: board has ended the release (state %d)%s\n", modname, rxData.boardState, lost);
		}
	}
}


// Answer of the board while connecting, see the comment at linkState_t. The writes follow in pru_write().
static void read_connecting(uint8_t state, bool newBoot, bool moved)
{
	// steps after the end of the last release; without effect if its end has already cleared the reference
	moved = moved && homePossible;

	if (state == BOARD_LOCKED)
	{
		const char *lost = end_release(LINK_OFF, newBoot || moved);
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, board locked until restart: %s (reason %d, module %d)%s\n", modname,
				lock_text(rxData.lockReason), rxData.lockReason, rxData.lockModule, lost);
	}
	else if (newBoot)
	{
		const char *lost = end_release(LINK_OFF, true);
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, board has restarted: %s (cause %d, late fills %d)%s\n", modname,
				reset_text(rxData.resetCause), rxData.resetCause, rxData.lateFills, lost);
	}
	else if (moved)
	{
		const char *lost = end_release(LINK_OFF, true);
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, the board has moved after the end of the release%s\n", modname, lost);
	}
	else if (*(data->positionLost))
	{
		end_release(LINK_OFF, false);
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, position lost and joints still homed. Wait a second and try again. "
				"If this stays, connect remora.unhome and remora.joint.N.homed or restart LinuxCNC\n", modname);
	}
	else if ((state == BOARD_RELEASED) && releaseAccepted && (rxData.releaseId == acceptedReleaseId))
	{
		// it can have changed while waiting for this answer
		joint_enabled_while_connecting();
		if (linkState != LINK_CONNECTING)
		{
			return;
		}
		linkState = LINK_ENABLED;
		readErrCount = 0;
		writeErrCount = 0;
		cyclesSinceMotion = MOTION_CYCLES;
		movingJoints = 0;
		homePossible = true;
		*(data->status) = 1;
		rtapi_print_msg(RTAPI_MSG_INFO, "%s: connected, board released\n", modname);
	}
	else if (connectCycles >= CONNECT_CYCLES)
	{
		end_release(LINK_OFF, false);
		if (state == BOARD_RELEASED)
		{
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, the board is used by someone else\n", modname);
		}
		else
		{
			rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, the board does not accept the release (state %d)\n", modname,
					rxData.boardState);
		}
	}
	else if ((state == BOARD_WAITING) || (state == BOARD_READY))
	{
		boardAsksFor = state;
	}
}


// Takes the counters over. Returns true if one of them has changed. A counter of a restarted board (newBoot) has nothing
// to do with the old one: it only becomes the new reference, the last known position stays.
static bool update_position(bool newBoot)
{
	int i;
	int32_t raw;
	double scale;
	bool moved = false;

	for (i = 0; i < JOINTS; i++)
	{
		raw = rxData.jointFeedback[i];

		if (!boardKnown)
		{
			count[i] = raw;					// first contact: start with the counter of the board
			old_count[i] = raw;
		}
		else if (newBoot)
		{
			old_count[i] = raw;
		}

		// difference modulo 2^32: right across an overflow of the counter
		accum_diff = (int32_t)((uint32_t)raw - (uint32_t)old_count[i]);
		if (accum_diff != 0)
		{
			moved = true;
		}

		count[i] += accum_diff;
		old_count[i] = raw;

		*(data->count[i]) = (int32_t)count[i];		// the lower 32 bit
		// double: a float has a 24 bit mantissa, the feedback would be quantised above 16.7 M steps
		scale = check_scale(data, i);
		*(data->pos_fb[i]) = (double)(count[i]) / scale;
		if (isfinite(scale))
		{
			invalidFeedback &= ~(1U << i);
		}
		else
		{
			invalidFeedback |= (1U << i);		// update_freq() does not move the joint
		}
	}

	return moved;
}


static void update_inputs(void)
{
	int i;

	// Feedback
	for (i = 0; i < VARIABLES; i++)
	{
		*(data->processVariable[i]) = rxData.processVariable[i]; 
	}

	// Inputs
	for (i = 0; i < DIGITAL_INPUTS; i++)
	{
		if ((rxData.inputs & (1U << i)) != 0)
		{
			*(data->inputs[i]) = 1; 		// input is high
			*(data->inputs[i+DIGITAL_INPUTS]) = 0; 		// inverted
		}
		else
		{
			*(data->inputs[i]) = 0;			// input is low
			*(data->inputs[i+DIGITAL_INPUTS]) = 1; 		// inverted
		}
	}
	
	// NVMPG Inputs
	for (i = 0; i < NVMPG_INPUTS; i++)
	{
		if ((rxData.NVMPGinputs & (1U << i)) != 0)
		{
			*(data->NVMPGinputs[i]) = 1; 		// input is high
		}
		else
		{
			*(data->NVMPGinputs[i]) = 0;			// input is low
		}
	}
}


// Leaves LINK_CONNECTING or LINK_ENABLED. A hard stop during motion can cost steps, the position is lost then as well.
// Returns the addition for the message of the caller: one line per change of the state, never one per period.
static const char *end_release(linkState_t next, bool lost)
{
	if (linkState == LINK_ENABLED)
	{
		*(data->status) = 0;
		releaseEndTime = rtapi_get_time();
		if (cyclesSinceMotion < MOTION_CYCLES)
		{
			lost = true;
		}
	}

	if (lost && !*(data->positionLost))
	{
		const long long now = rtapi_get_time();
		unhomeStartTime = releaseEndTime + UNHOME_DELAY_NS;
		if (unhomeStartTime < now)
		{
			unhomeStartTime = now;
		}
		*(data->positionLost) = 1;
	}

	if (lost)
	{
		homePossible = false;
	}

	linkState = next;
	stopCount = 0;
	return lost ? ". Position lost: reset the e-stop again when the joints are unhomed, then home" : "";
}


// Clears the home reference of all used joints. A joint is used if it was enabled at status = 1 at least once: without
// that it cannot have been homed. Not before UNHOME_DELAY_NS: until LinuxCNC has reached the e-stop, a running homing
// sequence can still finish and set homed after the position was lost.
static void update_position_lost(void)
{
	int i;
	long long elapsed;
	bool homed = false;

	if (!*(data->positionLost))
	{
		return;
	}

	for (i = 0; i < JOINTS; i++)
	{
		if ((usedJoints & (1U << i)) && *(data->homed[i]))
		{
			homed = true;
		}
	}

	elapsed = rtapi_get_time() - unhomeStartTime;
	if ((elapsed >= 0) && !homed)
	{
		*(data->positionLost) = 0;
	}
	*(data->unhome) = homed && (elapsed >= 0) && ((elapsed % UNHOME_PERIOD_NS) < UNHOME_PULSE_NS);
}


// enable = 0: ends the release or the attempt to connect, the stop command follows in the same period
static void disabled_by_linuxcnc(void)
{
	const char *lost;

	if (linkState == LINK_ENABLED)
	{
		lost = end_release(LINK_DISABLING, false);
		rtapi_print_msg(*lost ? RTAPI_MSG_ERR : RTAPI_MSG_INFO, "%s: disabled by LinuxCNC%s\n", modname, lost);
	}
	else if (linkState == LINK_CONNECTING)
	{
		// without a valid answer there is no number to send, and no write must reach an unknown firmware
		end_release(boardAnswered ? LINK_DISABLING : LINK_OFF, false);
		rtapi_print_msg(RTAPI_MSG_INFO, "%s: disabled by LinuxCNC while connecting\n", modname);
	}
}


// joint.N.enable = 1 while motion-enabled = 0 (C-23b): motion switches both in the same period, so the enable is fixed to 1 or
// the HAL line of motion-enabled is missing. The joint would keep moving after "machine off", see joint_enabled_while_connecting().
// Ends the release for all joints, the stop command follows in the same period. Unused joints count as well.
static void joint_enabled_at_machine_off(void)
{
	int i, length = 0;
	char joints[2 * JOINTS + 1];			// " 0 1 2"
	const char *lost;

	if (*(data->motionEnabled))
	{
		return;
	}
	for (i = 0; i < JOINTS; i++)
	{
		if (*(data->stepperEnable[i]))
		{
			joints[length++] = ' ';
			joints[length++] = (char)('0' + i);
		}
	}
	if (length == 0)
	{
		return;
	}
	joints[length] = 0;

	lost = end_release(LINK_DISABLING, false);
	rtapi_print_msg(RTAPI_MSG_ERR, "%s: joint%s enabled, but the machine is off, all joints stopped. Add the HAL line "
			"\"net motion-enabled motion.motion-enabled => remora.motion-enabled\" if it is missing, and connect joint.N.amp-enable-out to "
			"remora.joint.N.enable, do not use setp%s\n", modname, joints, lost);
}


// joint.N.enable = 0 while the joint moves ("machine off", following error): it stops without ramp and can lose steps, but
// the board would keep the release. Ends it, the stop command follows in the same period. What counts is the last frequency
// that was sent: update_freq has already set the new one to 0.
static void joint_disabled_in_motion(void)
{
	int i, length = 0;
	char joints[2 * JOINTS + 1];			// " 0 1 2"
	const char *lost;

	for (i = 0; i < JOINTS; i++)
	{
		if ((movingJoints & (1U << i)) && !*(data->stepperEnable[i]))
		{
			joints[length++] = ' ';
			joints[length++] = (char)('0' + i);
		}
	}
	if (length == 0)
	{
		return;
	}
	joints[length] = 0;

	lost = end_release(LINK_DISABLING, true);
	rtapi_print_msg(RTAPI_MSG_ERR, "%s: joint%s disabled while moving, stopped without ramp%s\n", modname, joints, lost);
}


// NaN or infinity for a joint that moves (C-6b): it stops without ramp and can lose steps, the others would keep moving, and
// LinuxCNC does not notice it reliably. Ends the release, the stop command follows in the same period. As above, the last
// frequency that was sent counts, not MOTION_CYCLES: a joint that has already been sent 0 Hz loses nothing. stop_invalid()
// has reported what to check.
static void joint_invalid_in_motion(void)
{
	int i, length = 0;
	char joints[2 * JOINTS + 1];			// " 0 1 2"
	const char *lost;

	for (i = 0; i < JOINTS; i++)
	{
		if (movingJoints & invalidJoints & (1U << i))
		{
			joints[length++] = ' ';
			joints[length++] = (char)('0' + i);
		}
	}
	if (length == 0)
	{
		return;
	}
	joints[length] = 0;

	lost = end_release(LINK_DISABLING, true);
	rtapi_print_msg(RTAPI_MSG_ERR, "%s: joint%s with an invalid value while moving, all joints stopped without ramp%s\n", modname, joints, lost);
}


// joint.N.enable = 1 before status = 1: LinuxCNC only enables the joints with "machine on", so the pin is fixed to 1 or the
// machine is still on from before. With a fixed enable a joint keeps moving after "machine off": LinuxCNC sets the command
// to the feedback, and ff1gain makes the next command out of it. Ends the attempt to connect, unused joints count as well.
// The same applies to motion-enabled: fixed to 1, it would hide a fixed enable from joint_enabled_at_machine_off().
static void joint_enabled_while_connecting(void)
{
	int i, length = 0;
	char joints[2 * JOINTS + 1];			// " 0 1 2"

	if (linkState != LINK_CONNECTING)
	{
		return;
	}
	for (i = 0; i < JOINTS; i++)
	{
		if (*(data->stepperEnable[i]))
		{
			joints[length++] = ' ';
			joints[length++] = (char)('0' + i);
		}
	}
	if ((length == 0) && !*(data->motionEnabled))
	{
		return;
	}
	joints[length] = 0;

	// as in disabled_by_linuxcnc(): the board can already be released, but no write must reach an unknown firmware
	end_release(boardAnswered ? LINK_DISABLING : LINK_OFF, false);
	if (length == 0)
	{
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, motion-enabled is 1 before the machine is on. Connect motion.motion-enabled to "
				"remora.motion-enabled, do not use setp. If it is connected, the machine was still on: reset the e-stop again\n", modname);
		return;
	}
	rtapi_print_msg(RTAPI_MSG_ERR, "%s: not connected, joint%s enabled before the machine is on. Connect joint.N.amp-enable-out to "
			"remora.joint.N.enable, do not use setp. If it is connected, the machine was still on: reset the e-stop again\n", modname, joints);
}


void pru_write(void *arg, long period)
{
	int i, reply;
	uint32_t moving;

	// enable can change between read and write
	if (!*(data->enable))
	{
		disabled_by_linuxcnc();
	}
	else if (linkState == LINK_ENABLED)
	{
		joint_invalid_in_motion();
		if (linkState == LINK_ENABLED)
		{
			joint_enabled_at_machine_off();
		}
		if (linkState == LINK_ENABLED)
		{
			joint_disabled_in_motion();
		}
	}
	else
	{
		joint_enabled_while_connecting();
	}

	if (linkState == LINK_DISABLING)
	{
		write_stop();
		return;
	}

	if (linkState == LINK_CONNECTING)
	{
		// both without any value, motion and outputs start with the first write after status = 1
		if (boardAsksFor == BOARD_WAITING)
		{
			memset(&txData, 0, sizeof(txData));
			write_command(0);
		}
		else if (boardAsksFor == BOARD_READY)
		{
			memset(&txData, 0, sizeof(txData));
			// without acknowledge it stays open who has released the board: it falls back and gets a new number
			releaseAccepted = (write_command(WRITE_FLAG_ENABLE) == PRU_ACKNOWLEDGE);
			acceptedReleaseId = releaseId;
		}
		return;
	}

	if (linkState != LINK_ENABLED)
	{
		return;
	}

	// Joint frequency commands
	if (cyclesSinceMotion < MOTION_CYCLES)
	{
		cyclesSinceMotion++;
	}
	for (i = 0; i < JOINTS; i++)
	{
		// round to nearest (truncation biased small speeds towards 0 by up to 1 step/s)
		txData.jointFreqCmd[i] = (int32_t)((data->freq[i] >= 0.0) ? (data->freq[i] + 0.5) : (data->freq[i] - 0.5));
		if (txData.jointFreqCmd[i] != 0)
		{
			cyclesSinceMotion = 0;
		}
	}

	txData.jointEnable = 0;
	for (i = 0; i < JOINTS; i++)
	{
		if (*(data->stepperEnable[i]))
		{
			txData.jointEnable |= (1U << i);		
		}
	}
	usedJoints |= txData.jointEnable;

	moving = 0;
	for (i = 0; i < JOINTS; i++)
	{
		if ((txData.jointEnable & (1U << i)) && (txData.jointFreqCmd[i] != 0))
		{
			moving |= (1U << i);
		}
	}
	movingJoints |= moving;

	// Set points
	for (i = 0; i < VARIABLES; i++)
	{
		txData.setPoint[i] = *(data->setPoint[i]);
	}

	// Outputs
	txData.outputs = 0;
	for (i = 0; i < DIGITAL_OUTPUTS; i++)
	{
		if (*(data->outputs[i]))
		{
			txData.outputs |= (1U << i);		// output is high
		}
	}

	reply = write_command(WRITE_FLAG_ENABLE);
	if (reply == PRU_ACKNOWLEDGE)
	{
		movingJoints = moving;		// without the acknowledge the board may still run the frequency of an older write
	}
	if (reply == PRU_ESTOP)
	{
		const char *lost = end_release(LINK_DISABLING, false);
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: the board has rejected a command%s\n", modname, lost);
	}
	else if ((reply == 0) && (writeErrCount > 2))
	{
		const char *lost = end_release(LINK_DISABLING, false);
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: connection lost, 3 commands without acknowledge%s\n", modname, lost);
	}
}


// Sends txData (the values are set by the caller) and returns the header of the reply: PRU_ACKNOWLEDGE, PRU_ESTOP
// (rejected) or 0 (no reply)
static int write_command(uint8_t flags)
{
	txData.header = PRU_WRITE;
	txData.seq = ++txSeq;
	txData.protoVersion = PROTO_VERSION;
	txData.flags = flags;
	txData.bootId = bootId;
	txData.releaseId = releaseId;
	txData.writeNo = ++writeNo;

	if (!pru_transfer(BUFFER_SIZE, ACK_LEN, PRU_ACKNOWLEDGE, ACK_SEQ_POS, txSeq, &writeErrCount))
	{
		return 0;
	}
	return rxData.header;
}


// One stop command per period, until the board has acknowledged it or STOP_ATTEMPTS are sent
static void write_stop(void)
{
	memset(&txData, 0, sizeof(txData));
	stopCount++;
	if (write_command(0) == PRU_ACKNOWLEDGE)
	{
		linkState = LINK_OFF;
	}
	else if (stopCount >= STOP_ATTEMPTS)
	{
		linkState = LINK_OFF;
		rtapi_print_msg(RTAPI_MSG_ERR, "%s: stop command not acknowledged, the board has stopped already or stops by its own time limit\n", modname);
	}
}


static const char *lock_text(uint8_t reason)
{
	switch (reason)
	{
		case 1:		return "configuration is not valid JSON";
		case 2:		return "configuration is too big";
		case 3:		return "no usable configuration: none stored (default loaded), wrong entry at the top level or no modules";
		case 4:		return "safe mode";
		case 5:		return "invalid thread entry in the configuration";
		case 6:		return "module without or with unknown Thread or Type";
		case 7:		return "invalid value in a module (pin, bit, joint, type)";
		case 8:		return "pin cannot be used for the encoder";
		case 9:		return "pin, joint, bit or thread used twice, or pin reserved by the board";
		case 16:	return "no watchdog";
		case 17:	return "configuration upload";
		case 18:	return "no boot ID";
		case 19:	return "step generator does not stop";
		default:	return "unknown";
	}
}


static const char *reset_text(uint8_t cause)
{
	switch (cause)
	{
		case 1:		return "power up or reset button";
		case 2:		return "watchdog";
		case 3:		return "DMA protection";
		case 4:		return "fault or other software reset";
		case 5:		return "new configuration";
		case 6:		return "upload aborted";
		case 7:		return "upload timed out";
		case 8:		return "other (temperature, JTAG, other watchdog)";
		default:	return "unknown";
	}
}


// Send one request and wait (max. reply_wait_us) for the MATCHING reply.
// The reply must also carry the sequence number of THIS request (byte seqPos): a late reply of an earlier request
// (same header) is discarded instead of being taken as the current one. Read and write count their own errors.
// Replies that arrive too late stay in the socket buffer; the old code then took the reply of the previous request as
// the answer to the current one, and the request/reply pairing could stay shifted for good (read always got the
// "ackn" of the last write -> pos-fb frozen while status stayed 1). Therefore:
//   1. stale datagrams are drained before sending
//   2. only a reply with the expected header or an e-stop is accepted, both with the exact length and the sequence number
//      of this request, everything else is discarded
// Returns 1 on a valid reply, 0 on timeout. The caller ends the release after three timeouts in a row.
int pru_transfer(int txSize, int rxSize, int32_t expected, int seqPos, uint8_t seq, int *errCount)
{
	int ret, n;
	long long t1;

	// 1. drain stale replies (bounded, keeps the realtime thread deterministic)
	for (n = 0; n < 16; n++)
	{
		if (recv(udpSocket, rxData.rxBuffer, sizeof(rxData.rxBuffer), MSG_DONTWAIT) <= 0)
		{
			break;
		}
	}

	// Send datagram
	ret = send(udpSocket, txData.txBuffer, txSize, 0);

	// 2. receive until the matching reply arrives
	t1 = rtapi_get_time();
	do {
		ret = recv(udpSocket, rxData.rxBuffer, sizeof(rxData.rxBuffer), MSG_DONTWAIT);

		if (ret >= (int)sizeof(rxData.header))
		{
			if (((rxData.header == PRU_ESTOP) || (rxData.header == expected)) &&
				(ret == rxSize) && (rxData.rxBuffer[seqPos] == seq))
			{
				*errCount = 0;
				return 1;
			}
			continue;				// not the reply to this request: discard, keep waiting
		}

		rtapi_delay(READ_PCK_DELAY_NS);
	} while ((rtapi_get_time() - t1) < (long long)reply_wait_us * 1000);

	(*errCount)++;
	return 0;
}


static CONTROL parse_ctrl_type(const char *ctrl)
{
    if(!ctrl || !*ctrl || *ctrl == 'p' || *ctrl == 'P') return POSITION;
    if(*ctrl == 'v' || *ctrl == 'V') return VELOCITY;
    return INVALID;
}
