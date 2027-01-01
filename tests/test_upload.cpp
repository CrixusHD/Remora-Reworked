// Upload (tftpserver.cpp), UDP-Pakete von LinuxCNC (ethernet.cpp) und die Sperre in RemoraComms: B-5, B-6, B-14, A-13.
// Echt sind diese Quellen, dazu DigitalPin, pruThread und watchdog.cpp. Nachgebildet sind lwIP, das Flash und
// checkJson()/moveJson() aus remora-rt1052.cpp; main() läuft am PC nicht.
#include "../Remora-RT1052-cpp/source/ethernet.cpp"
#include "../Remora-RT1052-cpp/source/linkMonitor.cpp"
#define __IO volatile						// fake_mcu.h hebt das Makro aus dem Geräte-Header auf
#include "../Remora-RT1052-cpp/source/tftpserver.cpp"
#undef __IO
#include "fakes/watchdog_rig.h"
#include "fakes/link.h"
#include "modules/digitalPin/digitalPin.h"
#include <vector>

#define MS (FAKE_CPU_HZ / 1000U)

// ---------------------------------------------------------------- was die Firmware in anderen Dateien anlegt
bool hasBaseThread, hasServoThread = true, hasDMAthread, hasQDC, DMAthreadRunning;
volatile bool configUploadActive, configUploadAbort, newJson;
volatile uint32_t configUploadLastActivity;
Module* qdc[MAX_INST_QDC_MOD];
Module* MPG = nullptr;
mpgData_t mpgData;

static int checked, moved, jsonOk = 1;
static bool storeOk = true;
static int acksAtMove;

// ---------------------------------------------------------------- lwIP
struct Sent { int port; std::vector<uint8_t> data; uint32_t toIp; int toPort; };
static std::vector<Sent> sent;
static std::vector<udp_pcb*> pcbs;
const ip_addr_t ip_addr_any = {0};

struct udp_pcb* udp_new(void) { udp_pcb* p = new udp_pcb(); pcbs.push_back(p); return p; }
void udp_remove(udp_pcb* p) { for (size_t i = 0; i < pcbs.size(); i++) if (pcbs[i] == p) pcbs.erase(pcbs.begin() + i); }
void udp_disconnect(udp_pcb*) {}
static std::vector<uint32_t> boundTo;		// Adressen der UDP-Ports
err_t udp_bind(udp_pcb* p, const ip_addr_t* ip, u16_t port) { static u16_t next = 50000; boundTo.push_back(ip->addr); p->local_port = port ? port : next++; return ERR_OK; }
void udp_recv(udp_pcb* p, udp_recv_fn fn, void* arg) { p->recv = fn; p->recv_arg = arg; }
err_t udp_sendto(udp_pcb* p, pbuf* b, const ip_addr_t* to, u16_t toPort)
{
	const uint8_t* d = (const uint8_t*)b->payload;
	sent.push_back({p->local_port, std::vector<uint8_t>(d, d + b->tot_len), to->addr, toPort});
	return ERR_OK;
}
pbuf* pbuf_alloc(pbuf_layer, u16_t len, pbuf_type)
{
	pbuf* b = (pbuf*)calloc(1, sizeof(pbuf) + len);
	b->payload = b + 1;
	b->len = b->tot_len = len;
	return b;
}
u8_t pbuf_free(pbuf* b) { free(b); return 1; }
static u16_t copyLimit = 0xFFFF;		// mehr kopiert lwIP je Aufruf nicht (beschädigte Kette)
u16_t pbuf_copy_partial(const pbuf* b, void* to, u16_t len, u16_t offset)
{
	if (offset >= b->tot_len) return 0;
	if (len > copyLimit) len = copyLimit;
	const u16_t n = (u16_t)((b->tot_len - offset < len) ? (b->tot_len - offset) : len);
	memcpy(to, (const uint8_t*)b->payload + offset, n);
	return n;
}
void* mem_malloc(mem_size_t n) { return calloc(1, n); }
void mem_free(void* p) { free(p); }
bool restartPhy(void) { return false; }
void restartPhyOk(void) {}
u32_t sys_now(void) { return (u32_t)(fakeCycles / MS); }
void sys_check_timeouts(void) {}
void sys_assert(const char*) { abort(); }
void sys_check_core_locking(void) {}
void lwip_init(void) {}
struct netif* netif_add(struct netif* n, const ip4_addr_t*, const ip4_addr_t*, const ip4_addr_t*, void*, netif_init_fn, netif_input_fn) { return n; }
void netif_set_default(struct netif*) {}
void netif_set_up(struct netif*) {}
err_t ethernet_input(struct pbuf*, struct netif*) { return ERR_OK; }

