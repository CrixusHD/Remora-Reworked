// Meldungen des Boards über das Netz: Ablage (diag/messageLog.cpp) und UDP-Port 27183 (diag/messageServer.cpp).
// Ein "Reset" löscht alles außer s_ring. Ob .noinit den Reset am Chip übersteht, zeigt nur das Board. Nachgebildet sind lwIP,
// die UART und das Interrupt-Register; die Freigabe ist die echte (RemoraComms).
#include "check.h"
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "MIMXRT1052.h"
#include "fsl_common.h"
#include "fakes/link.h"

// ---------------------------------------------------------------- UART und Interrupt
static uint32_t fakeIpsr;								// 0 = Hauptschleife
static uint32_t __get_IPSR(void) { return fakeIpsr; }

static std::string uart;
static void (*onUart)(void) = nullptr;
extern "C" int DbgConsole_SendDataReliable(uint8_t* data, size_t size)
{
	if (onUart != nullptr) onUart();
	uart.append((const char*)data, size);
	return (int)size;
}

#define _write		firmwareWrite						// _write() des PCs bleibt, wie es ist
#include "../Remora-RT1052-cpp/source/diag/messageLog.cpp"
#undef _write

static int serverPrints;								// printf in messageServer.cpp
static int serverPrint(const char*, ...) { serverPrints++; return 0; }
#include "lwip/udp.h"
#define printf		serverPrint
#include "../Remora-RT1052-cpp/source/diag/messageServer.cpp"
#undef printf

#define POWER_ON	SRC_SRSR_IPP_RESET_B_MASK
#define USER_RESET	SRC_SRSR_IPP_USER_RESET_B_MASK
#define SOFTWARE	SRC_SRSR_LOCKUP_SYSRESETREQ_MASK
#define WATCHDOG	SRC_SRSR_WDOG3_RST_B_MASK

volatile bool configUploadActive;

static std::mt19937 rng(1);

// ---------------------------------------------------------------- lwIP
struct Sent { uint32_t ip; int port; std::string data; };
static std::vector<Sent> sent;
static std::vector<udp_pcb*> pcbs;
static int livePbufs;
static bool noMemory, noPcb, bindFails;
static ip_addr_t senderInPbuf;						// lwip/udp.h: die Adresse darf im Paket liegen, nach pbuf_free() gilt sie nicht mehr

struct udp_pcb* udp_new(void) { if (noPcb) return nullptr; udp_pcb* p = new udp_pcb(); pcbs.push_back(p); return p; }
void udp_remove(udp_pcb* p) { for (size_t i = 0; i < pcbs.size(); i++) if (pcbs[i] == p) { pcbs.erase(pcbs.begin() + i); delete p; return; } }
err_t udp_bind(udp_pcb* p, const ip_addr_t* ip, u16_t port) { if (bindFails) return ERR_USE; p->local_ip = *ip; p->local_port = port; return ERR_OK; }
void udp_recv(udp_pcb* p, udp_recv_fn fn, void* arg) { p->recv = fn; p->recv_arg = arg; }
err_t udp_sendto(udp_pcb*, pbuf* b, const ip_addr_t* to, u16_t port)
{
	CHECK((b->next == nullptr) && (b->len == b->tot_len), "Antwort in mehreren Teilen");
	sent.push_back({to->addr, port, std::string((const char*)b->payload, b->tot_len)});
	return ERR_OK;
}
static pbuf* newPbuf(const std::string& data)
{
	pbuf* b = (pbuf*)calloc(1, sizeof(pbuf) + data.size() + 1U);
	b->payload = b + 1;
	b->len = b->tot_len = (u16_t)data.size();
	memcpy(b->payload, data.data(), data.size());
	livePbufs++;
	return b;
}
pbuf* pbuf_alloc(pbuf_layer, u16_t len, pbuf_type type)
{
	CHECK(type == PBUF_RAM, "Antwort nicht am Stück");
	return noMemory ? nullptr : newPbuf(std::string(len, '\xEE'));
}
u8_t pbuf_free(pbuf* b)
{
	u8_t n = 0;
	senderInPbuf.addr = 0xEEEEEEEEU;
	while (b != nullptr) { pbuf* next = b->next; free(b); livePbufs--; n++; b = next; }
	return n;
}

