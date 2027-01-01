#include "udpPacket.h"

#include <cstring>


// header, little endian. False if it has not been copied completely
static bool readHeader(const uint8_t *buf, size_t copied, uint32_t &header)
{
	if (copied < sizeof(header))
	{
		return false;
	}
	memcpy(&header, buf, sizeof(header));
	return true;
}

dataPacket_t parseDataPacket(const uint8_t *buf, size_t copied, size_t packetLen)
{
	dataPacket_t packet = {dataPacketKind_t::INVALID, 0U, 0U, false};
	uint32_t header = 0U;

	if (!readHeader(buf, copied, header))
	{
		return packet;
	}

	packet.complete = (copied >= ((packetLen < BUFFER_SIZE) ? packetLen : (size_t)BUFFER_SIZE));

	if (header == PRU_READ)
	{
		packet.kind = dataPacketKind_t::READ;
		// both are optional: LinuxCNC components before t2 send the header only, or the header and seq
		packet.seq = (copied > SEQ_OFFSET_READ) ? buf[SEQ_OFFSET_READ] : 0U;
		packet.version = (copied > VERSION_OFFSET_READ) ? buf[VERSION_OFFSET_READ] : 0U;
	}
	else if (header == PRU_WRITE)
	{
		packet.kind = dataPacketKind_t::WRITE;
	}
	return packet;
}

bool parseMpgPacket(const uint8_t *buf, size_t copied, size_t packetLen, mpgData_t &out)
{
	uint32_t header = 0U;

	if ((packetLen > sizeof(out.payload)) || (copied != packetLen) || !readHeader(buf, copied, header) || (header != PRU_NVMPG))
	{
		return false;
	}

	memcpy(out.payload, buf, packetLen);
	memset(&out.payload[packetLen], 0, sizeof(out.payload) - packetLen);	// no stale bytes behind a shorter packet
	return true;
}