// ein UDP-Paket vom PC an einen Port des Boards; false = dort hört niemand
constexpr uint32_t PC_IP = 0x0B0A0A0A;
static uint32_t clientIp = PC_IP;
static u16_t clientPort = 27181;			// die HAL-Komponente sendet immer von diesem Port
static bool deliver(int port, const std::vector<uint8_t>& data)
{
	for (udp_pcb* p : pcbs)
	{
		if (p->local_port != port) continue;
		pbuf* b = pbuf_alloc(PBUF_TRANSPORT, (u16_t)data.size(), PBUF_RAM);
		memcpy(b->payload, data.data(), data.size());
		ip_addr_t from = {clientIp};
		p->recv(p->recv_arg, p, b, &from, clientPort);
		return true;
	}
	return false;
}

// ---------------------------------------------------------------- Servo-Thread und Zeit
static bool servoRuns;					// der Interrupt kommt
static uint32_t servoPeriodMs = 1;
static void passMs(uint32_t ms)
{
	static uint32_t t = 0;
	while (ms-- > 0)
	{
		fakeAdvance(MS);
		fakeRtwdog.poll();
		if (servoRuns && (++t % servoPeriodMs == 0)) servoThread->run();
	}
}
void SDK_DelayAtLeastUs(uint32_t us, uint32_t) { static uint32_t sum = 0; for (sum += us; sum >= 1000U; sum -= 1000U) passMs(1); }

// ---------------------------------------------------------------- Flash
static int erases, programs;
static status_t eraseResult = kStatus_Success;
static bool outputsOffAtErase;
static bool outputsOff() { return ((GPIO1->DR >> 3) & 1U) == 0U && ((GPIO1->DR >> 4) & 1U) == 1U; }	// P1_04 ist invertiert
static void flashBusy(uint32_t ms) { fakeAdvance(ms * MS); fakeRtwdog.poll(); }						// Interrupts gesperrt
void flexspi_nor_flash_init(FLEXSPI_Type*) {}
status_t flexspi_nor_enable_quad_mode(FLEXSPI_Type*) { flashBusy(15); return kStatus_Success; }
status_t flexspi_nor_flash_erase_sector(FLEXSPI_Type*, uint32_t)
{
	if (erases++ == 0) outputsOffAtErase = outputsOff();
	flashBusy(400);						// längste Löschzeit laut flexspi_nor_flash_ops.c
	return eraseResult;
}
status_t flexspi_nor_flash_page_program(FLEXSPI_Type*, uint32_t, const uint32_t*) { programs++; flashBusy(3); return kStatus_Success; }

int8_t checkJson() { checked++; newJson = false; return (int8_t)(jsonOk ? 1 : -1); }
bool moveJson()
{
	moved++;
	acksAtMove = (int)sent.size();
	for (int i = 0; i < 2; i++) { watchdogRefresh(); flashBusy(400); }
	return storeOk;
}

// ---------------------------------------------------------------- Aufbau und Pakete
static std::vector<uint8_t> bytes(uint32_t header, size_t len, uint8_t fill = 0)
{
	std::vector<uint8_t> p(len, fill);
	memcpy(p.data(), &header, 4);
	return p;
}
// Pakete der HAL-Komponente: READ, WRITE mit den Nummern aus der letzten Antwort, Freigabe in drei Schritten
static txData_t linuxcncRead(std::vector<uint8_t> request = {'d', 'a', 'e', 'r', 7, PROTO_VERSION})
{
	txData_t d;
	memset(d.txBuffer, 0, sizeof(d.txBuffer));
	deliver(27181, request);
	CHECK(!sent.empty() && (sent.back().data.size() == BUFFER_SIZE), "keine Antwort auf READ");
	if (!sent.empty() && (sent.back().data.size() == BUFFER_SIZE)) memcpy(d.txBuffer, sent.back().data.data(), BUFFER_SIZE);
	return d;
}
static rxData_t sendWrite(const rxData_t& w, size_t len = BUFFER_SIZE)
{
	std::vector<uint8_t> p(len, 0);
	memcpy(p.data(), w.rxBuffer, len < BUFFER_SIZE ? len : BUFFER_SIZE);
	deliver(27181, p);
	return w;
}
static rxData_t linuxcncWrite() { const txData_t d = linuxcncRead(); return sendWrite(fakeLink::makeWrite(d.boardState != BOARD_WAITING, d)); }
static void connect() { for (int i = 0; i < 3; i++) { linuxcncWrite(); passMs(1); } }
static uint32_t lastHeader() { uint32_t h = 0; if (!sent.empty()) memcpy(&h, sent.back().data.data(), 4); return h; }
static void wrq() { deliver(69, {0, TFTP_WRQ, 'c', 0, 'o', 0}); }
static void data(int port, int block, size_t len) { std::vector<uint8_t> p(len + 4, 0x55); p[0] = 0; p[1] = TFTP_DATA; p[2] = 0; p[3] = (uint8_t)block; deliver(port, p); }
static int opcode() { return sent.empty() ? -1 : sent.back().data[1]; }
static void clientError(int port) { deliver(port, {0, TFTP_ERROR, 0, 0, 'x', 0}); }