static constexpr uint32_t PC_IP = 0x010A0A0AU;			// 10.10.10.1
static constexpr u16_t PC_PORT = 40000;
static void deliver(pbuf* b)
{
	senderInPbuf.addr = PC_IP;
	pcbs.at(0)->recv(pcbs.at(0)->recv_arg, pcbs.at(0), b, &senderInPbuf, PC_PORT);
	CHECK(livePbufs == 0, "%d pbufs nicht freigegeben", livePbufs);
}
static std::string request(uint32_t part, uint32_t offset)
{
	const messageRequest_t r = {MESSAGE_REQUEST_MAGIC, MESSAGE_VERSION, (uint16_t)part, offset};
	return std::string((const char*)&r, sizeof(r));
}
static size_t answers(const std::string& packet)		// Zahl der Antworten auf dieses Paket
{
	sent.clear();
	deliver(newPbuf(packet));
	return sent.size();
}

// ---------------------------------------------------------------- Board
static void print(const std::string& text)				// wie printf(), stdout gibt höchstens 1024 Byte auf einmal weiter
{
	for (size_t i = 0; i < text.size(); i += 1024)
	{
		std::string piece = text.substr(i, 1024);
		const int n = firmwareWrite(1, &piece[0], (int)piece.size());
		CHECK(n == (int)piece.size(), "_write() gibt %d zurück", n);
	}
}

static void reset()
{
	memset(s_start, 0, sizeof(s_start));
	memset(s_previous, 0, sizeof(s_previous));
	s_startLength = s_previousLength = 0;
	s_startDone = s_startTruncated = s_previousTruncated = s_ringOpen = false;
	uart.clear();
}
static void boot(uint32_t srsr) { reset(); messageLogBegin(srsr); }

static messageRange_t range(uint32_t part) { messageRange_t r; CHECK(messageLogRange(part, r), "Teil %u fehlt", part); return r; }
static std::string text(uint32_t part, uint32_t step = 100)
{
	const messageRange_t r = range(part);
	std::string all;
	for (uint32_t at = r.oldest; at < r.end;)
	{
		std::vector<uint8_t> piece(step);
		const uint32_t n = messageLogCopy(part, at, piece.data(), step);
		CHECK((n > 0U) && (n <= step), "Teil %u, Stelle %u: %u Byte", part, at, n);
		if (n == 0U) break;
		all.append((const char*)piece.data(), n);
		at += n;
	}
	return all;
}
static std::string lines(size_t size)					// verschiedene Zeilen, genau size Byte
{
	static int number = 0;
	std::string all;
	while (all.size() < size) all += "message " + std::to_string(number++) + "\n";
	return all.substr(0, size);
}

static void makeBoard(int wanted)
{
	delete comms;
	comms = new RemoraComms();
	fakeLink::startBoard();
	comms->runModule();
	if (wanted == BOARD_LOCKED) comms->lock(LOCK_NO_CONFIG);
	if ((wanted == BOARD_READY) || (wanted == BOARD_RELEASED)) CHECK(fakeLink::deliver(fakeLink::makeWrite(false)), "Nullkommando abgelehnt");
	if (wanted == BOARD_RELEASED)
	{
		CHECK(fakeLink::deliver(fakeLink::makeWrite(true)), "Freigabe abgelehnt");
		fakeLink::command.jointFreqCmd[0] = 1234;
		CHECK(fakeLink::deliver(fakeLink::makeWrite(true)) && (rxData.jointFreqCmd[0] == 1234), "Sollwert kommt nicht an");
	}
	CHECK(fakeLink::boardNow().boardState == wanted, "Voraussetzung: Zustand %d statt %d", fakeLink::boardNow().boardState, wanted);
}

static void server()
{
	while (!pcbs.empty()) udp_remove(pcbs[0]);
	noMemory = noPcb = bindFails = false;
	configUploadActive = false;
	serverPrints = 0;
	messageServerSetBootId(fakeLink::BOOT_ID);
	messageServerInit();
}

