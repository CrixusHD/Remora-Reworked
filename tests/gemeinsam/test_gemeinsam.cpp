// Gemeinsamer Test: die echte HAL-Komponente (hal_seite.c) spricht mit der echten Firmware (board_seite.cpp) über ein
// nachgebildetes Netz (netz.h). Hier gibt es kein Modell der Gegenseite, das denselben Denkfehler haben könnte.
// Aufruf: test_gemeinsam fahrt | neustart | abbruch | enable | pakete | gesperrt | version | dauerlauf
#include "linuxcnc.h"
#include <cstdarg>
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>

using net::MS;
using net::US;
using net::Packet;

// Das Zeitlimit des Boards: 6 bis 7 Servo-Takte nach dem letzten gültigen WRITE
constexpr int64_t LIMIT_MIN = 6 * MS - 50 * US, LIMIT_MAX = 7 * MS + 50 * US;

// Die HAL-Komponente lässt sich je Prozess nur einmal laden
static void isolated(const std::string& name, const std::function<void()>& run)
{
	int status = 0;
	fflush(nullptr);
	const pid_t pid = fork();
	if (pid == 0) { checksFailed = 0; run(); fflush(nullptr); _exit(result()); }
	CHECK((pid > 0) && (waitpid(pid, &status, 0) == pid) && WIFEXITED(status) && (WEXITSTATUS(status) == 0), "%s: Status 0x%x", name.c_str(), status);
}
static std::string text(const char* f, ...)
{
	char s[200];
	va_list a;
	va_start(a, f);
	vsnprintf(s, sizeof(s), f, a);
	va_end(a);
	return s;
}
static const char* how(bool moving) { return moving ? "in Fahrt" : "im Stillstand"; }

// verbunden, referenziert, alle drei Achsen in Fahrt oder in Ruhe
static void running(int offsetUs, bool moving, const fw::Start& board = {0xB0071D01U})
{
	start(offsetUs, board);
	connected();
	homeAll();
	speed(40, 25, -60);
	cycles(300);
	if (!moving) restAndCompare();
	CHECK(hal->status && (lostSeen == 0), "Voraussetzung: %s", net::lastMessage().c_str());
	net::messages.clear();
}
static bool boardIdle(void) { return !comms->getStatus() && !valuesTaken(); }

// nach einer Störung: Referenz verfällt, wenn nötig, und danach geht das Verbinden. attempts = Versuche bis dahin
static void reconnect(int attempts)
{
	speed(0, 0, 0);
	cycles(1000);							// LinuxCNC im Notaus, halui löscht die Referenz
	int n = 1;
	while (!tryConnect() && (n < 5))
	{
		n++;
		cycles(1000);
	}
	CHECK(hal->status && (n == attempts), "verbunden beim %d. statt %d. Versuch: %s", n, attempts, net::lastMessage().c_str());
}
static bool anyHomed(void) { return hal->joint[0].homed || hal->joint[1].homed || hal->joint[2].homed; }

// ---------------------------------------------------------------- 1 Verbinden, Freigabe, Fahrt
static void compareValues(void)				// das Board arbeitet mit genau den Werten an den Pins der HAL
{
	uint32_t outputs = 0, enables = 0;
	for (int i = 0; i < 16; i++) outputs |= (uint32_t)pin<bool>(text("output.%02d", i)) << i;
	for (int j = 0; j < JOINTS; j++)
	{
		enables |= (uint32_t)hal->joint[j].enable << j;
		CHECK(rxData.jointFreqCmd[j] == (int32_t)std::lround(hal->joint[j].freqCmd), "Achse %d: Board %d Hz, HAL %.1f Hz", j,
			  (int)rxData.jointFreqCmd[j], (double)hal->joint[j].freqCmd);
	}
	CHECK((rxData.outputs == outputs) && (rxData.jointEnable == enables), "Ausgänge 0x%x statt 0x%x, Achsen 0x%x statt 0x%x",
		  (unsigned)rxData.outputs, outputs, rxData.jointEnable, enables);
	for (int v = 0; v < VARIABLES; v++)
		CHECK(rxData.setPoint[v] == (float)pin<double>(text("SP.%d", v)), "Sollwert %d: %f", v, (double)rxData.setPoint[v]);
}

static void driveFrom(int offsetUs)
{
	start(offsetUs, {0xB0071D01U, RESET_UPLOAD_STORED, 3});
	const int cyclesNeeded = tryConnect();
	CHECK((cyclesNeeded > 0) && (cyclesNeeded <= 4), "verbunden nach %d Zyklen: %s", cyclesNeeded, net::lastMessage().c_str());
	CHECK((net::sentStops == 1) && (net::releases == 1), "%d Nullkommandos, %d Freigaben", net::sentStops, net::releases);
	CHECK(allSteps() == 0, "Schritte beim Verbinden");
	CHECK((hal->resetCause == RESET_UPLOAD_STORED) && (hal->lateFills == 3), "Ursache %u, Abschaltungen %u", (unsigned)hal->resetCause, (unsigned)hal->lateFills);
	CHECK((hal->boardState == BOARD_RELEASED) && !hal->boardLocked && !hal->configError && !hal->versionError, "board-state %u", (unsigned)hal->boardState);

	std::mt19937 r(7);
	bool wanted[2] = {true, true};			// output.00 und output.15, verdrahtet mit P2_1 und P2_2
	int switched[2] = {0, 0};
	for (int i = 0; i < 2000; i++)
	{
		if (i % 250 == 0) speed((int)(r() % 81) - 40, (int)(r() % 81) - 40, (int)(r() % 161) - 80);
		for (int o = 0; o < 16; o++) pin<bool>(text("output.%02d", o)) = r() & 1U;
		for (int v = 0; v < VARIABLES; v++) pin<double>(text("SP.%d", v)) = (double)(r() % 100000) / 7 - 5000;
		hal->joint[4].enable = r() & 1U;
		if (i == 1200) pin<double>("joint.0.maxvel") = 20;		// Grenze der HAL: 6400 Hz
		const bool level[2] = {((GPIO2->DR >> 1) & 1U) != 0U, ((GPIO2->DR >> 2) & 1U) != 0U};
		cycle();
		compareValues();
		// Der Servo-Takt des Boards kommt einmal je Zyklus, vor oder nach dem WRITE: Nach zwei gleichen Befehlen muss der Pin folgen
		for (int o = 0; o < 2; o++)
		{
			const bool before = wanted[o], is = ((GPIO2->DR >> (o + 1)) & 1U) != 0U;
			wanted[o] = pin<bool>(o ? "output.15" : "output.00");
			CHECK((wanted[o] != before) || (is == wanted[o]), "Ausgang %d: Pin bleibt auf %d", o, is);
			switched[o] += is != level[o];
		}
		for (int j = 0; j < AXES; j++)
		{
			const Joint& a = hal->joint[j];
			CHECK(std::llabs(motor[j].position - a.counts) <= 25, "Achse %d: Klemmen %lld, HAL %d", j, (long long)motor[j].position, (int)a.counts);
			CHECK(a.posFb == a.counts / a.scale, "Achse %d: Position passt nicht zum Zähler", j);
		}
		if (checksFailed > 10) return;
	}
	pin<double>("joint.0.maxvel") = 0;
	CHECK((switched[0] > 500) && (switched[1] > 500), "Ausgänge schalten nur %d und %d mal", switched[0], switched[1]);
	restAndCompare();
	CHECK((allSteps() > 10000) && net::messages.size() == 1, "%lld Schritte, %zu Meldungen", (long long)allSteps(), net::messages.size());

	// Eingänge, Istwerte und Handradtasten auf dem Rückweg
	fakeGpio[4].change(1U << 1);
	for (int v = 0; v < VARIABLES; v++) txData.processVariable[v] = 1.5f * (float)(v + 1);
	txData.NVMPGinputs = 0x155;
	cycles(3);
	for (int i = 0; i < 32; i++)
	{
		CHECK(pin<bool>(text("input.%02d", i)) == (i == 3), "Eingang %d", i);
		CHECK(pin<bool>(text("input.%02d.not", i)) == (i != 3), "Eingang %d invertiert", i);
	}
	for (int v = 0; v < VARIABLES; v++) CHECK(pin<double>(text("PV.%d", v)) == 1.5 * (v + 1), "Istwert %d", v);
	for (int i = 0; i < 10; i++) CHECK(pin<bool>(text("NVMPGinput.%d", i)) == (i % 2 == 0), "Handradtaste %d", i);

	// Achse einzeln aus: sie steht, die anderen fahren weiter
	speed(0, 20, 0);						// Achse 0 steht vorher: in Fahrt gesperrt endet die Freigabe, siehe jointOff()
	cycles(700);
	hal->joint[0].enable = false;
	cycle();
	const int64_t x = motor[0].position, y = motor[1].position;
	cycles(100);
	CHECK((motor[0].position == x) && (motor[1].position != y), "Achse 0 einzeln aus: %lld Schritte", (long long)(motor[0].position - x));
	if (offsetUs == 0) INFO("verbunden nach %d Zyklen, %lld Schritte ausgegeben und gemeldet", cyclesNeeded, (long long)allSteps());
}