static void boot(bool startServo = true)
{
	freshWatchdog();
	pcbs.clear(); sent.clear();
	configUploadActive = configUploadAbort = newJson = false;
	erases = programs = checked = moved = 0;
	jsonOk = 1; storeOk = true; eraseResult = kStatus_Success; outputsOffAtErase = false;
	servoPeriodMs = 1; servo_freq = 1000;
	s_uploadPcb = nullptr; s_uploadArgs = nullptr;
	for (Module*& q : qdc) q = nullptr;
	hasQDC = false;
	for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++) rxData.rxBuffer[i] = 0;

	comms = new RemoraComms();
	servoThread = new pruThread(GPT2, GPT2_IRQn, servo_freq);
	servoThread->registerModule(comms);						// Reihenfolge wie in loadModules()
	servoThread->registerModule(new SafetyWatchdog());
	servoThread->registerModule(new DigitalPin(rxData.outputs, 1, "P1_03", 0, false, NONE));
	servoThread->registerModule(new DigitalPin(rxData.outputs, 1, "P1_04", 0, true, NONE));
	udpServer_init();
	IAP_tftpd_init();
	servoRuns = startServo;
	if (startServo) { passMs(1); CHECK(watchdogStart(WATCHDOG_TIMEOUT_MS), "Watchdog startet nicht"); fakeLink::startBoard(); passMs(3); }
	fakeLink::command.outputs = 0xFFFFFFFFU;
	fakeLink::command.jointEnable = 0xFFU;
}

// Hauptschleife während des Uploads, wie in main(): Watchdog füttern, dann das Ende des Wartefensters
static void mainLoop(uint32_t ms)
{
	while (ms-- > 0)
	{
		passMs(1);
		if (!configUploadActive) continue;
		watchdogRefresh();
		IAP_tftp_poll();
	}
}

static void noReset(const char* name) { fakeRtwdog.poll(); CHECK(!fakeRtwdog.fired, "%s: Watchdog löst aus", name); }

// ---------------------------------------------------------------- Tests
static void goodUpload()
{
	boot();
	wrq();
	CHECK(opcode() == TFTP_ACK && configUploadActive && (erases == 2), "Upload nicht angenommen");
	const int port = sent.back().port;
	data(port, 1, 512);
	CHECK(opcode() == TFTP_ACK && (sent.back().data[3] == 1) && !newJson && (checked == 0), "Block 1");
	const size_t before = sent.size();
	data(port, 1, 512);						// ACK verloren, der Client wiederholt
	CHECK((sent.size() == before + 1) && (programs == 2), "wiederholter Block wird noch einmal geschrieben");
	data(port, 2, 100);
	CHECK((checked == 1) && (moved == 1) && (acksAtMove == (int)before + 1), "letzter ACK vor dem Speichern");
	CHECK(opcode() == TFTP_ACK && (sent.back().data[3] == 2) && !newJson && !configUploadAbort, "letzter ACK fehlt oder sofortiger Neustart");
	const size_t end = sent.size();
	data(port, 2, 100);
	CHECK((sent.size() == end + 1) && (opcode() == TFTP_ACK) && (sent.back().data[3] == 2), "Wiederholung nicht genau einmal bestätigt");
	CHECK((moved == 1) && (checked == 1), "nach dem Ende noch einmal gespeichert");
	mainLoop(3500);
	CHECK(newJson && !configUploadAbort, "Abschluss fehlt");
	data(port, 2, 100);
	CHECK((sent.size() == end + 1) && (moved == 1), "Antwort nach dem Wartefenster");
	noReset("Upload");
	CHECK(watchdogIsRunning(), "Upload ohne Watchdog");

	// Dateilänge ein Vielfaches von 512: der leere Block beendet sie
	boot();
	wrq();
	const int port2 = sent.back().port;
	data(port2, 1, 512);
	data(port2, 2, 0);
	CHECK((moved == 1) && (programs == 2) && (opcode() == TFTP_ACK) && (sent.back().data[3] == 2), "leerer letzter Block");
	mainLoop(3500);
	CHECK(newJson, "leerer letzter Block: Abschluss fehlt");
}

