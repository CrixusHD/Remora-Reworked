// B-9: Start ohne Link, Link und Geschwindigkeit in der Hauptschleife, stummer PHY. Echt sind ethernet.cpp, linkMonitor.cpp,
// restart.cpp, RemoraComms und der PHY-Treiber. Nachgebildet sind die PHY-Register, der MAC und der lwIP-Port (board_fakes.h).
#include "../Remora-RT1052-cpp/source/ethernet.cpp"
#include "../Remora-RT1052-cpp/source/linkMonitor.cpp"
#include "../Remora-RT1052-cpp/source/safety/restart.cpp"
#include "fakes/link.h"
#include "check.h"

#define US (FAKE_CPU_HZ / 1000000U)
#define MS (FAKE_CPU_HZ / 1000U)

volatile bool configUploadActive;
Module* MPG = nullptr;
mpgData_t mpgData;

u32_t sys_now(void) { return FakePhy::nowMs(); }
void SDK_DelayAtLeastUs(uint32_t us, uint32_t) { fakeAdvance(us * US); }
void lwip_init(void) {}
void sys_check_timeouts(void) {}
struct netif* netif_add(struct netif* n, const ip4_addr_t*, const ip4_addr_t*, const ip4_addr_t*, void* state, netif_init_fn init, netif_input_fn input)
{
	n->state = state;
	n->input = input;
	return (init(n) == ERR_OK) ? n : nullptr;
}
void netif_set_default(struct netif*) {}
void netif_set_up(struct netif*) {}
static int received, freed;
err_t ethernet_input(struct pbuf*, struct netif*) { received++; return ERR_OK; }
struct udp_pcb* udp_new(void) { return nullptr; }
err_t udp_bind(udp_pcb*, const ip_addr_t*, u16_t) { return ERR_OK; }
void udp_recv(udp_pcb*, udp_recv_fn, void*) {}
void udp_remove(udp_pcb*) {}
err_t udp_sendto(udp_pcb*, pbuf*, const ip_addr_t*, u16_t) { return ERR_OK; }
pbuf* pbuf_alloc(pbuf_layer, u16_t, pbuf_type) { return nullptr; }
u8_t pbuf_free(pbuf*) { freed++; return 0; }
u16_t pbuf_copy_partial(const pbuf*, void*, u16_t, u16_t) { return 0; }

// ----------------------------------------------------------------
static bool linuxcnc;					// sendet jede ms ein gültiges WRITE
static uint64_t maxCycles;				// längster Durchgang, solange das Board belegt ist
static int maxAccesses;					// je Durchgang, solange das Board belegt ist
static int linkChanges;

static bool up() { return netif_is_link_up(&netif); }
static bool mac(int speed, int duplex) { return (fakeEnet.speed == speed) && (fakeEnet.duplex == duplex); }

static void boot(uint32_t srsr = SRC_SRSR_IPP_RESET_B_MASK)
{
	fakePort = {};
	fakeEnet = {};
	netif = {};
	linkMonitor = LinkMonitor(&netif, &phyHandle);
	configUploadActive = false;
	linuxcnc = false;
	maxCycles = 0;
	maxAccesses = linkChanges = fakeResets = 0;
	static uint32_t bootIds;
	fakeTrng = {};
	fakeTrng.tries = {{FakeTrng::VALUE, ++bootIds}};
	restartInit(srsr);
	CHECK(restartDrawBootId() != 0U, "keine Boot-Kennung");		// schreibt den Zähler neu, wie in main()
	delete comms;
	comms = nullptr;
	initEthernet();						// wie in main(): vor den Modulen
	CHECK(!fakePort.waits && !fakePort.halts, "der Start wartet auf den Link oder hält an");
	CHECK(!up(), "Link gilt nach dem Start als da");
	comms = new RemoraComms();
	fakeLink::startBoard();
	comms->runModule();
}

// Hauptschleife, ein Durchgang dauert 20 us; der Servo-Thread läuft jede ms. Endet nach einem Neustart.
static void run(uint32_t ms)
{
	static uint32_t lastTick;
	const uint32_t start = sys_now();
	while (((uint32_t)(sys_now() - start) < ms) && (fakeResets == 0))
	{
		const int before = fakePhy.accesses;
		const bool wasUp = up(), busy = comms->inUse();
		const uint64_t cycles = fakeCycles;
		EthernetLinkTask();
		if (busy && (fakeCycles - cycles > maxCycles)) maxCycles = fakeCycles - cycles;
		if (busy && (fakePhy.accesses - before > maxAccesses)) maxAccesses = fakePhy.accesses - before;
		if (wasUp != up()) linkChanges++;
		fakeAdvance(20U * US);
		if (sys_now() != lastTick)
		{
			lastTick = sys_now();
			comms->runModule();
			if (linuxcnc) fakeLink::send();
		}
	}
}