// ---------------------------------------------------------------- A1
static void startteil_bleibt()
{
	boot(POWER_ON);
	const std::string start = lines(10000);
	print(start);
	messageLogStartDone();
	CHECK((text(MESSAGE_PART_START) == start) && text(MESSAGE_PART_LATER).empty(), "Startteil falsch");

	std::string later;
	while (later.size() < 100U * 1024U)
	{
		const std::string piece = lines(1U + rng() % 3000U);
		print(piece);
		later += piece;
	}
	const messageRange_t s = range(MESSAGE_PART_START), l = range(MESSAGE_PART_LATER);
	CHECK((text(MESSAGE_PART_START) == start) && !s.truncated && (s.oldest == 0U), "Startteil nach 100 KB verändert");
	CHECK((l.end == later.size()) && (l.oldest == l.end - 2048U), "Ring: %u bis %u", l.oldest, l.end);
	CHECK(text(MESSAGE_PART_LATER) == later.substr(later.size() - 2048U), "Ring enthält nicht das Ende");
	CHECK(uart == start + later, "Text auf der UART verändert");

	// jede Länge um die Grenze des Rings
	for (size_t size : {1U, 2047U, 2048U, 2049U, 4096U, 5000U})
	{
		boot(POWER_ON);
		messageLogStartDone();
		const std::string t = lines(size);
		print(t);
		CHECK(text(MESSAGE_PART_LATER, 1024) == (size > 2048U ? t.substr(size - 2048U) : t), "Ring mit %u Byte", (unsigned)size);
	}
}

static void startteil_voll()
{
	boot(POWER_ON);
	const std::string all = lines(16384);
	print(all);
	CHECK((text(MESSAGE_PART_START) == all) && !range(MESSAGE_PART_START).truncated && text(MESSAGE_PART_LATER).empty(), "genau voll gilt als Überlauf");
	print("rest 1\n");
	print("rest 2\n");
	messageLogStartDone();
	print("rest 3\n");
	CHECK((text(MESSAGE_PART_START) == all) && range(MESSAGE_PART_START).truncated, "Überlauf nicht angezeigt");
	CHECK(text(MESSAGE_PART_LATER) == "rest 1\nrest 2\nrest 3\n", "Rest fehlt im Ring: %s", text(MESSAGE_PART_LATER).c_str());

	// eine Meldung über die Grenze: geteilt, nichts verloren
	boot(POWER_ON);
	print(all.substr(0, 16380));
	print("0123456789");
	CHECK((text(MESSAGE_PART_START) == all.substr(0, 16380) + "0123") && (text(MESSAGE_PART_LATER) == "456789"), "Meldung an der Grenze falsch geteilt");

	// Überlauf vor messageLogBegin(): der Ring gehört noch dem vorigen Lauf
	boot(POWER_ON);
	messageLogStartDone();
	print("end of the run\n");
	reset();
	print(lines(20000));
	messageLogBegin(SOFTWARE);
	CHECK(text(MESSAGE_PART_PREVIOUS) == "end of the run\n", "voriger Lauf überschrieben");
	CHECK(range(MESSAGE_PART_START).truncated && text(MESSAGE_PART_LATER).empty(), "Überlauf vor messageLogBegin()");
}

// ---------------------------------------------------------------- A2
static void voriger_lauf()
{
	for (uint32_t srsr : {SOFTWARE, WATCHDOG, SOFTWARE | WATCHDOG})
	{
		boot(POWER_ON);
		print("start\n");
		messageLogStartDone();
		print("New configuration stored, reset\n");
		boot(srsr);
		CHECK(text(MESSAGE_PART_PREVIOUS) == "New configuration stored, reset\n", "SRSR 0x%x: \"%s\"", srsr, text(MESSAGE_PART_PREVIOUS).c_str());
		CHECK(!range(MESSAGE_PART_PREVIOUS).truncated && text(MESSAGE_PART_LATER).empty(), "neuer Ring nicht leer");
		print("second\n");
		messageLogStartDone();
		CHECK(text(MESSAGE_PART_PREVIOUS) == "New configuration stored, reset\n", "voriger Lauf im Lauf verändert");
		boot(srsr);										// nach dem Start keine Meldung
		CHECK(text(MESSAGE_PART_PREVIOUS).empty(), "Meldung des vorletzten Laufs");
	}

	boot(POWER_ON);
	messageLogStartDone();
	const std::string t = lines(7000);
	print(t);
	boot(SOFTWARE);
	CHECK((text(MESSAGE_PART_PREVIOUS) == t.substr(7000 - 2048)) && range(MESSAGE_PART_PREVIOUS).truncated, "Ende eines langen Laufs");
	CHECK(range(MESSAGE_PART_PREVIOUS).oldest == 0U, "Zählung beginnt nicht bei 0");

	// beschädigter Text: nur Lesbares geht hinaus
	boot(POWER_ON);
	messageLogStartDone();
	print(std::string("a\tb\r\n\0\x1b\x7f\xc3z", 10));
	boot(WATCHDOG);
	CHECK(text(MESSAGE_PART_PREVIOUS) == "a\tb\r\n????z", "nicht druckbar: %s", text(MESSAGE_PART_PREVIOUS).c_str());

	// beschädigte Länge: nie hinter den Puffer lesen
	s_previousLength = 0xFFFFFFFFU;
	CHECK((range(MESSAGE_PART_PREVIOUS).end == 2048U) && (text(MESSAGE_PART_PREVIOUS).size() == 2048U), "liest hinter den vorigen Lauf");
}