// D-9: Das letzte ACK geht verloren. Der Client (tftpy) wiederholt den Block nach je 3 s
static int storedUpload()					// ein Block, gespeichert und bestätigt; Port der Verbindung
{
	boot();
	wrq();
	const int port = sent.back().port;
	data(port, 1, 100);
	CHECK((opcode() == TFTP_ACK) && (sent.back().data[3] == 1) && (moved == 1), "Voraussetzung: gespeichert und bestätigt");
	CHECK(!newJson, "Neustart sofort nach dem letzten ACK");
	return port;
}
static void lostLastAck()
{
	const int port = storedUpload();
	const int erased = erases, written = programs;
	for (int repeat = 1; repeat <= 2; repeat++)		// nach 3 s und nach 6 s
	{
		mainLoop(3000);
		const size_t before = sent.size();
		data(port, 1, 100);
		CHECK((sent.size() == before + 1) && (opcode() == TFTP_ACK) && (sent.back().data[2] == 0) && (sent.back().data[3] == 1) &&
			  (sent.back().port == port), "Wiederholung %d: kein ACK", repeat);
		CHECK((sent.back().toIp == clientIp) && (sent.back().toPort == clientPort), "Wiederholung %d: ACK geht nicht an den Client", repeat);
		CHECK((checked == 1) && (moved == 1) && (erases == erased) && (programs == written), "Wiederholung %d: noch einmal geprüft oder geschrieben", repeat);
		CHECK(!newJson && !configUploadAbort, "Wiederholung %d: Neustart, bevor das ACK ankommt", repeat);
	}
	mainLoop(3499);
	CHECK(!newJson, "zweite Wiederholung verlängert nicht");
	mainLoop(1);
	CHECK(newJson && !configUploadAbort, "kein Neustart nach der Wiederholung");
	noReset("Wartefenster");
}

static void waitEnds()
{
	int port = storedUpload();
	mainLoop(3499);
	CHECK(!newJson, "Wartefenster zu kurz");
	mainLoop(1);
	CHECK(newJson && !configUploadAbort, "ohne Wiederholung kein Neustart nach 3,5 s");
	CHECK(!deliver(port, {0, TFTP_DATA, 0, 1}), "Verbindung noch offen");

	// Dauerwiederholung: spätestens 10 s nach dem Speichern
	for (uint32_t every : {1U, 1000U, 3000U})
	{
		port = storedUpload();
		for (uint32_t ms = 1; ms < 10000U; ms++)
		{
			mainLoop(1);
			if (ms % every == 0) data(port, 1, 100);
		}
		CHECK(!newJson, "alle %u ms: Neustart vor 10 s", (unsigned)every);
		// das Zeitlimit in main() würde sonst zuerst greifen und den Upload als abgebrochen melden
		CHECK((uint32_t)(sys_now() - configUploadLastActivity) <= 3500U, "alle %u ms: Zeitlimit ohne Paket läuft", (unsigned)every);
		mainLoop(1);
		CHECK(newJson && !configUploadAbort && (moved == 1), "alle %u ms: kein Neustart nach 10 s", (unsigned)every);
		noReset("Dauerwiederholung");
	}
}

static void clientErrorAfterStore()
{
	int port = storedUpload();
	mainLoop(100);
	clientError(port);
	CHECK(!configUploadAbort, "Fehler nach dem Speichern gilt als Abbruch");
	mainLoop(3500);
	CHECK(newJson && !configUploadAbort && (moved == 1), "Fehler nach dem Speichern: gilt nicht als gespeichert");

	// vor dem letzten Block: Abbruch, auch später nicht gespeichert
	boot();
	wrq();
	port = sent.back().port;
	data(port, 1, 512);
	clientError(port);
	CHECK(configUploadAbort && !newJson, "Fehler vor dem Speichern: kein Abbruch");
	mainLoop(10000);
	CHECK(configUploadAbort && !newJson && (moved == 0), "Fehler vor dem Speichern: gilt als gespeichert");
}

static void foreignDuringWait()
{
	const int port = storedUpload();
	mainLoop(3000);
	const struct { uint32_t ip; u16_t port; } others[] = {{PC_IP + 0x01000000U, 27181}, {PC_IP, 40001}};
	for (const auto& other : others)
	{
		clientIp = other.ip; clientPort = other.port;
		size_t before = sent.size();
		data(port, 1, 100);
		CHECK((sent.size() == before + 1) && (opcode() == TFTP_ERROR), "Fremder bekommt das letzte ACK");
		clientError(port);
		before = sent.size();
		wrq();
		CHECK((sent.size() == before + 1) && (opcode() == TFTP_ERROR), "zweiter Upload im Wartefenster angenommen");
		clientIp = PC_IP; clientPort = 27181;
	}
	const size_t before = sent.size();
	for (int block : {0, 2, 3}) data(port, block, 100);
	deliver(port, {0, TFTP_DATA, 0});						// zu kurz
	deliver(port, {0, TFTP_ACK, 0, 1});
	wrq();
	CHECK(sent.size() == before, "Antwort auf einen falschen Block");
	CHECK(!newJson && !configUploadAbort && (moved == 1) && (checked == 1) && (erases == 2), "falsche Pakete wirken");
	mainLoop(499);
	CHECK(!newJson, "Wartefenster verkürzt");
	mainLoop(1);
	CHECK(newJson && !configUploadAbort, "falsche Pakete verlängern das Wartefenster");
}