// C-6: der Sollwert von Achse 0 ist NaN, während sie steht und Achse 1 fährt. Achse 0 bleibt stehen, die Freigabe bleibt
static void invalidAtRest(int offsetUs)
{
	running(offsetUs, false);
	speed(0, 25, 0);
	cycles(300);
	Joint& j = hal->joint[0];
	const double x = j.x;
	j.x = NAN;
	const int64_t stopped = motor[0].position, other = motor[1].position;
	cycles(20);
	CHECK((motor[0].position == stopped) && (motor[1].position != other), "Achse 0 fährt mit NaN %lld Schritte", (long long)(motor[0].position - stopped));
	CHECK(hal->status && (net::messages.size() == 1) && net::said("joint 0 stopped"), "%zu Meldungen: %s", net::messages.size(), net::lastMessage().c_str());
	j.x = x;
	j.v = 0;
	cycle();
	CHECK(std::fabs(j.freqCmd) < 1000, "nach der Rückkehr sofort %.0f Hz", (double)j.freqCmd);
	cycles(300);
	restAndCompare();
	CHECK((net::messages.size() == 1) && (lostSeen == 0) && j.homed, "position-lost %d, %zu Meldungen: %s", lostSeen, net::messages.size(), net::lastMessage().c_str());
}

// C-6b: derselbe Fall in Fahrt. Die Freigabe endet im selben Zyklus, alle Achsen stehen, die Position ist verloren
static void invalidInMotion(int offsetUs)
{
	running(offsetUs, true);
	const int stops = net::sentStops;
	hal->joint[0].x = NAN;
	const int64_t begin = net::now;
	cycle();
	CHECK(!hal->status && hal->positionLost, "status %d, position-lost %d", (int)hal->status, (int)hal->positionLost);
	cycles(50);
	const double ms = (double)(net::releaseEnd - begin) / MS;
	CHECK((net::endedBy == 'W') && (ms < 0.5) && (net::sentStops == stops + 1), "aus nach %.2f ms (%c), %d Nullkommandos", ms, net::endedBy, net::sentStops - stops);
	CHECK(boardIdle() && (lastStep() <= net::releaseEnd) && !outputsOn(), "Board nicht aus");
	CHECK((net::messages.size() == 2) && net::said("joint 0 stopped") && net::said("joint 0 with an invalid value while moving"), "%zu Meldungen: %s",
		  net::messages.size(), net::lastMessage().c_str());
	reconnect(1);
	CHECK(!anyHomed() && (unhomeEdges == 1), "Referenz bleibt gültig, %d Impulse", unhomeEdges);
	restAndCompare();
}

static void drive(void)
{
	for (int offset : {0, 500}) isolated(text("Sollwert NaN im Stillstand, Versatz %d us", offset), [=] { invalidAtRest(offset); });
	for (int offset : {0, 500}) isolated(text("Sollwert NaN in Fahrt, Versatz %d us", offset), [=] { invalidInMotion(offset); });
	for (int offset : {0, 130, 270, 500, 730, 940}) isolated(text("Versatz %d us", offset), [=] { driveFrom(offset); });
}