// ---------------------------------------------------------------- Startreihenfolge
static void startOrder()
{
	// Board zuerst: der Start kehrt ohne Kabel zurück, der Link kommt später
	fakePhy = {};
	boot();
	CHECK(fakePhy.resets == 1, "PHY beim Start %d-mal eingerichtet", fakePhy.resets);
	run(30000);
	CHECK(!up() && (fakeResets == 0) && (fakePhy.resets == 1), "ohne Kabel: Link %d, Neustarts %d, PHY %d-mal eingerichtet", up(), fakeResets, fakePhy.resets);
	fakePhy.plug(100);
	run(FakePhy::NEGOTIATION_MS + 300);
	CHECK(up() && mac(kENET_MiiSpeed100M, kENET_MiiFullDuplex), "Kabel gesteckt: Link %d, MAC %d/%d", up(), fakeEnet.speed, fakeEnet.duplex);

	// PC zuerst, jede Einstellung der Gegenstelle
	for (int speed : {10, 100}) for (bool full : {false, true})
	{
		fakePhy = {};
		fakePhy.plug((uint32_t)speed, full);
		run(5000);
		boot();
		run(FakePhy::NEGOTIATION_MS + 300);
		CHECK(up() && mac(speed == 100, full), "PC zuerst, %d %s: Link %d, MAC %d/%d", speed, full ? "voll" : "halb", up(), fakeEnet.speed, fakeEnet.duplex);
		CHECK((linkChanges == 1) && (fakeEnet.sets == 1), "Link wechselt %d-mal", linkChanges);
		run(60000);
		CHECK((linkChanges == 1) && (fakeEnet.sets == 1) && (fakePhy.resets == 1) && (fakeResets == 0), "ein stehender Link wird angefasst");
	}
}

// ---------------------------------------------------------------- Ablauf a: 10 Mbit für Wake-on-LAN, dann fährt der PC hoch
static void speedChange()
{
	for (bool quick : {false, true})
	{
		fakePhy = {};
		fakePhy.plug(10);
		boot();
		run(3000);
		CHECK(up() && mac(kENET_MiiSpeed10M, kENET_MiiFullDuplex), "Voraussetzung: 10 Mbit");
		fakePhy.plug(100);
		if (quick) fakeAdvance((uint64_t)FakePhy::NEGOTIATION_MS * MS);			// die Hauptschleife sieht den Link nie weg
		run(quick ? 500 : FakePhy::NEGOTIATION_MS + 300);
		CHECK(up() && mac(kENET_MiiSpeed100M, kENET_MiiFullDuplex), "Wechsel auf 100 Mbit: Link %d, MAC %d/%d", up(), fakeEnet.speed, fakeEnet.duplex);
		CHECK((linkChanges == 3) && (fakeEnet.setsWhileUp == 0), "MAC bei stehendem Link umgestellt (%d Wechsel)", linkChanges);
	}
}

// ---------------------------------------------------------------- in Fahrt
static void release()
{
	fakePhy = {};
	fakePhy.plug(100);
	boot();
	run(3000);
	linuxcnc = true;
	run(10);
	CHECK(up() && comms->getStatus(), "Voraussetzung: freigegeben");
	linkChanges = 0;
}