static void ringRandom()
{
	volatile uint8_t* p = (volatile uint8_t*)&s_ring;
	for (size_t i = 0; i < sizeof(s_ring); i++) p[i] = (uint8_t)rng();
}

static void kaltstart_leer()
{
	for (uint32_t srsr : {POWER_ON, USER_RESET, POWER_ON | SOFTWARE, USER_RESET | WATCHDOG, 0U, SRC_SRSR_JTAG_RST_B_MASK})
	{
		boot(POWER_ON);
		messageLogStartDone();
		print("old\n");
		boot(srsr);
		CHECK(text(MESSAGE_PART_PREVIOUS).empty() && !range(MESSAGE_PART_PREVIOUS).truncated, "SRSR 0x%x: voriger Lauf nicht leer", srsr);
		messageLogStartDone();
		print("new\n");
		CHECK(text(MESSAGE_PART_LATER) == "new\n", "SRSR 0x%x: Ring nicht neu begonnen", srsr);
	}
	for (int i = 0; i < 1000; i++)
	{
		ringRandom();
		boot(SOFTWARE);
		CHECK(text(MESSAGE_PART_PREVIOUS).empty(), "Zufallsinhalt gilt als voriger Lauf");
	}
	for (uint32_t bit = 0; bit < 96U; bit++)			// jedes Bit der Verwaltung
	{
		boot(POWER_ON);
		messageLogStartDone();
		print("old\n");
		((volatile uint32_t*)&s_ring)[bit / 32U] = ((volatile uint32_t*)&s_ring)[bit / 32U] ^ (1U << (bit % 32U));

		// im selben Lauf: nichts mehr ablegen, nichts lesen, die UART läuft weiter
		std::vector<uint8_t> before((const uint8_t*)&s_ring, (const uint8_t*)&s_ring + sizeof(s_ring));
		uart.clear();
		print("more\n");
		CHECK((memcmp(before.data(), (const void*)&s_ring, sizeof(s_ring)) == 0) && (uart == "more\n"), "Bit %u: Ring trotzdem beschrieben", bit);
		CHECK(text(MESSAGE_PART_LATER).empty(), "Bit %u: beschädigter Ring lesbar", bit);

		boot(SOFTWARE);
		CHECK(text(MESSAGE_PART_PREVIOUS).empty(), "Bit %u: beschädigter Ring gilt", bit);
	}

	// Füllstand des Startteils beschädigt: weiter in den Ring, nie hinter den Puffer (unter Linux mit Speicherprüfung)
	boot(POWER_ON);
	s_startLength = 0xFFFFFFF0U;
	print("text\n");
	CHECK((s_startLength == 0xFFFFFFF0U) && (text(MESSAGE_PART_LATER) == "text\n"), "Startteil trotz falschem Füllstand beschrieben");
	uint8_t byte;
	CHECK((range(MESSAGE_PART_START).end == 16384U) && (messageLogCopy(MESSAGE_PART_START, 16384U, &byte, 1U) == 0U), "Startteil hinter dem Puffer lesbar");

	// Reset mitten im Schreiben: Die Prüfsumme gilt schon beim ersten Byte nicht mehr. Der Text ist hier die Prüfsumme selbst.
	boot(POWER_ON);
	messageLogStartDone();
	print("old\n");
	const uint32_t valid = s_ring.check;
	uint32_t during = valid;
	firmwareWrite(1, (char*)&s_ring.check, 4);
	CHECK((messageLogCopy(MESSAGE_PART_LATER, 4U, (uint8_t*)&during, 4U) == 4U) && (during != valid), "Ring beim Schreiben noch gültig");
	CHECK(range(MESSAGE_PART_LATER).end == 8U, "Ring danach nicht gültig");
}