// ---------------------------------------------------------------- 2 Neustart des Boards
static void restartOnce(int downUs, int atUs, bool moving, bool enableStays)
{
	std::vector<uint8_t> stop, enable;		// aus dem ersten Verbinden; das neue Board beginnt wieder mit derselben Freigabenummer
	net::fault = [&](Packet& p)
	{
		if (p.enables()) { if (enable.empty()) enable = p.data; }
		else if (p.isWrite() && stop.empty()) stop = p.data;
	};
	running(250, moving);
	net::fault = nullptr;
	net::at(nextCycle + atUs * US, [=] { net::restart({0x12345678U, RESET_WATCHDOG, 5}, downUs * US, 2 * MS); });
	const std::vector<uint8_t> old(rxData.rxBuffer, rxData.rxBuffer + BUFFER_SIZE);
	cycle();
	const Zero stopped = zero();
	const int64_t steps = allSteps();
	const int releases = net::releases;
	CHECK(!net::released, "Voraussetzung: Neustart mitten im Betrieb");
	const auto replay = [&]
	{
		const int before = net::accepted;
		if (!net::powered) return;
		for (const std::vector<uint8_t>& p : {stop, enable, old}) net::boardReceives({true, 0, p});	// Nullkommando, Freigabe, Fahrt
		CHECK(net::accepted == before, "WRITEs von vor dem Neustart wirken");
	};

	// LinuxCNC merkt es, das Board bleibt ohne neue Flanke an reset aus
	for (int i = 0; i < downUs / 1000 + 200; i++)
	{
		if ((i >= 4) && !enableStays) hal->enable = false;
		cycle();
		replay();
		CHECK((i < 4) || !hal->status, "status = 1 noch %d Zyklen nach dem Neustart", i);
	}
	CHECK(net::powered && !net::released && (net::releases == releases), "Freigabe ohne neue Flanke an reset");
	CHECK(allSteps() == steps, "%lld Schritte nach dem Neustart", (long long)(allSteps() - steps));
	CHECK((lostSeen > 0) || !moving, "position-lost fehlt nach dem Neustart in Fahrt");
	speed(0, 0, 0);
	cycles(1000);

	// Der erste Versuch darf nur gehen, wenn die HAL den Neustart schon kennt
	int attempts = 1, lostBefore = lostSeen;
	while (!tryConnect() && (attempts < 4))
	{
		attempts++;
		CHECK(net::said("board has restarted: watchdog (cause 2, late fills 5)"), "Meldung: %s", net::lastMessage().c_str());
		CHECK((lostSeen > lostBefore) && (allSteps() == steps) && (net::releases == releases), "abgelehnt ohne position-lost oder mit Bewegung");
		for (int i = 0; i < 1000; i++) { cycle(); replay(); }
	}
	CHECK(hal->status && (attempts <= 2), "%d Versuche: %s", attempts, net::lastMessage().c_str());
	CHECK((lostSeen > 0) && (unhomeEdges > 0) && !anyHomed(), "wieder verbunden, Referenz nicht gelöscht");
	CHECK((hal->resetCause == RESET_WATCHDOG) && (hal->lateFills == 5), "Ursache %u", (unsigned)hal->resetCause);
	CHECK(allSteps() == steps, "Schritte ohne neue Freigabe");

	// Position läuft ohne Sprung weiter; was seit dem letzten READ vor dem Neustart ausgegeben wurde, fehlt höchstens
	const Zero again = zero();
	for (int i = 0; i < AXES; i++)
		CHECK(std::abs(again.counts[i] - stopped.counts[i]) <= 30, "Achse %d: Zähler springt um %d", i, again.counts[i] - stopped.counts[i]);
	speed(-20, 30, 10);
	for (int i = 0; i < 300; i++) { cycle(); replay(); }
	restAndCompare(again);
}

// Neustart zwischen zwei Zyklen, kein Paket fehlt und keine Antwort meldet Zustand 0: Nur die Kennung verrät ihn
static void restartUnnoticed(int atUs, bool moving)
{
	running(250, moving);
	net::at(nextCycle + atUs * US, [] { net::restart({0x12345678U, RESET_WATCHDOG, 5}, 0, 0); });
	cycle();
	CHECK(hal->status && net::powered && !net::released && net::messages.empty(), "Voraussetzung: Neustart nach dem letzten WRITE");
	const Zero stopped = zero();
	const int64_t steps = allSteps();
	const int accepted = net::accepted;
	int answers = 0;
	net::fault = [&](Packet& p)
	{
		if (p.toBoard || (p.data.size() != 64)) return;
		uint32_t id = 0;
		memcpy(&id, &p.data[52], 4);
		CHECK((id == 0x12345678U) && (p.data[57] == BOARD_WAITING), "Voraussetzung: Kennung 0x%x, Zustand %d", id, p.data[57]);
		answers++;
	};
	cycle();								// die nächste Antwort
	CHECK((answers == 1) && !hal->status && hal->positionLost, "%d Antworten, status %d, position-lost %d", answers, (int)hal->status, (int)hal->positionLost);
	CHECK(net::said("board has restarted: watchdog (cause 2, late fills 5)") && (net::messages.size() == 1), "Meldung: %s", net::lastMessage().c_str());
	cycles(50);
	CHECK((net::accepted == accepted) && (allSteps() == steps) && boardIdle() && !hal->status, "nach dem Neustart bewegt sich etwas");
	net::fault = nullptr;
	reconnect(1);							// den Neustart kennt die HAL schon
	CHECK((unhomeEdges > 0) && !anyHomed(), "wieder verbunden, Referenz nicht gelöscht");
	const Zero again = zero();
	for (int i = 0; i < AXES; i++)
		CHECK(std::abs(again.counts[i] - stopped.counts[i]) <= 30, "Achse %d: Zähler springt um %d", i, again.counts[i] - stopped.counts[i]);
	speed(-20, 30, 10);
	cycles(300);
	restAndCompare(again);
}

// LinuxCNC startet neu, das Board läuft weiter: gleiche Kennung, writeNo beginnt wieder bei 1
static void linuxcncRestart(bool shutDown, bool moving, int pauseMs)
{
	running(250, moving);
	if (shutDown) { hal->enable = false; cycles(5); }		// sonst bricht LinuxCNC mitten im Betrieb ab
	const uint32_t lastNo = shutDown ? 300U : rxData.writeNo;	// nach dem Abschalten ist rxData gelöscht
	CHECK(lastNo >= 300U, "Voraussetzung: writeNo erst bei %u", (unsigned)lastNo);
	const int lostBefore = lostSeen, unhomeBefore = unhomeEdges, releases = net::releases;
	restartLinuxcnc(pauseMs);
	CHECK(boardIdle() && (net::endedBy == (shutDown ? 'W' : 'T')), "alte Freigabe nicht beendet (%c)", net::endedBy);
	const int64_t steps = allSteps();

	std::vector<uint32_t> numbers;
	net::fault = [&](Packet& p)
	{
		uint32_t no = 0, id = 0;
		if (p.isWrite()) { memcpy(&no, &p.data[57], 4); numbers.push_back(no); }
		if (p.toBoard || (p.data.size() != 64)) return;
		memcpy(&id, &p.data[52], 4);
		CHECK(id == 0xB0071D01U, "Voraussetzung: Kennung 0x%x", id);
	};
	connected();
	CHECK((numbers.size() >= 2) && (numbers[0] == 1) && (numbers.back() < lastNo), "Voraussetzung: erste writeNo %u", numbers.empty() ? 0U : (unsigned)numbers[0]);
	CHECK((net::releases == releases + 1) && (allSteps() == steps), "%d Freigaben, %lld Schritte", net::releases - releases, (long long)(allSteps() - steps));
	CHECK((lostSeen == lostBefore) && (unhomeEdges == unhomeBefore) && !hal->positionLost, "position-lost nach dem Neustart von LinuxCNC");
	CHECK(net::messages.size() == 1, "%zu Meldungen: %s", net::messages.size(), net::lastMessage().c_str());

	homeAll();
	speed(-20, 30, 10);
	cycles(300);
	restAndCompare();						// der Zähler des Boards gilt weiter, auch für die Schritte vor dem Neustart
	CHECK(lostSeen == lostBefore, "position-lost im Betrieb");
}