static void inMotion()
{
	// kurze Unterbrechung und einzelne gestörte Zugriffe ändern nichts
	release();
	fakePhy.glitch();
	run(1000);
	for (uint32_t value : {0xFFFFU, 0U, 0x7809U, 0x782DU, 0x1004U, 0x1018U})
	{
		fakePhy.disturbed = {value};
		run(1000);
		// der zweite Zugriff eines Durchlaufs: der erste liest einen stehenden Link
		fakePhy.disturbed = {0x782DU, value};
		run(1000);
		CHECK(comms->getStatus() && up() && (linkChanges == 0) && (fakeEnet.sets == 1) && (fakePhy.resets == 1), "gestörter Wert 0x%04x wirkt", value);
	}
	// zwei gestörte Werte: nie eine Geschwindigkeit, die es nicht gibt, und nur zwei gleiche unmittelbar hintereinander zählen
	for (uint32_t value : {0xFFFFU, 0U}) { fakePhy.disturbed = {0x782DU, value, 0x782DU, value, 0x782DU, value}; run(1000); }
	fakePhy.disturbed = {0x7809U, 0xFFFFU, 0x7809U};
	run(1000);
	fakePhy.disturbed = {0x782DU, 0x1014U, 0xFFFFU, 0x782DU, 0x1014U};
	run(1000);
	fakePhy.disturbed = {0x782DU, 0x1014U, 0x782DU, 0xFFFFU, 0x782DU, 0x1014U};
	run(1000);
	CHECK(comms->getStatus() && up() && (linkChanges == 0) && (fakeEnet.sets == 1), "Störungen schalten den Link um");
	CHECK((maxAccesses == 1) && (maxCycles < 30U * US), "%d MDIO-Zugriffe in einem Durchgang", maxAccesses);

	// der MAC beendet die Zugriffe nicht mehr: die Hauptschleife steht kürzer als eine ms, die Fahrt geht weiter
	fakePhy.finishes = false;
	run(2000);
	CHECK(comms->getStatus() && up() && (maxCycles < 1U * MS), "hängender MDIO-Zugriff hält die Hauptschleife auf");
	fakePhy.finishes = true;
	run(1000);
	CHECK(comms->getStatus() && up() && (fakePhy.resets == 1), "nach dem hängenden MDIO-Zugriff");

	// Kabel ab: das Zeitlimit beendet die Freigabe wie bisher, vor der Linkprüfung. Danach geht es ohne Neustart weiter.
	fakePhy.plug(0);
	linuxcnc = false;
	run(8);
	CHECK(!comms->getStatus(), "Kabel ab: noch freigegeben");
	run(300);
	CHECK(!up() && (fakeResets == 0), "Kabel ab: Link gilt als da");
	fakePhy.plug(100);
	run(FakePhy::NEGOTIATION_MS + 300);
	linuxcnc = true;
	run(10);
	CHECK(up() && comms->getStatus() && (fakePhy.resets == 1), "neue Verbindung nach dem Einstecken");

	// nur MDIO ist tot, die Pakete kommen weiter an: weder Neustart noch Reset des PHY, solange das Board belegt ist
	release();
	fakePhy.disturbed.assign(400, 0xFFFFU);
	run(30000);
	CHECK((fakeResets == 0) && comms->getStatus() && up() && (fakePhy.resets == 1), "toter MDIO-Bus stört die Fahrt");
	run(15000);
	CHECK(fakePhy.disturbed.empty() && comms->getStatus() && (fakePhy.resets == 1) && (linkChanges == 0), "Ende der Störung stört die Fahrt");
	fakePhy.disturbed.assign(400, 0xFFFFU);
	run(20000);
	linuxcnc = false;
	run(100);
	CHECK((fakeResets == 1) && !comms->getStatus(), "kein Neustart nach dem Ende der Freigabe");
}

// ---------------------------------------------------------------- Ablauf c: der PHY antwortet nicht
static void silentPhy()
{
	static_assert(PHY_RESTARTS_MAX == 3U, "D-23: höchstens drei Neustarts hintereinander");
	fakePhy = {};
	fakePhy.answers = false;
	boot();
	for (uint32_t i = 0; i < PHY_RESTARTS_MAX; i++)
	{
		const uint32_t start = sys_now();
		run(60000);
		const uint32_t after = sys_now() - start;
		CHECK((fakeResets == 1) && (after >= 10000U) && (after < 11000U), "Neustart %u: %d nach %u ms", (unsigned)i, fakeResets, (unsigned)after);
		CHECK(!comms->getStatus() && !comms->inUse(), "Neustart mit Freigabe");
		boot(SRC_SRSR_LOCKUP_SYSRESETREQ_MASK);
	}
	run(600000);
	CHECK(fakeResets == 0, "Neustartschleife");

	// der PHY antwortet doch noch: einrichten und Link, auch ohne Neustart
	fakePhy.answers = true;
	fakePhy.plug(100);
	run(FakePhy::NEGOTIATION_MS + 500);
	CHECK(up() && (fakePhy.resets == 1), "PHY kommt spät: Link %d", up());

	// der Zähler gilt erst nach 60 s mit Antwort als erledigt
	fakePhy.answers = false;
	run(30000);
	CHECK(fakeResets == 0, "Zähler zu früh gelöscht");
	fakePhy.answers = true;
	run(61000);
	fakePhy.answers = false;
	run(30000);
	CHECK(fakeResets == 1, "Zähler nicht gelöscht");

	// Kaltstart: wieder von vorn. Während eines Uploads nie.
	boot();
	configUploadActive = true;
	run(60000);
	CHECK((fakeResets == 0) && (s_data.phyRestarts == 0U), "Neustart im Upload");
}