// ---------------------------------------------------------------- A3
static void interrupt_schreibt_nicht()
{
	boot(POWER_ON);
	print("a\n");
	for (uint32_t exception : {3U, 15U, 16U, 116U})		// HardFault, SysTick, Interrupts der Peripherie
	{
		fakeIpsr = exception;
		uart.clear();
		print("interrupt\n");
		CHECK(uart == "interrupt\n", "UART im Interrupt: %s", uart.c_str());
	}
	fakeIpsr = 0U;
	CHECK(text(MESSAGE_PART_START) == "a\n", "Startteil im Interrupt beschrieben");
	messageLogStartDone();
	fakeIpsr = 16U;
	print("interrupt\n");
	fakeIpsr = 0U;
	CHECK(text(MESSAGE_PART_LATER).empty(), "Ring im Interrupt beschrieben");

	// erst ablegen, dann die langsame UART: ein Reset während des Sendens verliert die Meldung nicht
	static size_t storedAtUart;
	onUart = [] { storedAtUart = range(MESSAGE_PART_LATER).end; };
	print("12345");
	onUart = nullptr;
	CHECK(storedAtUart == 5U, "beim Senden erst %u Byte abgelegt", (unsigned)storedAtUart);

	// Rückgabewerte wie das Original
	char c[] = "x\n";
	uart.clear();
	CHECK((firmwareWrite(0, c, 2) == -1) && (firmwareWrite(3, c, 2) == -1) && (firmwareWrite(1, nullptr, 2) == -1), "falsche Datei angenommen");
	CHECK((firmwareWrite(1, c, 0) == 0) && uart.empty() && (range(MESSAGE_PART_LATER).end == 5U), "leere oder falsche Ausgabe abgelegt");
	CHECK((firmwareWrite(2, c, 2) == 2) && (uart == "x\n") && (text(MESSAGE_PART_LATER) == "12345x\n"), "stderr fehlt");
}

// ---------------------------------------------------------------- A4
static messageReply_t head(const Sent& s) { messageReply_t r; memset(&r, 0, sizeof(r)); if (s.data.size() >= sizeof(r)) memcpy(&r, s.data.data(), sizeof(r)); return r; }

static std::string fetch(uint32_t part)					// ganzer Teil über das Netz
{
	std::string all;
	uint32_t at = 0U, end = 0U;
	do
	{
		if (answers(request(part, at)) != 1U) { CHECK(false, "Teil %u, Stelle %u: %u Antworten", part, at, (unsigned)sent.size()); return ""; }
		const messageReply_t r = head(sent[0]);
		const size_t length = sent[0].data.size() - sizeof(r);
		CHECK((r.magic == MESSAGE_REPLY_MAGIC) && (r.part == part) && (r.bootId == fakeLink::BOOT_ID), "Kopf falsch");
		CHECK((sent[0].ip == PC_IP) && (sent[0].port == PC_PORT), "Antwort an den falschen Absender");
		CHECK((sent[0].data.size() <= 24U + 1024U) && (length == ((r.end - r.offset < 1024U) ? r.end - r.offset : 1024U)), "Länge %u", (unsigned)length);
		CHECK(r.offset == (at < r.oldest ? r.oldest : at), "Stelle %u statt %u", r.offset, at);
		all += sent[0].data.substr(sizeof(r));
		const uint32_t next = r.offset + (uint32_t)length;
		end = r.end;
		if ((next < end) && (next <= at)) { CHECK(false, "Teil %u, Stelle %u: kein Fortschritt", part, at); return all; }
		at = next;
	}
	while (at < end);
	return all;
}