static void restarts(void)
{
	for (bool moving : {true, false})
	{
		for (int at : {500, 700, 950}) isolated(text("Neustart ohne Lücke, %d us im Zyklus, %s", at, how(moving)), [=] { restartUnnoticed(at, moving); });
		for (bool shutDown : {true, false})
			for (int pause : {0, 3, 2000})
				isolated(text("LinuxCNC startet neu nach %d ms, %s, %s", pause, shutDown ? "beendet" : "abgestürzt", how(moving)), [=] { linuxcncRestart(shutDown, moving, pause); });
	}
	for (bool moving : {true, false})
		for (int down : {100, 1000, 2500, 8000, 400000})
			for (int at : {0, 70, 150, 600})
				isolated(text("Neustart %d us lang, %d us im Zyklus, %s", down, at, how(moving)), [=] { restartOnce(down, at, moving, at == 70); });
}

// ---------------------------------------------------------------- 3 Verbindungsabbruch
enum Break { LOST, LATE, HANGS };			// Pakete weg | WRITEs kommen verspätet | Hauptschleife des Boards hängt
static void breakOnce(Break kind, int ms, bool moving, int offsetUs)
{
	running(offsetUs, moving);
	const uint8_t release = rxData.releaseId;
	const int64_t begin = net::now;
	int late = 0;
	if (kind == HANGS) net::busyUntil = begin + ms * MS;
	else net::fault = [&](Packet& p)
	{
		if (net::now >= begin + (kind == LOST ? ms : 8) * MS) return;
		if ((kind == LATE) && p.isWrite()) { p.delay = ms * MS; late++; }
		else p.drop = true;
	};
	const int64_t lastBefore = net::lastAccepted;
	cycles(3);
	CHECK(!hal->status && (net::said("connection lost, 3 read") || net::said("connection lost, 3 commands")), "nicht erkannt: %s", net::lastMessage().c_str());
	CHECK(hal->positionLost == moving, "position-lost %d %s", (int)hal->positionLost, how(moving));
	const int64_t statusEnd = net::now;
	cycles(7);

	// das Board hat selbst abgeschaltet, vorher nicht
	CHECK(boardIdle() && (net::endedBy == 'T'), "Board nicht durch das Zeitlimit aus (%c)", net::endedBy ? net::endedBy : '-');
	CHECK((net::lastAccepted == lastBefore) && (net::releaseEnd - lastBefore >= LIMIT_MIN) && (net::releaseEnd - lastBefore <= LIMIT_MAX),
		  "aus nach %.2f ms", (double)(net::releaseEnd - lastBefore) / MS);
	CHECK(lastStep() <= net::releaseEnd, "Schritte nach dem Zeitlimit");
	const int accepted = net::accepted;
	const int64_t steps = allSteps();
	cycles(ms + 50);						// jetzt kommen die alten WRITEs an
	txData_t d;
	comms->getState(d);
	CHECK((net::accepted == accepted) && (d.boardState == BOARD_WAITING) && (d.releaseId == (uint8_t)(release + 1)),
		  "alte WRITEs: %d angenommen, Zustand %d", net::accepted - accepted, d.boardState);
	CHECK((allSteps() == steps) && !hal->status && boardIdle(), "nach dem Zeitlimit bewegt sich etwas");
	CHECK((kind != LATE) || (late >= 3), "Voraussetzung: %d verspätete WRITEs", late);
	CHECK(net::ring.empty() && (statusEnd < net::now), "Pakete hängen noch");

	if (hal->positionLost)					// zu früh: Die Achsen gelten noch als referenziert
	{
		speed(0, 0, 0);
		CHECK(!tryConnect() && net::said("position lost and joints still homed") && boardIdle(), "verbunden trotz position-lost");
	}
	reconnect(1);
	CHECK(anyHomed() == !moving, "Referenz %s", how(moving));
	const Zero z = zero();
	speed(-20, 30, 10);
	cycles(200);
	restAndCompare(moving ? z : Zero{});	// in Fahrt können die letzten Schritte vor dem Halt noch nachgemeldet sein
}

// Wiederholungen des letzten WRITE halten die Freigabe nicht am Leben
static void repeatedWrite(int offsetUs)
{
	running(offsetUs, true);
	const std::vector<uint8_t> last(rxData.rxBuffer, rxData.rxBuffer + BUFFER_SIZE);
	const int accepted = net::accepted;
	const int64_t begin = net::lastAccepted;
	net::fault = [](Packet& p) { p.drop = true; };
	for (int i = 1; i <= 12; i++)
	{
		cycle();
		net::boardReceives({true, 0, last});
	}
	CHECK((net::accepted == accepted) && boardIdle() && (net::endedBy == 'T'), "%d Wiederholungen angenommen", net::accepted - accepted);
	CHECK((net::releaseEnd - begin >= LIMIT_MIN) && (net::releaseEnd - begin <= LIMIT_MAX), "aus nach %.2f ms", (double)(net::releaseEnd - begin) / MS);
}

static void breaks(void)
{
	for (int offset : {0, 400, 850})
	{
		for (bool moving : {true, false})
		{
			for (int ms : {8, 20, 500}) isolated(text("Netz %d ms weg, %s", ms, how(moving)), [=] { breakOnce(LOST, ms, moving, offset); });
			for (int ms : {8, 12, 20, 300}) isolated(text("WRITEs %d ms zu spät, %s", ms, how(moving)), [=] { breakOnce(LATE, ms, moving, offset); });
			for (int ms : {8, 12, 20}) isolated(text("Board hängt %d ms, %s", ms, how(moving)), [=] { breakOnce(HANGS, ms, moving, offset); });
		}
		isolated("wiederholtes WRITE", [=] { repeatedWrite(offset); });
	}
}

