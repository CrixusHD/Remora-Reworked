#ifndef UDPPACKET_H
#define UDPPACKET_H

#include <cstddef>
#include <cstdint>

#include "configuration.h"
#include "remora.h"

// What a received UDP packet is, without lwIP and without global data (tests/test_pakete.cpp). The callbacks in ethernet.cpp
// copy the packet once and act on the result. buf holds the first `copied` bytes of a packet of packetLen bytes: fewer than
// expected means that lwIP could not copy it completely.

enum class dataPacketKind_t : uint8_t
{
	INVALID,									// unknown header or shorter than the header: no answer
	READ,
	WRITE										// RemoraComms::writeReceived() decides whether it counts
};

struct dataPacket_t
{
	dataPacketKind_t	kind;
	uint8_t				seq;					// READ: to be echoed in the reply, 0 = not sent (WRITE: rxData_t)
	uint8_t				version;				// READ: protocol version of the LinuxCNC component, 0 = not sent (before t2)
	bool				complete;				// everything up to BUFFER_SIZE has been copied, false without a complete header
};

// Remora data port 27181. buf: at most BUFFER_SIZE bytes are used.
dataPacket_t parseDataPacket(const uint8_t *buf, size_t copied, size_t packetLen);

// MPG port 27182. True: valid packet, out holds it with the rest set to 0. False: out is unchanged.
bool parseMpgPacket(const uint8_t *buf, size_t copied, size_t packetLen, mpgData_t &out);

#endif