static void antwort_ohne_verbindung()
{
	server();
	CHECK((pcbs.size() == 1U) && (pcbs[0]->local_port == 27183) && (pcbs[0]->local_ip.addr == 0x0A0A0A0AU) && (serverPrints == 0), "Port 27183 fehlt");

	boot(POWER_ON);
	messageLogStartDone();
	print("previous\n");
	boot(SOFTWARE);
	const std::string start = lines(5000), later = lines(6000);
	print(start);
	messageLogStartDone();
	print(later);
	for (int state : {BOARD_WAITING, BOARD_LOCKED})
	{
		makeBoard(state);
		CHECK(fetch(MESSAGE_PART_START) == start, "Zustand %d: Startteil", state);
		CHECK(fetch(MESSAGE_PART_LATER) == later.substr(6000 - 2048), "Zustand %d: Ring", state);
		CHECK(fetch(MESSAGE_PART_PREVIOUS) == "previous\n", "Zustand %d: voriger Lauf", state);
		CHECK((answers(request(MESSAGE_PART_START, 5000)) == 1U) && (sent[0].data.size() == 24U), "Zustand %d: am Ende", state);
		CHECK(fakeLink::boardNow().boardState == state, "Zustand %d durch den Abruf verändert", state);
	}

	// Kennzeichen
	print("x");
	CHECK((answers(request(MESSAGE_PART_START, 0)) == 1U) && (head(sent[0]).flags == 0U), "Kennzeichen ohne Überlauf");
	boot(POWER_ON);
	print(lines(17000));
	CHECK((answers(request(MESSAGE_PART_START, 16000)) == 1U) && (head(sent[0]).flags == 1U) && (head(sent[0]).end == 16384U), "Überlauf fehlt im Kopf");

	// fertige Pakete, dieselben in test_board_meldungen.py
	boot(POWER_ON);
	print("hello\n");
	const std::string example("\x52\x4d\x4c\x51\x01\x00\x02\x00\x04\x03\x02\x01", 12);
	CHECK(request(MESSAGE_PART_LATER, 0x01020304U) == example, "Format der Anfrage");
	const std::string reply("\x52\x4d\x4c\x41\x01\x00\x00\x00\x01\x1d\x07\xb0\x00\x00\x00\x00\x00\x00\x00\x00\x06\x00\x00\x00hello\n", 30);
	CHECK((answers(request(MESSAGE_PART_START, 0)) == 1U) && (sent[0].data == reply), "Format der Antwort");
	CHECK(serverPrints == 0, "printf beim Abruf");

	// kein Platz oder Port belegt: eine Meldung, kein halb eingerichteter Port
	for (bool* failure : {&noPcb, &bindFails})
	{
		server();
		udp_remove(pcbs[0]);
		*failure = true;
		messageServerInit();
		CHECK(pcbs.empty() && (serverPrints == 1), "Fehler beim Einrichten: %u Ports, %d Meldungen", (unsigned)pcbs.size(), serverPrints);
	}
	server();
}

static void keine_antwort_bei_freigabe()
{
	server();
	boot(POWER_ON);
	print("text\n");
	for (int state : {BOARD_READY, BOARD_RELEASED})
	{
		makeBoard(state);
		for (uint32_t part : {1U, 2U, 3U}) CHECK(answers(request(part, 0)) == 0U, "Zustand %d, Teil %u beantwortet", state, part);
	}
	makeBoard(BOARD_WAITING);
	comms->setStepDmaStopped(false);					// Freigabe vorbei, der Schritt-DMA läuft aus
	CHECK(answers(request(1, 0)) == 0U, "Antwort bei laufendem Schritt-DMA");
	comms->setStepDmaStopped(true);
	CHECK(answers(request(1, 0)) == 1U, "danach keine Antwort");

	// der Schritt-DMA lässt sich nicht anhalten (ST_RESET): gesperrt, obwohl er noch läuft, die Meldung dazu bleibt lesbar
	makeBoard(BOARD_RELEASED);
	comms->setStepDmaStopped(false);
	CHECK(fakeLink::deliver(fakeLink::makeWrite(false)) && (answers(request(1, 0)) == 0U), "Antwort vor der Sperre");
	comms->lock(LOCK_DMA_RUNNING);
	CHECK((fakeLink::boardNow().boardState == BOARD_LOCKED) && (fakeLink::boardNow().lockReason == LOCK_DMA_RUNNING), "nicht gesperrt");
	CHECK(fetch(MESSAGE_PART_START) == "text\n", "gesperrt mit laufendem Schritt-DMA: keine Antwort");
	CHECK(fakeLink::boardNow().lockReason == LOCK_DMA_RUNNING, "Sperre durch den Abruf verändert");

	RemoraComms* const running = comms;
	comms = nullptr;
	CHECK(answers(request(1, 0)) == 0U, "Antwort ohne RemoraComms");
	comms = running;
}