// ---------------------------------------------------------------- 4 enable fällt weg
// lose = so viele Nullkommandos gehen verloren, bei onlyReply nur ihre Bestätigungen
static void disableOnce(int lose, bool onlyReply, bool moving, bool midCycle, int offsetUs)
{
	running(offsetUs, moving);
	int left = lose;
	bool stopArrived = false;
	net::fault = [&](Packet& p)
	{
		if (p.isWrite() && !p.enables())
		{
			stopArrived = onlyReply || (left <= 0);
			if (!onlyReply && (left-- > 0)) p.drop = true;
		}
		else if (onlyReply && stopArrived && !p.toBoard && (left-- > 0)) p.drop = true;
	};
	const uint8_t release = rxData.releaseId;
	const int stops = net::sentStops;
	int64_t off = net::now;
	if (midCycle) beforeWrite = [&] { hal->enable = false; off = net::now; };
	else hal->enable = false;
	cycle();
	CHECK(!hal->status, "status = 1 bei enable = 0");
	cycles(9);

	const double ms = (double)(net::releaseEnd - off) / MS;
	const int needed = onlyReply ? 1 : lose + 1;
	if (needed <= 3)
	{
		CHECK((net::endedBy == 'W') && (ms < needed - 1 + 0.5), "aus nach %.2f ms (%c), %d Nullkommandos verloren", ms, net::endedBy, needed - 1);
	}
	else CHECK((net::endedBy == 'T') && (ms < 7.1), "aus nach %.2f ms (%c)", ms, net::endedBy);
	CHECK(boardIdle() && (lastStep() <= net::releaseEnd) && !outputsOn(), "Board nicht aus");
	// Fehlt nur die Bestätigung, lehnt das Board die weiteren Nullkommandos mit der alten Nummer ab: Es ist schon aus.
	const int sent = net::sentStops - stops;
	CHECK(onlyReply ? ((sent >= 2) && (sent <= 3)) : (sent == std::min(3, lose + 1)), "%d Nullkommandos", sent);
	CHECK(hal->positionLost == moving, "position-lost %d %s", (int)hal->positionLost, how(moving));
	CHECK(net::said("disabled by LinuxCNC") && (onlyReply || (net::said("not acknowledged") == (lose > 2))), "Meldung: %s", net::lastMessage().c_str());

	// danach Ruhe, bis eine neue Flanke kommt
	const int packets = net::number;
	hal->enable = true;
	cycles(50);
	CHECK((net::number == packets) && boardIdle(), "%d Pakete nach dem Abschalten", net::number - packets);
	txData_t d;
	comms->getState(d);
	CHECK(d.releaseId == (uint8_t)(release + 1), "Freigabenummer %d nach %d", d.releaseId, release);
	net::fault = nullptr;
	reconnect(1);
	CHECK(anyHomed() == !moving, "Referenz %s", how(moving));
}

// Freigabe einzelner Achsen fällt weg (joint.N.amp-enable-out), remora.enable bleibt. axis = -1: alle, wie bei „Maschine aus“
static void jointOff(int axis, bool moving, bool midCycle, int offsetUs)
{
	running(offsetUs, moving);
	const int stops = net::sentStops;
	const int64_t steps = allSteps();
	int64_t off = net::now;
	const auto disable = [&] { for (int i = 0; i < AXES; i++) if ((axis < 0) || (axis == i)) hal->joint[i].enable = false; off = net::now; };
	if (midCycle) beforeWrite = disable;
	else disable();
	cycle();
	CHECK((bool)hal->status == !moving, "status %d %s", (int)hal->status, how(moving));
	cycles(50);
	if (!moving)
	{
		CHECK(hal->status && (lostSeen == 0) && (net::sentStops == stops) && (allSteps() == steps) && net::messages.empty(), "Stillstand: %s", net::lastMessage().c_str());
		for (int i = 0; i < AXES; i++) hal->joint[i].enable = true;
		restAndCompare();
		return;
	}
	const double ms = (double)(net::releaseEnd - off) / MS;
	const std::string expected = (axis < 0) ? "joint 0 1 2 disabled" : text("joint %d disabled", axis);
	CHECK((net::endedBy == 'W') && (ms < 0.5) && (net::sentStops == stops + 1), "aus nach %.2f ms (%c), %d Nullkommandos", ms, net::endedBy, net::sentStops - stops);
	CHECK(boardIdle() && (lastStep() <= net::releaseEnd) && !outputsOn(), "Board nicht aus");
	CHECK(hal->positionLost && (net::messages.size() == 1) && net::said(expected.c_str()), "position-lost %d, %d Meldungen: %s", (int)hal->positionLost, (int)net::messages.size(), net::lastMessage().c_str());
	reconnect(1);
	CHECK(!anyHomed() && (unhomeEdges == 1), "Referenz bleibt gültig, %d Impulse", unhomeEdges);
	restAndCompare();
}

// C-23b: Freigabe fest auf 1, „Maschine aus“ zeigt nur motion-enabled. axis = -1: alle drei Achsen fest, sonst nur diese, die anderen nimmt
// LinuxCNC im selben Takt weg. midCycle: erst zwischen update-freq und write
static void fixedEnableMachineOff(int axis, bool moving, bool midCycle, int offsetUs)
{
	running(offsetUs, moving);
	if (axis >= AXES) hal->joint[axis].enable = true;
	cycles(5);
	CHECK(hal->status && net::messages.empty(), "Voraussetzung: %s", net::lastMessage().c_str());
	const int stops = net::sentStops;
	const int64_t steps = allSteps();
	int64_t off = net::now;
	const auto disable = [&]
	{
		for (int i = 0; i < AXES; i++) if ((axis >= 0) && (axis != i)) hal->joint[i].enable = false;
		pin<bool>("motion-enabled") = false;
		off = net::now;
	};
	if (midCycle) beforeWrite = disable;
	else disable();
	cycle();
	CHECK(!hal->status && (hal->positionLost == moving), "status %d, position-lost %d %s", (int)hal->status, (int)hal->positionLost, how(moving));
	cycles(50);
	const double ms = (double)(net::releaseEnd - off) / MS;
	const std::string expected = (axis < 0) ? "joint 0 1 2 enabled, but the machine is off" : text("joint %d enabled, but the machine is off", axis);
	CHECK((net::endedBy == 'W') && (ms < 0.5) && (net::sentStops == stops + 1), "aus nach %.2f ms (%c), %d Nullkommandos", ms, net::endedBy, net::sentStops - stops);
	CHECK(boardIdle() && (lastStep() <= net::releaseEnd) && !outputsOn(), "Board nicht aus");
	CHECK(moving || (allSteps() == steps), "%lld Schritte aus dem Stillstand", (long long)(allSteps() - steps));
	CHECK((net::messages.size() == 1) && net::said(expected.c_str()) && net::said("motion.motion-enabled => remora.motion-enabled"), "%zu Meldungen: %s",
		  net::messages.size(), net::lastMessage().c_str());
	// homed der unbenutzten Achse 5 ist nicht verbunden und bleibt 1: Mit verlorener Position verbindet nichts, bis der Pin stimmt
	const bool stillHomed = moving && (axis >= AXES);
	if (stillHomed)
	{
		speed(0, 0, 0);
		cycles(1000);
		CHECK(!tryConnect() && hal->positionLost && net::said("position lost and joints still homed"), "trotz homed = 1: status %d, %s", (int)hal->status, net::lastMessage().c_str());
		hal->joint[axis].homed = false;
	}
	reconnect(1);							// press() nimmt die feste Freigabe weg
	CHECK((anyHomed() == !moving) && (stillHomed ? (unhomeEdges >= 1) : (unhomeEdges == (int)moving)), "Referenz %s, %d Impulse", how(moving), unhomeEdges);
	restAndCompare();
}

