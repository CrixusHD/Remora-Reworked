// LinuxCNC um die HAL-Komponente herum: Pins, Servo-Thread, Bahn, halui. Dazu Regeln, die in jedem Fall gelten.
// Nur in test_gemeinsam.cpp einbinden.
#pragma once
#include <cmath>
#include "fakes/edges.h"
#include "netz.h"

constexpr int AXES = 3;						// verdrahtet sind die Achsen 0 bis 2

// das Exemplar der Komponente, mit dem LinuxCNC gerade läuft
struct Component
{
	int (*load)(void);
	void* (*find)(const char*);
	void (*call)(const char*, long);
	void (*setWriteNo)(uint32_t);
};
static Component component = {halLoad, halFind, halCall, halSetWriteNo};

template <typename T> static volatile T& pin(const std::string& name) { return *(volatile T*)component.find(("remora." + name).c_str()); }

struct Joint
{
	const std::string n;
	volatile double &posCmd = pin<double>(n + "pos-cmd"), &posFb = pin<double>(n + "pos-fb"), &freqCmd = pin<double>(n + "freq-cmd");
	volatile double &scale = pin<double>(n + "scale"), &maxaccel = pin<double>(n + "maxaccel"), &pgain = pin<double>(n + "pgain");
	volatile int32_t& counts = pin<int32_t>(n + "counts");
	volatile bool &enable = pin<bool>(n + "enable"), &homed = pin<bool>(n + "homed");
	double x = 0, v = 0, target = 0;		// Bahn: Sollwert, Geschwindigkeit, Zielgeschwindigkeit
	explicit Joint(int i) : n("joint." + std::to_string(i) + ".") {}
};

struct Pins
{
	volatile bool &enable = pin<bool>("enable"), &reset = pin<bool>("reset"), &status = pin<bool>("status");
	volatile bool &motionEnabled = pin<bool>("motion-enabled");
	volatile bool &unhome = pin<bool>("unhome"), &positionLost = pin<bool>("position-lost");
	volatile bool &configError = pin<bool>("config-error"), &versionError = pin<bool>("version-error"), &boardLocked = pin<bool>("board-locked");
	volatile uint32_t &boardState = pin<uint32_t>("board-state"), &lockReason = pin<uint32_t>("lock-reason"), &lockModule = pin<uint32_t>("lock-module");
	volatile uint32_t &resetCause = pin<uint32_t>("reset-cause"), &lateFills = pin<uint32_t>("late-fills");
	Joint joint[JOINTS] = {Joint(0), Joint(1), Joint(2), Joint(3), Joint(4), Joint(5)};
};
static Pins* hal;

// Schritte und Richtung an den Klemmen, unabhängig von jeder Zählung
static EdgeRecorder motor[AXES] = {{16, 17, &net::now}, {18, 19, &net::now}, {20, 21, &net::now}};
static int64_t allSteps(void) { return motor[0].steps + motor[1].steps + motor[2].steps; }
static int64_t lastStep(void) { return std::max(motor[0].rise, std::max(motor[1].rise, motor[2].rise)); }

static std::function<void()> beforeWrite;	// ändert etwas zwischen read und write, wirkt einmal
static int jitterUs = 50;					// so viel später kann ein Servo-Zyklus des PCs beginnen
static int64_t nextCycle;
static int unhomeEdges, lostSeen;			// Impulse an remora.unhome, Zyklen mit position-lost
static int notReleased, statusAlone;		// Zyklen in Folge: Board nicht frei, status = 1 ohne freies Board
static bool statusBefore;

static bool outputsOn(void) { return (GPIO2->DR & 6U) != 0U; }
static bool valuesTaken(void)
{
	for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++) if (rxData.rxBuffer[i] != 0U) return true;
	return false;
}

static void halui(void)						// fragt alle 20 ms ab
{
	static int age;
	static bool old;
	if (++age < 20) return;
	age = 0;
	if (hal->unhome && !old)
	{
		unhomeEdges++;
		CHECK(!hal->status, "Referenz wird bei status = 1 gelöscht");
		for (int j = 0; j < AXES; j++) hal->joint[j].homed = false;
	}
	old = hal->unhome;
}

// gilt in jedem Fall, geprüft am Ende jedes Servo-Zyklus
static void rules(void)
{
	notReleased = net::released ? 0 : notReleased + 1;
	statusAlone = (hal->status && !net::released) ? statusAlone + 1 : 0;
	if (net::powered && !net::released) CHECK(!valuesTaken(), "Board nicht frei, aber Werte in rxData");
	if (notReleased > 1) CHECK(!outputsOn(), "Board nicht frei, aber Ausgänge an");
	CHECK(statusAlone <= 3, "status = 1 seit %d Zyklen ohne freies Board", statusAlone);
	CHECK(hal->enable || !hal->status, "status = 1 bei enable = 0");
	if (hal->status && !statusBefore)
	{
		CHECK(net::released, "status = 1, Board nicht frei");
		CHECK(!hal->positionLost, "status = 1 bei position-lost");
	}
	statusBefore = hal->status;
	lostSeen += hal->positionLost;
	for (const EdgeRecorder& m : motor) CHECK(m.dirWhileHigh == 0, "Richtungswechsel während eines Schrittpulses");
}

// joint.N.amp-enable-out und motion.motion-enabled: „Maschine ein“ geht erst bei status = 1. Weg nimmt LinuxCNC die Freigabe später, hier bis zu press()
static void ampsOn(void)
{
	for (int i = 0; i < JOINTS; i++)
	{
		CHECK(!hal->joint[i].enable, "status = 1, obwohl Achse %d schon freigegeben ist", i);
		if (i < AXES) hal->joint[i].enable = true;
	}
	CHECK(!hal->motionEnabled, "status = 1, obwohl motion-enabled schon 1 ist");
	hal->motionEnabled = true;
}