static void keine_antwort_beim_upload()
{
	server();
	boot(POWER_ON);
	print("text\n");
	for (int state : {BOARD_WAITING, BOARD_LOCKED})
	{
		makeBoard(state);
		configUploadActive = true;
		CHECK(answers(request(1, 0)) == 0U, "Zustand %d: Antwort beim Upload", state);
		CHECK(configUploadActive, "Upload verändert");
		configUploadActive = false;
		CHECK(answers(request(1, 0)) == 1U, "Zustand %d: danach keine Antwort", state);
	}
}

// ---------------------------------------------------------------- A5
static void muell_ohne_wirkung()
{
	server();
	boot(POWER_ON);
	print("text\n");
	const std::string good = request(1, 0);
	std::vector<std::string> bad = {"", good.substr(0, 11), good + '\0', std::string(12, '\0'), std::string(64, 'd'), std::string(1472, '\xFF'),
									request(0, 0), request(4, 0), request(0xFFFF, 0), request(1, 6), request(1, 0xFFFFFFFFU), request(2, 1), request(3, 1)};
	for (size_t i = 0; i < 6U; i++)						// jedes Byte von Kennung und Version
	{
		bad.push_back(good);
		bad.back()[i] = (char)(bad.back()[i] ^ 0x10);
	}
	for (int i = 0; i < 2000; i++)
	{
		std::string p(rng() % 40U, '\0');
		for (char& c : p) c = (char)rng();
		bad.push_back(p);
	}

	for (int state : {BOARD_WAITING, BOARD_READY, BOARD_RELEASED, BOARD_LOCKED})
	{
		makeBoard(state);
		uint8_t rxBefore[sizeof(rxData.rxBuffer)];
		for (size_t i = 0; i < sizeof(rxBefore); i++) rxBefore[i] = rxData.rxBuffer[i];
		const txData_t before = fakeLink::boardNow();
		const std::string startBefore = text(MESSAGE_PART_START);

		for (const std::string& p : bad) CHECK(answers(p) == 0U, "Zustand %d: Antwort auf %u Byte Müll", state, (unsigned)p.size());

		// verkettet: zusammen 12 Byte, oder der erste Teil schon vollständig
		for (size_t first : {4U, 11U, 12U})
		{
			pbuf* a = newPbuf(good.substr(0, first));
			a->next = newPbuf(first < 12U ? good.substr(first) : "x");
			a->tot_len = (u16_t)(a->len + a->next->len);
			sent.clear();
			deliver(a);
			CHECK(sent.empty(), "Antwort auf verkettete pbufs, erster Teil %u Byte", (unsigned)first);
		}
		noMemory = true;
		CHECK(answers(good) == 0U, "Antwort ohne Speicher");
		noMemory = false;
		sent.clear();
		deliver(nullptr);
		CHECK(sent.empty(), "Antwort ohne Paket");

		const txData_t after = fakeLink::boardNow();
		CHECK(memcmp(before.txBuffer, after.txBuffer, sizeof(before.txBuffer)) == 0, "Zustand %d: Freigabe verändert", state);
		bool same = true;
		for (size_t i = 0; i < sizeof(rxBefore); i++) same = same && (rxBefore[i] == rxData.rxBuffer[i]);
		CHECK(same, "Zustand %d: rxData verändert", state);
		CHECK(!configUploadActive && (serverPrints == 0) && (text(MESSAGE_PART_START) == startBefore), "Zustand %d: Upload oder Meldungen verändert", state);

		if ((state == BOARD_READY) || (state == BOARD_RELEASED))	// Absenderbindung (B-11)
		{
			const commsSender_t other = {PC_IP, PC_PORT};
			CHECK(!fakeLink::deliver(fakeLink::makeWrite(true), other), "WRITE des Abrufers angenommen");
			CHECK(fakeLink::deliver(fakeLink::makeWrite(true)), "WRITE von LinuxCNC abgelehnt");
		}
	}
	CHECK(livePbufs == 0, "%d pbufs verloren", livePbufs);
}

int main(void)
{
	startteil_bleibt();
	startteil_voll();
	voriger_lauf();
	kaltstart_leer();
	interrupt_schreibt_nicht();
	antwort_ohne_verbindung();
	keine_antwort_bei_freigabe();
	keine_antwort_beim_upload();
	muell_ohne_wirkung();
	return result();
}