// Freigabe der Achsen fest auf 1, die Sollposition springt in Fahrt auf die Istposition: Die HAL bremst mit Rampe
static void rampStop(int offsetUs)
{
	running(offsetUs, true);
	speed(0, 0, 0);
	const int64_t before = allSteps();
	for (int i = 0; i < AXES; i++) { Joint& j = hal->joint[i]; j.v = 0; j.x = j.posFb; }
	for (int n = 0; n < 700; n++)
	{
		cycle();
		CHECK(hal->status, "Rampe beendet die Freigabe: %s", net::lastMessage().c_str());
	}
	CHECK((lostSeen == 0) && (unhomeEdges == 0) && hal->joint[0].homed && (allSteps() - before > 100), "position-lost %d, Nachlauf %lld Schritte", lostSeen, (long long)(allSteps() - before));
	restAndCompare();
}

// enable fällt während des Verbindens weg, nach jedem halben Zyklus
static void disableWhileConnecting(int half, int lose)
{
	start(300);
	net::fault = [&](Packet& p) { if (p.isWrite() && !p.enables() && (net::sentEnables > 0) && (lose-- > 0)) p.drop = true; };
	press();
	cycles(half / 2);
	if (half % 2) beforeWrite = [] { hal->enable = false; };
	else hal->enable = false;
	cycle();
	CHECK(!hal->status, "status = 1 bei enable = 0");
	cycles(1);
	CHECK(boardIdle() && !outputsOn(), "Board nach 2 Zyklen noch frei");
	cycles(30);
	CHECK(boardIdle() && !hal->status && (net::sentStops <= 4), "%d Nullkommandos", net::sentStops);
	CHECK((allSteps() == 0) && (lostSeen == 0), "Bewegung oder position-lost beim abgebrochenen Verbinden");
	connected();
}

// C-23: Freigabe einer Achse schon vor status = 1, nach jedem halben Zyklus: keine Freigabe, bis sie weg ist und eine neue Flanke kommt
static void jointEarly(int axis, int half, int offsetUs)
{
	start(offsetUs);
	speed(40, 25, -60);
	press();
	cycles(half / 2);
	CHECK(!hal->status, "Voraussetzung: noch nicht verbunden");
	const auto on = [=] { hal->joint[axis].enable = true; };
	if (half % 2) beforeWrite = on;
	else on();
	cycles(2);
	CHECK(boardIdle() && !outputsOn(), "Board nach 2 Zyklen noch frei");
	const int packets = net::number;
	for (int i = 0; i < 100; i++) { cycle(); CHECK(!hal->status && boardIdle(), "freigegeben, obwohl Achse %d schon 1 ist", axis); }
	CHECK((net::number == packets) && (net::messages.size() == 1) && net::said(text("joint %d enabled", axis).c_str()), "%d Pakete, %zu Meldungen: %s",
		  net::number - packets, net::messages.size(), net::lastMessage().c_str());
	CHECK((allSteps() == 0) && (lostSeen == 0) && (net::sentEnables == (half == 4)), "%lld Schritte, %d Freigaben", (long long)allSteps(), net::sentEnables);
	speed(0, 0, 0);
	connected();							// press() nimmt die Freigabe weg
}

static void disables(void)
{
	for (int offset : {0, 350, 800})
		for (bool moving : {true, false})
			for (bool midCycle : {false, true})
			{
				for (int lose = 0; lose <= 3; lose++)
					isolated(text("%d Nullkommandos verloren, %s", lose, how(moving)), [=] { disableOnce(lose, false, moving, midCycle, offset); });
				isolated(text("erste Bestätigung verloren, %s", how(moving)), [=] { disableOnce(1, true, moving, midCycle, offset); });
			}
	for (int offset : {0, 350, 800})
	{
		for (int axis = -1; axis < AXES; axis++)
			for (bool moving : {true, false})
				for (bool midCycle : {false, true})
					isolated(text("Achse %d gesperrt, %s", axis, how(moving)), [=] { jointOff(axis, moving, midCycle, offset); });
		isolated("feste Freigabe, Bremsen mit Rampe", [=] { rampStop(offset); });
		for (int axis : {-1, 0, 5})
			for (bool moving : {true, false})
				for (bool midCycle : {false, true})
					isolated(text("feste Freigabe, Maschine aus, Achse %d, %s", axis, how(moving)), [=] { fixedEnableMachineOff(axis, moving, midCycle, offset); });
	}
	for (int half = 0; half <= 9; half++)
		for (int lose = 0; lose <= 1; lose++)
			isolated(text("enable weg nach %d halben Zyklen, %d verloren", half, lose), [=] { disableWhileConnecting(half, lose); });
	for (int offset : {0, 350, 800})
		for (int axis : {0, 5})
			for (int half = 0; half <= 4; half++)
				isolated(text("Achse %d schon frei nach %d halben Zyklen", axis, half), [=] { jointEarly(axis, half, offset); });
}

// ---------------------------------------------------------------- 5 Verlust, Wiederholung, Verspätung
struct Trouble { const char* name; bool drop; int64_t delay, copy; };
static const Trouble troubles[] = {
	{"verloren", true, 0, 0}, {"doppelt", false, 0, 30 * US}, {"nach 3 ms noch einmal", false, 0, 3 * MS}, {"nach 9 ms noch einmal", false, 0, 9 * MS},
	{"300 us zu spät", false, 300 * US, 0}, {"1,2 ms zu spät", false, 1200 * US, 0}, {"2,5 ms zu spät", false, 2500 * US, 0}, {"6 ms zu spät", false, 6 * MS, 0}};

static void connectWithTrouble(int position, const Trouble& t)
{
	start(600);
	int first = -1;
	bool hit = false;
	net::fault = [&](Packet& p)
	{
		if (first < 0) first = p.number;
		if (p.number - first != position) return;
		hit = true;
		p.drop = t.drop;
		p.delay = t.delay;
		if (t.copy) p.copies.push_back(t.copy);
	};
	const int n = tryConnect();
	// längster Weg: Zeitlimit des Boards nach verlorener Bestätigung (7), Stepgen läuft aus (2), dazu zweimal 3 Zyklen Verbinden
	CHECK((n > 0) && (n <= 15), "verbunden nach %d Zyklen: %s", n, net::lastMessage().c_str());
	CHECK(allSteps() == 0, "Schritte beim Verbinden");
	speed(40, 25, -60);
	cycles(200);
	CHECK(hit, "Paket %d kam nie", position);
	restAndCompare();
}

