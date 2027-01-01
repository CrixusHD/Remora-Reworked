#ifndef MESSAGESERVER_H
#define MESSAGESERVER_H

#include <cstddef>
#include <cstdint>

/*
 * Reads the stored messages (messageLog.h) over the network: one request, one answer, nothing is kept per client. The
 * other side is tools/board_meldungen.py, change both together. All fields are little endian.
 *
 * There is only an answer while no LinuxCNC is connected, the last steps are played (RemoraComms::inUse()) and no
 * configuration upload runs: it takes up to 1 ms of the main loop, LinuxCNC waits 250 us for its own. A locked board
 * answers, also after LOCK_DMA_RUNNING: the DMA interrupt goes first.
 */

#define MESSAGE_PORT				27183
#define MESSAGE_REQUEST_MAGIC		0x514C4D52U		// "RMLQ"
#define MESSAGE_REPLY_MAGIC			0x414C4D52U		// "RMLA"
#define MESSAGE_VERSION				1U
#define MESSAGE_TEXT_MAX			1024U			// with all headers below one ethernet frame, never fragmented
#define MESSAGE_FLAG_TRUNCATED		0x0001U			// messageRange_t

typedef struct
{
	uint32_t magic;
	uint16_t version;
	uint16_t part;									// messagePart_t
	uint32_t offset;								// 0 to the end of the part. Already overwritten: the answer begins at oldest
} messageRequest_t;

typedef struct
{
	uint32_t magic;
	uint16_t part;
	uint16_t flags;
	uint32_t bootId;								// another one than before: restarted, begin again. 0 = none
	uint32_t oldest;								// messageRange_t
	uint32_t offset;								// of the first byte behind this header
	uint32_t end;									// messageRange_t
} messageReply_t;									// the text follows, its length is the rest of the packet

// fixed numbers (D-6): the script does not know this file
static_assert(sizeof(messageRequest_t) == 12, "messageRequest_t: size changed");
static_assert(offsetof(messageRequest_t, magic) == 0, "messageRequest_t: magic moved");
static_assert(offsetof(messageRequest_t, version) == 4, "messageRequest_t: version moved");
static_assert(offsetof(messageRequest_t, part) == 6, "messageRequest_t: part moved");
static_assert(offsetof(messageRequest_t, offset) == 8, "messageRequest_t: offset moved");
static_assert(sizeof(messageReply_t) == 24, "messageReply_t: size changed");
static_assert(offsetof(messageReply_t, magic) == 0, "messageReply_t: magic moved");
static_assert(offsetof(messageReply_t, part) == 4, "messageReply_t: part moved");
static_assert(offsetof(messageReply_t, flags) == 6, "messageReply_t: flags moved");
static_assert(offsetof(messageReply_t, bootId) == 8, "messageReply_t: bootId moved");
static_assert(offsetof(messageReply_t, oldest) == 12, "messageReply_t: oldest moved");
static_assert(offsetof(messageReply_t, offset) == 16, "messageReply_t: offset moved");
static_assert(offsetof(messageReply_t, end) == 20, "messageReply_t: end moved");
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the packets are little endian");

void messageServerSetBootId(uint32_t id);			// restartDrawBootId()
void messageServerInit(void);						// after udpServer_init()

#endif