// B-5: Fehler nach dem letzten Block kommt beim Client als TFTP-ERROR an, kein ACK
static void badUpload()
{
	for (int store = 0; store < 2; store++)
	{
		boot();
		storeOk = !store;
		jsonOk = store;
		wrq();
		data(sent.back().port, 1, 300);
		CHECK(opcode() == TFTP_ERROR, "Fall %d: Opcode %d statt ERROR", store, opcode());
		CHECK(!newJson && configUploadAbort && (moved == store), "Fall %d: gilt als gespeichert", store);
		for (const Sent& s : sent) CHECK(!(s.data[1] == TFTP_ACK && s.data[3] == 1), "Fall %d: letzter Block bestätigt", store);
		noReset("Fehler");
	}
}

// B-6
static void outputsDuringUpload()
{
	// LinuxCNC verbunden: abgelehnt
	boot();
	connect();
	CHECK(comms->getStatus() && !outputsOff(), "Voraussetzung: Ausgänge an");
	wrq();
	CHECK(opcode() == TFTP_ERROR && !configUploadActive && (erases == 0) && comms->getStatus(), "Upload trotz Verbindung");

	// Nullkommando und WRQ in derselben Verarbeitung: der Status ist noch aus, die Freigabe steht bevor
	boot();
	linuxcncWrite();
	CHECK(!comms->getStatus() && (linuxcncRead().boardState == BOARD_READY), "Voraussetzung: bereit, Status noch aus");
	wrq();
	CHECK(opcode() == TFTP_ERROR && !configUploadActive && (erases == 0) && !comms->isLocked(), "Upload trotz Zustand 2");

	// Freigabe zu Ende, der DMA-Stepgen spielt noch die letzten Schritte aus
	boot();
	connect();
	comms->setStepDmaStopped(false);
	passMs(20);
	CHECK(!comms->getStatus(), "Voraussetzung: getrennt");
	wrq();
	CHECK(opcode() == TFTP_ERROR && !configUploadActive && (erases == 0), "Upload in der Auslaufphase");
	comms->setStepDmaStopped(true);
	wrq();
	CHECK(opcode() == TFTP_ACK && configUploadActive, "Upload nach der Auslaufphase nicht möglich");

	// Ausgänge stehen beim WRQ noch an, bei schnellem und langsamem Servo-Takt: vor dem Löschen sind sie aus
	for (uint32_t period : {1U, 4U})
	{
		boot();
		servoPeriodMs = period; servo_freq = 1000 / period;
		GPIO1->DR_SET = 1U << 3; GPIO1->DR_CLEAR = 1U << 4;
		CHECK(!outputsOff(), "Voraussetzung: Ausgänge an");
		wrq();
		CHECK((erases == 2) && outputsOffAtErase, "Periode %u ms: Ausgänge beim Löschen noch an", (unsigned)period);
		noReset("Ausgänge abschalten");

		// LinuxCNC startet mitten im Upload
		linuxcncWrite();
		CHECK(lastHeader() == PRU_ESTOP, "WRITE beim Upload: Antwort 0x%x", (unsigned)lastHeader());
		const txData_t d = linuxcncRead();
		CHECK((d.header == PRU_ESTOP) && (d.boardState == BOARD_LOCKED) && (d.lockReason == 17), "Upload meldet Grund %d", d.lockReason);
		passMs(5 * period);
		CHECK(!comms->getStatus() && outputsOff(), "Ausgänge gehen beim Upload an");
	}

	// Servo-Thread lief und steht: keine Freigabe zum Löschen, das Board startet neu
	boot();
	servoRuns = false;
	wrq();
	CHECK(opcode() == TFTP_ERROR && configUploadAbort && (erases == 0), "Löschen, obwohl der Servo-Thread steht");

	// Upload beim Booten: der Servo-Thread lief noch nie, darauf wird nicht gewartet
	boot(false);
	wrq();
	CHECK(opcode() == TFTP_ACK && (erases == 2) && !configUploadAbort, "Upload vor dem Start der Threads");
}