static void operationWithTrouble(unsigned seed)
{
	running((int)(seed * 97 % 1000), true);
	net::random.seed(seed);
	std::mt19937 r(seed);
	int inRow[2] = {0, 0}, faults = 0;		// je Paketart höchstens 2 Zyklen in Folge ohne Antwort, ab 3 trennt die HAL zu Recht
	bool missed[2] = {false, false}, hit[2] = {false, false};
	net::fault = [&](Packet& p)
	{
		const int kind = p.toBoard ? p.isWrite() : p.is(PRU_ACKNOWLEDGE) || p.is(PRU_ESTOP);
		if (p.toBoard)						// neuer Zyklus dieser Art
		{
			inRow[kind] = missed[kind] ? inRow[kind] + 1 : 0;
			missed[kind] = hit[kind] = false;
		}
		// Je Anfrage samt Antwort nur eine Störung: Das Board lehnt das zweite Exemplar eines WRITE ab. Fehlt dazu die
		// Bestätigung des ersten, sieht die HAL nur die Ablehnung und schaltet ab. Das ist sicher, aber kein Weiterlaufen.
		if (hit[kind] || (r() % 100 >= 8)) return;
		const unsigned what = r() % 4;
		if ((what < 2) && (inRow[kind] >= 2)) return;
		faults++;
		hit[kind] = true;
		missed[kind] = what < 2;
		if (what == 0) p.drop = true;
		if (what == 1) p.delay = (int64_t)(300 + r() % 4000) * US;
		if (what == 2) p.copies.push_back((int64_t)(r() % 5000) * US);
		if (what == 3) p.copies.push_back((int64_t)(r() % 200) * US);
	};
	for (int i = 0; i < 12; i++)
	{
		speed((int)(r() % 81) - 40, (int)(r() % 81) - 40, (int)(r() % 161) - 80);
		cycles(250);
		if (!hal->status) break;
	}
	CHECK(hal->status && (net::releases == 1) && (lostSeen == 0), "Störungen einzelner Pakete trennen: %s", net::lastMessage().c_str());
	CHECK(faults > 300, "nur %d Störungen", faults);
	net::fault = nullptr;
	restAndCompare();
}

static void packets(void)
{
	for (const Trouble& t : troubles)
		for (int position = 0; position <= 14; position++)
			isolated(text("Paket %d %s", position, t.name), [&] { connectWithTrouble(position, t); });
	for (unsigned seed = 1; seed <= 24; seed++) isolated(text("Betrieb mit Störungen, Zufall %u", seed), [=] { operationWithTrouble(seed); });
}

// ---------------------------------------------------------------- 6 Gesperrtes Board
static void lockedFromStart(int reason, int module, const char* message)
{
	fw::Start s{0xB0071D01U};
	if (reason == LOCK_NO_BOOT_ID) s.bootId = 0;	// die Sperre setzt comms->start() selbst
	else s.lockReason = (uint8_t)reason, s.lockModule = (uint8_t)module;
	start(200, s);
	speed(40, 25, -60);
	for (int i = 0; i < 3; i++)
	{
		CHECK(!tryConnect(), "gesperrtes Board: status = 1");
		CHECK(net::said("board locked until restart") && net::said(message) && net::said(text("(reason %d, module %d)", reason, module).c_str()),
			  "Meldung: %s", net::lastMessage().c_str());
		CHECK(net::messages.size() == 1, "%zu Meldungen", net::messages.size());
		CHECK(hal->boardLocked && (hal->boardState == BOARD_LOCKED) && (hal->lockReason == (uint32_t)reason) && (hal->lockModule == (uint32_t)module),
			  "Grund %u, Modul %u", (unsigned)hal->lockReason, (unsigned)hal->lockModule);
		CHECK((hal->configError == (reason <= 9)) && !hal->versionError, "config-error %d", (int)hal->configError);
	}
	CHECK((net::sentStops + net::sentEnables == 0) && (net::releases == 0) && boardIdle() && (allSteps() == 0), "WRITE an ein gesperrtes Board");

	// neue Konfiguration, Neustart: die Sperre ist weg
	hal->enable = false;
	net::restart({0x22222222U, RESET_UPLOAD_STORED}, 300 * MS, 2 * MS);
	cycles(400);
	reconnect(reason == LOCK_NO_BOOT_ID ? 1 : 2);	// ohne Kennung gab es noch keinen Kontakt, sonst zählt der Neustart
	CHECK(!hal->boardLocked && !hal->configError && (hal->lockReason == 0) && (hal->lockModule == 0), "Sperre wird noch gemeldet");
}

// Sperre im Betrieb, zu jeder Zeit im Zyklus
static void lockedWhileRunning(int atUs, bool moving)
{
	running(200, moving);
	net::at(nextCycle + atUs * US, [] { comms->lock(LOCK_UPLOAD); net::observe('X'); });
	cycles(2);
	CHECK(!hal->status && boardIdle() && (net::endedBy == 'X'), "nicht abgeschaltet");
	CHECK(net::said("board locked until restart: configuration upload (reason 17, module 0)") || net::said("the board has rejected a command"),
		  "Meldung: %s", net::lastMessage().c_str());
	CHECK(hal->positionLost == moving, "position-lost %d %s", (int)hal->positionLost, how(moving));
	const int64_t steps = allSteps();
	cycles(1000);
	CHECK(!tryConnect() && net::said("board locked until restart: configuration upload (reason 17, module 0)"), "Meldung: %s", net::lastMessage().c_str());
	CHECK((hal->lockReason == LOCK_UPLOAD) && !hal->configError && (allSteps() == steps) && boardIdle(), "Grund %u", (unsigned)hal->lockReason);
}

static void locks(void)
{
	static const struct { int reason, module; const char* message; } all[] = {
		{1, 0, "not valid JSON"}, {2, 0, "too big"}, {3, 0, "default loaded"}, {4, 0, "safe mode"}, {5, 0, "thread"}, {6, 2, "Type"},
		{7, 4, "invalid value in a module"}, {8, 3, "encoder"}, {9, 5, "used twice"}, {16, 0, "no watchdog"}, {17, 0, "upload"},
		{18, 0, "no boot ID"}, {19, 0, "does not stop"}};
	for (const auto& l : all) isolated(text("Grund %d", l.reason), [&] { lockedFromStart(l.reason, l.module, l.message); });
	for (bool moving : {true, false})
		for (int at = 0; at < 1000; at += 60) isolated(text("Sperre %d us im Zyklus, %s", at, how(moving)), [=] { lockedWhileRunning(at, moving); });
}

// ---------------------------------------------------------------- 7 Falsche Version auf einer Seite
// Die Stelle im Paket ist der Vertrag beider Seiten, deshalb hier als Zahl.
enum Side { READ_VERSION, DATA_VERSION, WRITE_VERSION, READ_SHORT, WRITE_SHORT };
static const char* const sideNames[] = {"READ", "DATA", "WRITE", "READ ohne Version", "WRITE zu kurz"};
static bool changeVersion(Packet& p, Side side, int version)
{
	if ((side == READ_VERSION) && p.is(PRU_READ)) p.data[5] = (uint8_t)version;
	else if ((side == DATA_VERSION) && !p.toBoard && (p.data.size() == 64)) p.data[51] = (uint8_t)version;
	else if ((side == WRITE_VERSION) && p.isWrite()) p.data[50] = (uint8_t)version;
	else if ((side == READ_SHORT) && p.is(PRU_READ)) p.data.resize(5);
	else if ((side == WRITE_SHORT) && p.isWrite()) p.data.resize(60);
	else return false;
	return true;
}