static void cycle(void)						// ein Servo-Zyklus des PCs, Takt des PCs = simulierte Zeit
{
	net::advanceTo(nextCycle + (jitterUs ? (int64_t)(net::random() % (uint32_t)jitterUs) * net::US : 0));
	component.call("remora.read", net::MS);
	if (hal->status && !statusBefore) ampsOn();
	for (int i = 0; i < AXES; i++)
	{
		Joint& j = hal->joint[i];
		if (!hal->status) { j.v = 0; j.x = j.posFb; }		// Maschine aus: Sollwert folgt dem Istwert
		else j.v += std::max(-0.6, std::min(0.6, j.target - j.v));
		j.x += j.v * 0.001;
		j.posCmd = j.x;
	}
	component.call("remora.update-freq", net::MS);
	if (beforeWrite) { const std::function<void()> f = beforeWrite; beforeWrite = nullptr; f(); }
	component.call("remora.write", net::MS);
	halui();
	nextCycle += net::MS;
	CHECK(net::now < nextCycle, "read und write dauern länger als ein Servo-Zyklus");
	net::advanceTo(nextCycle);
	rules();
}
static void cycles(int n) { while (n-- > 0) cycle(); }

static void speed(double x, double y, double z)
{
	hal->joint[0].target = x;
	hal->joint[1].target = y;
	hal->joint[2].target = z;
}

// LinuxCNC startet: Komponente laden, Pins verbinden, 20 Zyklen ohne „Notaus lösen“
static void startLinuxcnc(uint32_t writeNo)
{
	const int packets = net::number;
	CHECK(component.load() == 0, "HAL-Komponente lädt nicht: %s", net::lastMessage().c_str());
	component.setWriteNo(writeNo);
	hal = new Pins();
	net::halStatus = &hal->status;
	net::countSteps = allSteps;
	static const double scale[AXES] = {320, -320, 100};
	for (int i = 0; i < AXES; i++)
	{
		Joint& j = hal->joint[i];
		j.scale = scale[i];
		j.maxaccel = 700;
		j.pgain = 50;
	}
	pin<bool>("output.00") = true;			// dürfen erst nach der Freigabe wirken
	pin<bool>("output.15") = true;
	pin<double>("SP.0") = 1234.5;
	hal->enable = true;
	cycles(20);
	CHECK((net::number == packets) && !hal->status && !outputsOn(), "ohne reset schon %d Pakete", net::number - packets);
}

// beide Seiten einschalten; das Board steht offset später im Servo-Takt als der PC
static void start(int offsetUs, const fw::Start& board = {0xB0071D01U}, uint32_t writeNo = 0)
{
	net::advanceTo(offsetUs * net::US);
	net::boot(board);
	nextCycle = net::now - offsetUs * net::US + 2 * net::MS;
	startLinuxcnc(writeNo);
}

// LinuxCNC beendet (oder abgestürzt) und nach pauseMs neu gestartet, das Board läuft weiter. Geht einmal je Prozess.
static void restartLinuxcnc(int pauseMs)
{
	net::advanceTo(nextCycle + pauseMs * net::MS);
	nextCycle = net::now + net::MS;
	net::toPc.clear();						// der alte Socket ist zu
	net::messages.clear();
	component = {halLoadNeu, halFindNeu, halCallNeu, halSetWriteNoNeu};
	statusBefore = false;
	startLinuxcnc(0);
}

// „Notaus lösen“: neue Flanke an reset, der nächste Zyklus ist der erste mit reset = 1
static void press(void)
{
	hal->enable = true;
	if (!hal->status) for (Joint& j : hal->joint) j.enable = false;		// seit dem Ende der Freigabe längst gesperrt
	if (!hal->status) hal->motionEnabled = false;
	hal->reset = false;
	cycle();
	net::messages.clear();
	hal->reset = true;
}
// Zyklen bis status = 1, 0 = nicht verbunden
static int tryConnect(int limit = 60)
{
	press();
	for (int i = 1; i <= limit; i++)
	{
		cycle();
		if (hal->status) return i;
	}
	return 0;
}
static void connected(int limit = 4)
{
	const int n = tryConnect();
	CHECK((n > 0) && (n <= limit), "verbunden nach %d Zyklen: %s", n, net::lastMessage().c_str());
	CHECK(hal->boardState == BOARD_RELEASED, "board-state %u", (unsigned)hal->boardState);
}
static void homeAll(void) { for (int i = 0; i < AXES; i++) hal->joint[i].homed = true; }

// anhalten und ausregeln, dann muss die HAL genau so viele Schritte kennen wie die Klemmen ausgegeben haben
struct Zero { int64_t motor[AXES]; int32_t counts[AXES]; };
static Zero zero(void)
{
	Zero z;
	for (int i = 0; i < AXES; i++) z.motor[i] = motor[i].position, z.counts[i] = hal->joint[i].counts;
	return z;
}
static void restAndCompare(const Zero& z = {})
{
	speed(0, 0, 0);
	cycles(700);
	CHECK(hal->status, "Verbindung verloren: %s", net::lastMessage().c_str());
	for (int i = 0; i < AXES; i++)
	{
		const Joint& j = hal->joint[i];
		const int64_t steps = motor[i].position - z.motor[i];
		CHECK(j.counts - z.counts[i] == steps, "Achse %d: HAL %d, Klemmen %lld Schritte", i, j.counts - z.counts[i], (long long)steps);
		CHECK(std::fabs(j.x - j.posFb) <= 1.5 / std::fabs(j.scale), "Achse %d: Soll %.4f, Ist %.4f", i, j.x, (double)j.posFb);
	}
}