// B-14
static void estop()
{
	boot();
	connect();
	CHECK(comms->getStatus() && lastHeader() == PRU_ACKNOWLEDGE, "Voraussetzung: verbunden");
	comms->lock(LOCK_NO_WATCHDOG);
	CHECK(!comms->getStatus() && comms->isLocked(), "Status bleibt nach lock() an");
	passMs(1);
	CHECK(outputsOff(), "Ausgänge bleiben an");

	for (int i = 0; i < 100; i++)			// neue Pakete, Pausen (Verbindungsabbruch), Notaus-Rücksetzen = READ
	{
		const uint8_t seq = sendWrite(fakeLink::makeWrite(i & 1)).seq;
		CHECK((lastHeader() == PRU_ESTOP) && (sent.back().data.size() == ACK_LEN) && (sent.back().data[4] == seq), "Antwort auf WRITE");
		const txData_t d = linuxcncRead();
		CHECK((d.header == PRU_ESTOP) && (d.boardState == BOARD_LOCKED) && (d.lockReason == 16), "Antwort auf READ");
		passMs((i % 10 == 0) ? 20 : 1);
		CHECK(!comms->getStatus() && outputsOff() && (rxData.outputs == 0U), "Durchgang %d: wieder freigegeben", i);
	}
	wrq();
	CHECK(opcode() == TFTP_ACK && (erases == 2), "Upload in der Sperre nicht möglich");

	// Watchdog weder umstellbar noch abschaltbar: er würde mitten im Löschen auslösen
	boot();
	fakeRtwdog.rejectFromConfig = 0;
	fakeRtwdog.configs = 0;
	wrq();
	CHECK(opcode() == TFTP_ERROR && configUploadAbort && (erases == 0), "Löschen mit kurzem Watchdog-Limit");
	passMs(50);
	noReset("Abbruch");
	fakeRtwdog.rejectFromConfig = -1;
}

// WRITEs am Ende von ST_SETUP, vor dem Start der Threads und des Watchdogs (B-14)
static void writeBeforeStart()
{
	boot(false);
	for (bool enable : {false, true, true})
	{
		sendWrite(fakeLink::makeWrite(enable));
		CHECK(lastHeader() == PRU_ESTOP, "WRITE vor dem Start angenommen");
	}
	servoRuns = true;
	passMs(3);
	CHECK(!comms->getStatus() && (linuxcncRead().boardState == BOARD_INVALID), "WRITE vor dem Start gibt frei");
	fakeLink::startBoard();
	passMs(1);
	CHECK(linuxcncRead().boardState == BOARD_WAITING, "WRITE vor dem Start wirkt nach");
	connect();
	CHECK(comms->getStatus(), "danach keine Verbindung möglich");
}

// ---------------------------------------------------------------- Freigabeprotokoll in ethernet.cpp
static void readReply()
{
	boot();
	txData.jointFeedback[1] = 0x12345678;
	comms->setResetCause(RESET_WATCHDOG);
	comms->setLateFills(3);
	const int before = fakeIrqSections;
	txData_t d = linuxcncRead();
	CHECK(fakeIrqSections == before + 1, "Rückmeldung und Zustand aus %d Abschnitten", fakeIrqSections - before);
	CHECK((d.header == PRU_DATA) && (d.seq == 7) && (d.jointFeedback[1] == 0x12345678), "Kopf, seq oder Rückmeldung");
	CHECK((d.txBuffer[51] == 1) && (memcmp(&d.txBuffer[52], &fakeLink::BOOT_ID, 4) == 0) && (d.txBuffer[56] == 0) && (d.txBuffer[57] == 1) &&
		  (d.txBuffer[58] == 0) && (d.txBuffer[59] == 0) && (d.txBuffer[60] == 2) && (d.txBuffer[61] == 3) && (d.txBuffer[62] == 0) &&
		  (d.txBuffer[63] == 0), "Statusfelder liegen falsch");

	// READ ohne Version (HAL-Komponente vor t2) oder mit anderer: PRU_ESTOP, der Inhalt gilt trotzdem
	const std::vector<std::vector<uint8_t>> old = {{'d', 'a', 'e', 'r'}, {'d', 'a', 'e', 'r', 7}, {'d', 'a', 'e', 'r', 7, 0},
												   {'d', 'a', 'e', 'r', 7, PROTO_VERSION + 1}};
	for (const auto& request : old)
	{
		d = linuxcncRead(request);
		CHECK((d.header == PRU_ESTOP) && (d.seq == (request.size() > 4 ? 7 : 0)), "READ mit %d Byte: Kopf 0x%x", (int)request.size(), (unsigned)d.header);
		CHECK((d.protoVersion == 1) && (d.boardState == BOARD_WAITING) && (d.jointFeedback[1] == 0x12345678), "Inhalt fehlt");
	}

	// READ allein hält keine Freigabe
	connect();
	CHECK(comms->getStatus() && (linuxcncRead().boardState == BOARD_RELEASED), "Voraussetzung: frei");
	for (int i = 0; i < 10; i++) { linuxcncRead(); passMs(1); }
	d = linuxcncRead();
	CHECK((d.boardState == BOARD_WAITING) && (d.releaseId == 1) && (d.header == PRU_DATA) && outputsOff(), "READ hält die Freigabe");
}