// der MAC beendet keinen MDIO-Zugriff: der Start und die Hauptschleife hängen nicht, am Ende der Neustart
static void stuckMdio()
{
	fakePhy = {};
	fakePhy.finishes = false;
	const uint32_t start = sys_now();
	boot();
	CHECK(sys_now() - start < 50U, "Start dauert %u ms", (unsigned)(sys_now() - start));
	run(60000);
	CHECK((fakeResets == 1) && (sys_now() - start < 11000U), "kein Neustart");
}

// ohne Verbindung: einzelne gestörte Zugriffe richten den PHY nicht neu ein, der Link bleibt
static void disturbedIdle()
{
	fakePhy = {};
	fakePhy.plug(100);
	boot();
	run(3000);
	linkChanges = 0;
	for (uint32_t value : {0xFFFFU, 0U})
	{
		fakePhy.disturbed = {value};
		run(1000);
		fakePhy.disturbed = {value, value, value};
		run(1000);
	}
	fakePhy.finishes = false;
	run(150);
	fakePhy.finishes = true;
	run(1000);
	CHECK(up() && (linkChanges == 0) && (fakePhy.resets == 1), "Störung im Leerlauf: Link %d, %d-mal eingerichtet", up(), fakePhy.resets);
}

// Kennung lesbar, Status nie: das Einrichten gelingt, zählt aber nicht als Antwort
static void brokenStatus()
{
	fakePhy = {};
	fakePhy.statusBroken = true;
	const uint32_t start = sys_now();
	boot();
	run(60000);
	const uint32_t after = sys_now() - start;
	CHECK((fakeResets == 1) && (after >= 10000U) && (after < 11000U), "Status unlesbar: Neustarts %d nach %u ms", fakeResets, (unsigned)after);
	CHECK((fakePhy.resets > 1) && (fakePhy.resets <= (int)(1U + LINK_PHY_DEAD_MS / LINK_PHY_LOST_MS)), "PHY %d-mal eingerichtet", fakePhy.resets);
}

// ohne Link kann lwIP nicht antworten: dann kommt auch nichts an, sonst zählt ein WRITE ohne ACK
static void inputNeedsLink()
{
	fakePhy = {};
	boot();
	pbuf p = {};
	received = freed = 0;
	CHECK((netif.input(&p, &netif) == ERR_OK) && (received == 0) && (freed == 1), "Paket ohne Link angenommen");
	fakePhy.plug(100);
	run(FakePhy::NEGOTIATION_MS + 300);
	CHECK((netif.input(&p, &netif) == ERR_OK) && (received == 1) && (freed == 1), "Paket mit Link verworfen");
}

// kurz weg, dann mit verlorenen Einstellungen zurück
static void phyReturns()
{
	fakePhy = {};
	fakePhy.plug(100);
	boot();
	run(3000);
	fakePhy.answers = false;
	run(2000);
	fakePhy.answers = true;
	for (int i = 0; (i < 1000) && (fakePhy.resets == 1); i++) run(1);
	CHECK((fakePhy.resets == 2) && !up(), "PHY neu eingerichtet (%d-mal), der alte Link gilt weiter", fakePhy.resets);
	pbuf p = {};
	received = 0;
	netif.input(&p, &netif);
	CHECK(received == 0, "Paket nach dem Linkverlust angenommen");
	run(FakePhy::NEGOTIATION_MS + 500);
	CHECK(up() && (fakePhy.resets == 2) && (fakeResets == 0), "PHY nach Ausfall: Link %d, %d-mal eingerichtet", up(), fakePhy.resets);
}

int main()
{
	startOrder();
	speedChange();
	inMotion();
	silentPhy();
	stuckMdio();
	disturbedIdle();
	brokenStatus();
	inputNeedsLink();
	phyReturns();

	// alles noch einmal mit dem Überlauf von sys_now() nach 49 Tagen mitten im Ablauf
	fakeCycles = (uint64_t)(0xFFFFFFFFU - 31000U) * MS;
	startOrder();
	fakeCycles = (uint64_t)(0xFFFFFFFFU - 5000U) * MS;
	silentPhy();
	return result();
}
