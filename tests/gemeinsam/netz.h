// Gemeinsame simulierte Zeit [ns] und das Netz dazwischen. Der PC-Takt wartet in der HAL-Komponente auf Antworten, dabei
// laufen Board-Takt und Pakete weiter. Ein Paket, das nichts abbekommt, braucht je Richtung 20 bis 60 us.
// Nur in test_gemeinsam.cpp einbinden.
#pragma once
#include <functional>
#include <map>
#include <random>
#include <string>
#include "board_seite.h"
#include "check.h"
#include "hal_seite.h"

namespace net
{
	constexpr int64_t US = 1000, MS = 1000000;
	constexpr size_t RING = 5;				// so viele Rahmen fasst der Empfang des Boards (ENET_RXBD_NUM)

	struct Packet
	{
		bool toBoard;
		int	 number;						// durchgezählt seit countFrom()
		std::vector<uint8_t> data;
		// das ändert der Eingriff
		bool drop = false;
		int64_t delay = 0;					// zusätzlich
		std::vector<int64_t> copies = {};	// weitere Exemplare, so viel später

		bool is(uint32_t header) const { uint32_t h = 0; if (data.size() >= 4) memcpy(&h, data.data(), 4); return h == header; }
		bool isWrite() const { return is(PRU_WRITE); }
		bool enables() const { return isWrite() && (data.size() > 51) && (data[51] & WRITE_FLAG_ENABLE); }
	};

	inline int64_t now = 0;
	inline std::function<void(Packet&)> fault;		// Störung der Übertragung, leer = keine
	inline std::mt19937 random(1);
	inline int number = 0;

	// ---------------------------------------------------------------- Board
	inline bool powered = false;
	inline int64_t firstTick = 0, tickCount = 0;
	inline int ppm = 0;								// so viel langsamer läuft die Uhr des Boards
	inline int64_t busyUntil = 0;					// so lange hängt die Hauptschleife des Boards
	inline std::vector<Packet> ring;
	inline std::multimap<int64_t, std::function<void()>> events;

	// Beobachtung
	inline int64_t (*countSteps)(void) = [] { return (int64_t)0; };	// Schritte an den Klemmen
	inline int accepted = 0;						// vom Board bestätigte WRITEs
	inline int64_t lastAccepted = 0;				// Ankunft des letzten
	inline bool released = false;
	inline int releases = 0;						// Freigaben, die begonnen haben
	inline int64_t releaseEnd = 0;
	inline char endedBy = 0;						// Ende der Freigabe: W = WRITE, T = Zeitlimit im Servo-Takt, X = anderes
	inline int sentReads = 0, sentStops = 0, sentEnables = 0;	// von der HAL, auch verlorene

	inline void observe(char by)
	{
		const bool is = powered && comms->getStatus();
		if (is && !released) releases++;
		if (!is && released) { releaseEnd = now; endedBy = by; }
		released = is;
	}

	inline void at(int64_t time, std::function<void()> what) { events.emplace(time, std::move(what)); }

	// ---------------------------------------------------------------- PC
	inline std::multimap<int64_t, std::vector<uint8_t>> toPc;		// Socket der HAL: Ankunft und Paket

	inline void transmit(Packet p)
	{
		if (fault) fault(p);
		if (p.drop) return;
		static int64_t last[2];				// auf dem Kabel überholt kein Paket ein anderes, nur ein verspätetes wird überholt
		int64_t due = now + p.delay + (int64_t)(20 * US + random() % (40 * US));
		if (p.delay == 0) due = last[p.toBoard] = std::max(due, last[p.toBoard]);
		p.copies.insert(p.copies.begin(), 0);
		for (int64_t later : p.copies)
		{
			if (!p.toBoard) { toPc.emplace(due + later, p.data); continue; }
			at(due + later, [p] { if (powered && (ring.size() < RING)) ring.push_back(p); });
		}
	}

	inline void boardReceives(const Packet& p)
	{
		const uint32_t before = rxData.writeNo;
		const bool wasReleased = released;
		const std::vector<uint8_t> reply = fw::receive(p.data);
		Packet answer{false, number++, reply};
		if (p.isWrite() && answer.is(PRU_ACKNOWLEDGE))
		{
			accepted++;
			lastAccepted = now;
		}
		observe('W');
		if (wasReleased && released && (rxData.writeNo != before) && (before != 0))
			CHECK((int32_t)(rxData.writeNo - before) > 0, "Board übernimmt WRITE %u nach %u", (unsigned)rxData.writeNo, before);
		if (!reply.empty()) transmit(answer);
	}