static void writeReply()
{
	// HAL-Komponente vor t2: alle neuen Bytes 0
	boot();
	std::vector<uint8_t> old = bytes(PRU_WRITE, BUFFER_SIZE, 0xFF);
	for (size_t i = 50; i < BUFFER_SIZE; i++) old[i] = 0;
	for (int i = 0; i < 10; i++)
	{
		deliver(27181, old);
		CHECK((lastHeader() == PRU_ESTOP) && (sent.back().data.size() == ACK_LEN) && (sent.back().data[4] == 0xFF), "alte HAL: Antwort");
		passMs(1);
		CHECK(!comms->getStatus() && outputsOff() && (rxData.outputs == 0U), "alte HAL gibt frei");
	}

	// falsche Länge: abgelehnt, seq kommt zurück, soweit vorhanden
	for (size_t len : {4, 50, 60, 65})
	{
		const rxData_t w = sendWrite(fakeLink::makeWrite(false), len);
		CHECK((lastHeader() == PRU_ESTOP) && (sent.back().data[4] == (len >= 50 ? w.seq : 0)), "Länge %d: Antwort", (int)len);
		CHECK(linuxcncRead().boardState == BOARD_WAITING, "Länge %d wirkt", (int)len);
	}
	rxData_t w = sendWrite(fakeLink::makeWrite(false), WRITE_MIN_LEN);
	CHECK((lastHeader() == PRU_ACKNOWLEDGE) && (sent.back().data[4] == w.seq), "Mindestlänge abgelehnt");

	// unvollständig kopiert: abgelehnt wie ein zu kurzes, auch wenn alle geprüften Felder noch angekommen sind
	boot();
	for (u16_t limit : {4, 50, 60, 61, 63})
	{
		copyLimit = limit;
		sendWrite(fakeLink::makeWrite(false));
		copyLimit = 0xFFFF;
		CHECK((lastHeader() == PRU_ESTOP) && (linuxcncRead().boardState == BOARD_WAITING), "nur %d Byte kopiert: angenommen", limit);
	}
	sendWrite(fakeLink::makeWrite(false));
	CHECK(lastHeader() == PRU_ACKNOWLEDGE, "danach kein Nullkommando möglich");

	// Ausgänge erst mit dem WRITE nach der Freigabe, ENABLE = 0 schaltet sie mit dem nächsten Servo-Takt aus
	linuxcncWrite();
	passMs(1);
	CHECK(comms->getStatus() && outputsOff(), "das freigebende WRITE schaltet Ausgänge ein");
	linuxcncWrite();
	passMs(1);
	CHECK(!outputsOff(), "Ausgänge bleiben aus");
	sendWrite(fakeLink::makeWrite(false));
	CHECK((lastHeader() == PRU_ACKNOWLEDGE) && !comms->getStatus(), "ENABLE = 0 wirkt nicht sofort");
	passMs(1);
	CHECK(outputsOff(), "Ausgänge nach ENABLE = 0 noch an");

	// Zeitlimit genau zwischen dem Empfang und der Prüfung
	connect();
	passMs(COMMS_TIMEOUT_MS);
	CHECK(comms->getStatus(), "Voraussetzung: noch frei");
	w = fakeLink::makeWrite(true);
	fakeBeforeIrqLock = [] { servoThread->run(); };
	sendWrite(w);
	CHECK((lastHeader() == PRU_ESTOP) && !comms->getStatus() && (rxData.outputs == 0U), "WRITE wirkt nach dem Zeitlimit");
	passMs(1);
	CHECK(outputsOff(), "Ausgänge nach dem Zeitlimit an");
}