static void versionFromStart(Side side, int version)
{
	start(450);
	int changed = 0;
	net::fault = [&](Packet& p) { changed += changeVersion(p, side, version); };
	speed(40, 25, -60);
	for (int i = 0; i < 3; i++)
	{
		CHECK(!tryConnect(), "status = 1 trotz falscher Version");
		CHECK(hal->versionError == (side == DATA_VERSION), "version-error %d", (int)hal->versionError);
		if (side == DATA_VERSION)
			CHECK(net::said(text("firmware too %s (protocol %d, this component 1)", version ? "new" : "old", version).c_str()), "Meldung: %s", net::lastMessage().c_str());
		else CHECK(net::said("the board does not accept the release (state 1)"), "Meldung: %s", net::lastMessage().c_str());
		CHECK(net::messages.size() == 1, "%zu Meldungen", net::messages.size());
	}
	CHECK((changed >= 3) && (net::releases == 0) && (net::accepted == 0) && boardIdle() && (allSteps() == 0), "Board: %d WRITEs angenommen", net::accepted);
	if ((side != WRITE_VERSION) && (side != WRITE_SHORT)) CHECK(net::sentStops + net::sentEnables == 0, "WRITE trotz falscher Version");
	net::fault = nullptr;
	connected();							// beide wieder gleich
	CHECK(!hal->versionError, "version-error bleibt stehen");
}

static void versionWhileRunning(Side side, int version)
{
	running(450, true);
	net::fault = [&](Packet& p) { changeVersion(p, side, version); };
	const int64_t begin = net::now;
	cycles(1);
	CHECK(!hal->status && hal->positionLost, "status = %d: %s", (int)hal->status, net::lastMessage().c_str());
	cycles(10);
	CHECK(boardIdle() && (net::releaseEnd - begin <= LIMIT_MAX) && (lastStep() <= net::releaseEnd), "Board läuft weiter");
}

static void versions(void)
{
	for (Side side : {READ_VERSION, DATA_VERSION, WRITE_VERSION, READ_SHORT, WRITE_SHORT})
		for (int version : {0, 2, 255})
		{
			if ((side >= READ_SHORT) && (version != 0)) continue;
			isolated(text("Version %d in %s", version, sideNames[side]), [=] { versionFromStart(side, version); });
			isolated(text("Version %d in %s, in Fahrt", version, sideNames[side]), [=] { versionWhileRunning(side, version); });
		}
}

// ---------------------------------------------------------------- 8 Überlauf der Freigabenummer, lange Laufzeit
static void manyReleases(void)
{
	start(700);
	std::map<int, std::vector<uint8_t>> seen;		// je Nummer das erste WRITE mit Werten
	std::vector<uint8_t> values;
	net::fault = [&](Packet& p) { if (p.enables() && hal->status && values.empty()) values = p.data; };
	int replayed = 0;
	for (int i = 0; (i < 600) && (checksFailed == 0); i++)
	{
		txData_t d;
		comms->getState(d);
		CHECK(d.releaseId == (uint8_t)i, "Freigabenummer %d nach %d Freigaben", d.releaseId, i);
		values.clear();
		connected(6);								// nach dem Abschalten steht der Stepgen erst nach 2 ms
		cycles(3);
		CHECK(!values.empty() && (values[56] == (uint8_t)i) && (net::releases == i + 1), "Freigabe %d mit Nummer %d", i, values.empty() ? -1 : values[56]);

		// WRITE derselben Nummer, 256 Freigaben alt
		if (seen.count((uint8_t)i))
		{
			const int accepted = net::accepted;
			net::boardReceives({true, 0, seen[(uint8_t)i]});
			CHECK(net::accepted == accepted, "WRITE von vor 256 Freigaben wirkt");
			replayed++;
		}
		seen[(uint8_t)i] = values;
		hal->enable = false;
		cycles(2);
		CHECK(boardIdle() && (net::endedBy == 'W'), "nicht mit dem Nullkommando aus");
	}
	CHECK((replayed > 300) && (lostSeen == 0), "%d alte WRITEs, position-lost %d", replayed, lostSeen);
	connected(6);
	speed(40, 25, -60);
	cycles(300);
	restAndCompare();
}

static void longRun(int ppm, bool losses)
{
	net::ppm = ppm;
	jitterUs = 150;
	start(0, {0xB0071D01U}, 0xFFFFFFFFU - 20000U);	// writeNo läuft nach 20 s über
	connected();
	homeAll();
	net::messages.clear();
	int64_t cycleNo = 0;
	if (losses) net::fault = [&](Packet& p)		// alle 50 ms fehlen zwei aufeinanderfolgende WRITEs, dazwischen zwei READs
	{
		const int64_t phase = cycleNo % 50;
		if (p.toBoard && (p.isWrite() ? (phase == 10 || phase == 11) : (phase == 30 || phase == 31))) p.drop = true;
	};
	const uint32_t first = rxData.writeNo;
	std::mt19937 r(3);
	for (; (cycleNo < 60000) && hal->status; cycleNo++)
	{
		if (cycleNo % 500 == 0) speed((int)(r() % 81) - 40, (int)(r() % 81) - 40, (int)(r() % 161) - 80);
		cycle();
	}
	CHECK(hal->status && (net::releases == 1) && net::messages.empty() && (lostSeen == 0), "falsche Auslösung nach %lld ms: %s", (long long)cycleNo,
		  net::lastMessage().c_str());
	CHECK(rxData.writeNo < first, "writeNo nicht übergelaufen: %u", (unsigned)rxData.writeNo);
	net::fault = nullptr;
	restAndCompare();
	CHECK(net::messages.empty(), "Meldung: %s", net::lastMessage().c_str());
}

static void endurance(void)
{
	isolated("600 Freigaben", manyReleases);
	for (int ppm : {-2000, -200, 0, 200, 2000})
		for (bool losses : {false, true}) isolated(text("60 s, Uhr des Boards %+d ppm langsamer%s", ppm, losses ? ", Verluste" : ""), [=] { longRun(ppm, losses); });
}

int main(int argc, char** argv)
{
	static const struct { const char* name; void (*run)(void); } cases[] = {{"fahrt", drive}, {"neustart", restarts}, {"abbruch", breaks},
		{"enable", disables}, {"pakete", packets}, {"gesperrt", locks}, {"version", versions}, {"dauerlauf", endurance}};
	for (const auto& c : cases)
	{
		if ((argc < 2) || strcmp(argv[1], c.name)) continue;
		c.run();
		return result();
	}
	INFO("unbekannter Fall %s", (argc > 1) ? argv[1] : "");
	return 1;
}
