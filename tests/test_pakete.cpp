// Zerlegung der UDP-Pakete (udpPacket.cpp) ohne lwIP. Was das Board danach tut, prüfen test_upload und test_comms.
#include "modules/comms/udpPacket.h"
#include "check.h"
#include <initializer_list>
#include <string.h>

// Inhalt eines Pakets: Kopf, danach an jeder Stelle ein anderer Wert ungleich 0. Hinter dem kopierten Teil steht 0xEE
static uint8_t buffer[80];
static void fill(uint32_t header, size_t copied)
{
	for (size_t i = 0; i < sizeof(buffer); i++) buffer[i] = (uint8_t)(0x40 + i);
	memcpy(buffer, &header, 4);
	memset(buffer + copied, 0xEE, sizeof(buffer) - copied);
}
static size_t least(size_t a, size_t b) { return a < b ? a : b; }

static void dataPackets()
{
	const struct { uint32_t header; dataPacketKind_t kind; } headers[] = {
		{0x72656164, dataPacketKind_t::READ}, {0x77726974, dataPacketKind_t::WRITE},		// Zahlen aus remora-eth-3.0.c
		{PRU_NVMPG, dataPacketKind_t::INVALID}, {PRU_DATA, dataPacketKind_t::INVALID}, {PRU_ACKNOWLEDGE, dataPacketKind_t::INVALID},
		{0U, dataPacketKind_t::INVALID}, {0xFFFFFFFFU, dataPacketKind_t::INVALID},
		{0x64616572, dataPacketKind_t::INVALID}, {0x74697277, dataPacketKind_t::INVALID}};	// READ und WRITE mit vertauschter Bytefolge

	for (const auto& h : headers)
	{
		for (size_t len = 0; len <= 70; len++)
		{
			const size_t wanted = least(len, BUFFER_SIZE);
			for (size_t copied = 0; copied <= wanted; copied++)		// auch jede unvollständige Kopie
			{
				fill(h.header, copied);
				const dataPacket_t p = parseDataPacket(buffer, copied, len);
				const dataPacketKind_t kind = (copied >= 4) ? h.kind : dataPacketKind_t::INVALID;
				CHECK(p.kind == kind, "Kopf 0x%x, %d von %d Byte: Art %d", (unsigned)h.header, (int)copied, (int)len, (int)p.kind);
				if (kind == dataPacketKind_t::INVALID) continue;

				CHECK(p.complete == (copied == wanted), "Kopf 0x%x, %d von %d Byte: vollständig %d", (unsigned)h.header, (int)copied, (int)len, p.complete);
				const int seq = (kind == dataPacketKind_t::READ) && (copied > 4) ? 0x44 : 0;
				CHECK(p.seq == seq, "Kopf 0x%x, %d von %d Byte: seq 0x%x", (unsigned)h.header, (int)copied, (int)len, p.seq);
				const int version = (kind == dataPacketKind_t::READ) && (copied > 5) ? 0x45 : 0;
				CHECK(p.version == version, "Kopf 0x%x, %d von %d Byte: Version 0x%x", (unsigned)h.header, (int)copied, (int)len, p.version);
			}
		}
	}

	// die drei READ der HAL-Komponenten: nur der Kopf, mit seq, mit seq und Version
	const uint8_t read[] = {'d', 'a', 'e', 'r', 7, PROTO_VERSION};
	const struct { size_t len; int seq, version; } reads[] = {{4, 0, 0}, {5, 7, 0}, {6, 7, PROTO_VERSION}};
	for (const auto& r : reads)
	{
		const dataPacket_t p = parseDataPacket(read, r.len, r.len);
		CHECK((p.kind == dataPacketKind_t::READ) && p.complete && (p.seq == r.seq) && (p.version == r.version), "READ mit %d Byte: seq %d, Version %d", (int)r.len, p.seq, p.version);
	}
}

static bool filled(const mpgData_t& m, size_t from, uint8_t value)
{
	for (size_t i = from; i < sizeof(m.payload); i++) if (m.payload[i] != value) return false;
	return true;
}
static void mpgPackets()
{
	const uint32_t good = 0x6D706764;								// Zahl aus nvmpg.c
	for (uint32_t header : {good, 0x6467706DU, 0U, (uint32_t)PRU_WRITE, (uint32_t)PRU_READ})
	{
		for (size_t len = 0; len <= 70; len++)
		{
			for (size_t copied = 0; copied <= least(len, 57); copied++)
			{
				fill(header, copied);
				mpgData_t m;
				memset(m.payload, 0xAA, sizeof(m.payload));
				const bool ok = parseMpgPacket(buffer, copied, len, m);
				const bool valid = (header == good) && (len >= 4) && (len <= 57) && (copied == len);
				CHECK(ok == valid, "Kopf 0x%x, %d von %d Byte: angenommen %d", (unsigned)header, (int)copied, (int)len, ok);
				if (valid) CHECK((memcmp(m.payload, buffer, len) == 0) && filled(m, len, 0), "%d Byte: Inhalt oder Rest falsch", (int)len);
				else CHECK(filled(m, 0, 0xAA), "Kopf 0x%x, %d von %d Byte: abgelehnt, Ziel verändert", (unsigned)header, (int)copied, (int)len);
			}
		}
	}
}

int main()
{
	dataPackets();
	mpgPackets();
	return result();
}