// B-11, D-5
static void otherSenders()
{
	boundTo.clear();
	boot();
	CHECK((boundTo.size() >= 2) && (boundTo[0] == 0x0A0A0A0AU) && (boundTo[1] == 0x0A0A0A0AU), "UDP-Ports nicht an 10.10.10.10");
	struct Handwheel : Module { int packets = 0; void configure() override { packets++; } } handwheel;
	MPG = &handwheel;

	const struct { uint32_t ip; u16_t port; } others[] = {{PC_IP + 0x01000000U, 27181}, {PC_IP, 40001}};
	for (const auto& other : others)
	{
		auto foreign = [&](bool on) { clientIp = on ? other.ip : PC_IP; clientPort = on ? other.port : 27181; };
		boot();
		connect();
		linuxcncWrite();
		passMs(1);
		CHECK(comms->getStatus() && !outputsOff(), "Voraussetzung: frei, Ausgänge an");

		for (int i = 0; i < 20; i++)
		{
			foreign(true);
			// ein zweites LinuxCNC liest den Stand und benutzt die richtigen Nummern
			const txData_t d = linuxcncRead();
			CHECK((d.header == PRU_DATA) && (d.boardState == BOARD_RELEASED), "fremdes READ: Kopf 0x%x, Zustand %d", (unsigned)d.header, d.boardState);
			sendWrite(fakeLink::makeWrite(i & 1, d));
			CHECK(lastHeader() == PRU_ESTOP, "fremdes WRITE angenommen");
			foreign(false);
			const int before = handwheel.packets;
			clientPort = 27182;						// nvmpg.c, eigener Socket am selben PC
			deliver(27182, bytes(PRU_NVMPG, sizeof(mpgData.payload)));
			clientPort = 27181;
			CHECK(handwheel.packets == before + 1, "Handrad-Anzeige kommt nicht an");
			linuxcncWrite();
			CHECK(lastHeader() == PRU_ACKNOWLEDGE, "WRITE des PC abgelehnt");
			passMs(1);
			CHECK(comms->getStatus() && !outputsOff(), "fremde Pakete stören die Verbindung");
		}

		// fremde Pakete halten die Verbindung nicht am Leben, danach kann der andere verbinden
		foreign(true);
		for (int i = 0; i < 6; i++) { sendWrite(fakeLink::makeWrite(true)); linuxcncRead(); passMs(1); }
		CHECK(!comms->getStatus() && outputsOff(), "fremde Pakete halten die Verbindung am Leben");
		connect();
		CHECK(comms->getStatus(), "nach dem Zeitlimit keine neue Verbindung von anderer Stelle");
		foreign(false);
		passMs(10);

		// Upload vom selben PC von einem anderen Port
		clientPort = 40000;
		wrq();
		CHECK(opcode() == TFTP_ACK, "Upload nach dem Trennen nicht möglich");
		clientPort = 27181;
	}
	MPG = nullptr;
}

// Handrad-Anzeige (27182): welche Pakete ankommen und was danach in mpgData steht
static void mpgCallback()
{
	boot();
	struct Handwheel : Module { int packets = 0; void configure() override { packets++; } } handwheel;
	auto send = [&](uint32_t header, size_t len)			// vorher steht überall 0xAA; true = angenommen
	{
		memset(mpgData.payload, 0xAA, sizeof(mpgData.payload));
		std::vector<uint8_t> p(len < 4 ? 4 : len, 0x55);
		memcpy(p.data(), &header, 4);
		p.resize(len);
		const int before = handwheel.packets;
		const int sections = fakeIrqSections;
		deliver(27182, p);
		const bool ok = handwheel.packets == before + 1;
		CHECK(ok || (handwheel.packets == before), "Kopf 0x%x, %d Byte: configure() mehrfach", (unsigned)header, (int)len);
		CHECK(fakeIrqSections == sections + (ok ? 1 : 0), "Kopf 0x%x, %d Byte: mpgData nicht in einem Abschnitt", (unsigned)header, (int)len);
		for (size_t i = 0; i < sizeof(mpgData.payload); i++)
		{
			const uint8_t want = !ok ? 0xAA : (i < len) ? p[i] : 0;
			CHECK(mpgData.payload[i] == want, "Kopf 0x%x, %d Byte: Byte %d ist 0x%x", (unsigned)header, (int)len, (int)i, mpgData.payload[i]);
		}
		return ok;
	};

	CHECK(!send(PRU_NVMPG, 57), "ohne Handrad-Modul angenommen");
	MPG = &handwheel;
	const size_t answers = sent.size();
	for (size_t len = 0; len <= 70; len++)
	{
		CHECK(send(PRU_NVMPG, len) == ((len >= 4) && (len <= 57)), "%d Byte: falsch entschieden", (int)len);
		CHECK(!send(PRU_WRITE, len), "%d Byte: falscher Kopf angenommen", (int)len);
	}
	for (u16_t limit : {0, 3, 4, 56})
	{
		copyLimit = limit;
		CHECK(!send(PRU_NVMPG, 57), "nur %d Byte kopiert: angenommen", limit);
		copyLimit = 0xFFFF;
	}
	CHECK(sent.size() == answers, "Antwort auf dem Handrad-Port");
	MPG = nullptr;
}

// A-13
struct IndexModule : Module { int off = 0; void disableInterrupt() override { off++; } };
static void indexInterrupts()
{
	boot();
	IndexModule m;
	qdc[1] = &m;
	hasQDC = true;
	wrq();
	CHECK(m.off == 1, "Index-Interrupt von ENC 2 nicht abgeschaltet");
}

int main()
{
	goodUpload();
	lostLastAck();
	waitEnds();
	clientErrorAfterStore();
	foreignDuringWait();
	badUpload();
	outputsDuringUpload();
	estop();
	writeBeforeStart();
	readReply();
	writeReply();
	otherSenders();
	mpgCallback();
	indexInterrupts();
	return result();
}