	inline void advanceTo(int64_t target)
	{
		while (true)
		{
			const int64_t tick = powered ? firstTick + tickCount * 25 * US + tickCount * ppm * 25 / 1000 : INT64_MAX;
			const int64_t event = events.empty() ? INT64_MAX : events.begin()->first;
			const int64_t packet = ring.empty() ? INT64_MAX : std::max(now, busyUntil);
			const int64_t next = std::min(tick, std::min(event, packet));
			if (next > target) break;
			now = std::max(now, next);
			if (next == tick)
			{
				const int64_t steps = countSteps();
				tickCount++;
				fw::tick();
				observe('T');
				CHECK(released || (countSteps() == steps), "Schritt ohne Freigabe");
			}
			else if (next == event)
			{
				const std::function<void()> what = events.begin()->second;
				events.erase(events.begin());
				what();
			}
			else
			{
				const Packet p = ring.front();
				ring.erase(ring.begin());
				boardReceives(p);
			}
		}
		now = std::max(now, target);
	}

	// Board einschalten: Das Netz antwortet sofort, comms->start() folgt nach untilReady
	inline void boot(const fw::Start& start, int64_t untilReady = 0)
	{
		fw::boot(start);
		powered = true;
		firstTick = now;
		tickCount = 0;
		if (untilReady == 0) fw::setupDone();
		else at(now + untilReady, fw::setupDone);
	}
	inline void powerOff(void)
	{
		powered = false;
		fw::powerOff();
		ring.clear();
		observe('X');
	}
	// aus, nach down wieder ein
	inline void restart(const fw::Start& start, int64_t down, int64_t untilReady)
	{
		powerOff();
		at(now + down, [=] { boot(start, untilReady); });
	}

	inline std::vector<std::string> messages;		// Meldungen der HAL
	inline bool said(const char* part)
	{
		for (const std::string& m : messages) if (m.find(part) != std::string::npos) return true;
		return false;
	}
	inline std::string lastMessage(void) { return messages.empty() ? "keine Meldung" : messages.back(); }

	inline const volatile bool* halStatus = nullptr;	// remora.status

	// jedes WRITE der HAL: Werte nur bei status = 1, freie Bytes 0
	inline void checkWrite(const std::vector<uint8_t>& p)
	{
		CHECK(p.size() == 64, "WRITE mit %zu Byte", p.size());
		if (p.size() != 64) return;
		for (size_t i = 61; i < 64; i++) CHECK(p[i] == 0, "freies Byte %zu im WRITE: 0x%02x", i, p[i]);
		CHECK((p[51] & ~WRITE_FLAG_ENABLE) == 0, "flags 0x%02x", p[51]);
		if (*halStatus) CHECK(p[51] == WRITE_FLAG_ENABLE, "Nullkommando bei status = 1");
		else for (size_t i = 4; i < 49; i++) CHECK(p[i] == 0, "Wert 0x%02x an Stelle %zu bei status = 0", p[i], i);
	}
}

// ---------------------------------------------------------------- Aufrufe aus der HAL-Komponente
long long simNow(void) { return net::now; }
void simDelay(long ns) { net::advanceTo(net::now + ns); }
void simMessage(int, const char* text) { net::messages.push_back(text); }
void simSend(const void* data, size_t n)
{
	const uint8_t* d = (const uint8_t*)data;
	net::Packet p{true, net::number++, std::vector<uint8_t>(d, d + n)};
	if (p.isWrite()) net::checkWrite(p.data);
	(p.enables() ? net::sentEnables : p.isWrite() ? net::sentStops : net::sentReads)++;
	net::transmit(p);
}
ssize_t simReceive(void* data, size_t n)
{
	if (net::toPc.empty() || (net::toPc.begin()->first > net::now)) return -1;
	const std::vector<uint8_t> p = net::toPc.begin()->second;
	net::toPc.erase(net::toPc.begin());
	const size_t len = std::min(n, p.size());
	memcpy(data, p.data(), len);
	return (ssize_t)len;
}
