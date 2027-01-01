
#ifndef REMORA_ETH_3_0_H
#define REMORA_ETH_3_0_H


#define JOINTS				6  			// Number of joints - set this the same as Remora firmware code!!!. Max 8 joints
#define VARIABLES          	4 			// Number of command values - set this the same Remora firmware code!!!
#define DIGITAL_OUTPUTS		16
#define DIGITAL_INPUTS		32
#define NVMPG_INPUTS		10

#define BUFFER_SIZE			64 			

#define PRU_DATA			0x64617461 	// "data" payload
#define PRU_READ          	0x72656164  // "read" payload
#define PRU_WRITE         	0x77726974  // "writ" payload
#define PRU_ACKNOWLEDGE		0x61636b6e	// "ackn" payload
#define PRU_ERR		        0x6572726f	// "erro" payload
#define PRU_ESTOP           0x65737470  // "estp" payload
#define PRU_NVMPG           0x6D706764

// Version of the packet layout and of the release sequence, increase it with every change of either. Bytes that are not
// used yet are sent as 0, so 0 means "older than version 1". Different versions: no write is ever sent, nothing moves.
#define PROTO_VERSION		1

#define WRITE_FLAG_ENABLE	0x01		// txData_t.flags: global release. 0 = stop command, the board ignores all values

// rxData_t.boardState
#define BOARD_INVALID		0
#define BOARD_WAITING		1			// waits for a stop command
#define BOARD_READY			2			// ready for the release
#define BOARD_RELEASED		3
#define BOARD_LOCKED		4			// locked until it is restarted, see lockReason

#define STEPBIT				22			// bit location in DDS accum
#define STEP_MASK			(1L<<STEPBIT)
#define STEP_OFFSET			(1L<<(STEPBIT-1))

#define PRU_BASEFREQ		40000 		// Base freq of the PRU stepgen in Hz



#endif
