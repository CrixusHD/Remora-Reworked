// Unveränderte Komponente remora-eth-3.0.c mit echten LinuxCNC-Headern gegen ein einfaches Board-Modell. HAL-Funktionen
// und Sockets sind Attrappen, es wird nichts gesendet. Das Modell folgt dem Protokollentwurf t2, Abschnitte 1 und 2.
// Aufruf: test_hal gruen | verbinden | position | C-1 | C-6 | C-7 | C-8 | C-15 | C-16 | C-22 | C-23 | C-23b | P2-1
#include "hal_attrappe.h"

#define PERIOD 1000000					// Servo-Zyklus in ns

// ---------------------------------------------------------------- Board-Modell
enum { MSG_READ = 0x72656164, MSG_WRITE = 0x77726974, MSG_DATA = 0x64617461, MSG_ACK = 0x61636b6e, MSG_ESTOP = 0x65737470 };
enum { WAITING = 1, READY = 2, RELEASED = 3, LOCKED = 4 };

static uint8_t queue[8][64];
static int queueLen[8], queued;
static struct
{
	double	position;					// ausgegebene Schritte Achse 0
	double	maxHz;
	int32_t speed;						// letzter Befehl
	uint8_t enable;
	int		age;						// Servo-Takte seit dem letzten gültigen WRITE
	uint32_t inputs;
	uint16_t mpgInputs;
	float	variable[4];
	int		version, state;				// Version 0: Stand vor t2, prüft nichts
	uint32_t bootId, writeNo;
	uint8_t releaseId, lockReason, lockModule, resetCause, lateFills;
} board = {.version = 1, .state = WAITING, .bootId = 0x89abcdef, .releaseId = 254, .resetCause = 1};
static int dropRead, dropWrite;			// so viele Anfragen gehen verloren
static int linkUp = 1, wrongSeq, wrongAck, noSeqEcho;
static int neverReady;						// DMA-Stepgen hält nicht an: Nullkommando wird abgelehnt
static int staleFirst;						// vor jeder richtigen Antwort kommt noch eine veraltete
static int staleEstop;						// vor jeder richtigen Antwort kommt ein fremdes PRU_ESTOP
static int loseTransfer = -1, transfers;	// genau dieses Paket geht verloren (Anfragen und Antworten durchgezählt)
static int reads, writes, stops, lastLen;	// angekommene Anfragen; stops: WRITE ohne Freigabe
static char sent[4096];						// abgeschickt: R = READ, N = WRITE ohne Freigabe, E = WRITE mit Freigabe
static int sentCount;
static uint32_t lastWriteNo;
static uint8_t lastWrite[64], lastRead[64];

static int lost(void) { return !linkUp || (transfers++ == loseTransfer); }

static void answer(const void* packet, int len)
{
	if (queued == 8) return;
	memcpy(queue[queued], packet, len);
	queueLen[queued++] = len;
}

static void put(uint8_t* packet, int offset, const void* value, int len) { memcpy(packet + offset, value, len); }

static void endRelease(void)
{
	board.speed = 0;
	board.enable = 0;
	board.releaseId++;
	board.state = WAITING;
}
static void restart(uint32_t bootId, int cause)
{
	board.position = 0;
	board.speed = 0;
	board.enable = 0;
	board.releaseId = 1;
	board.state = WAITING;
	board.bootId = bootId;
	board.resetCause = cause;
	board.lockReason = board.lockModule = 0;
}

static int acceptWrite(const uint8_t* p, int n)	// Tabelle in Abschnitt 2 des Entwurfs
{
	uint32_t bootId, writeNo;
	memcpy(&bootId, p + 52, 4);
	memcpy(&writeNo, p + 57, 4);
	if ((n < 61) || (p[50] != 1) || (bootId != board.bootId) || (p[56] != board.releaseId) || (board.state == LOCKED)) return 0;
	const int release = p[51] & 1;
	if (board.state == WAITING)
	{
		if (release || neverReady) return 0;
		board.state = READY;
	}
	else
	{
		if ((int32_t)(writeNo - board.writeNo) <= 0) return 0;
		if (board.state == READY) { if (release) board.state = RELEASED; }
		else if (!release) endRelease();
		else
		{
			memcpy(&board.speed, p + 4, 4);
			board.enable = p[44];
		}
	}
	board.writeNo = writeNo;
	board.age = 0;
	return 1;
}

static int statusNow(void);
static void (*beforeReply)(void);		// ändert etwas, während die Komponente auf die Antwort wartet, wirkt einmal
static void checkWrite(const uint8_t* p)			// gilt für jedes abgeschickte WRITE
{
	uint32_t no;
	memcpy(&no, p + 57, 4);
	CHECK(no == lastWriteNo + 1, "writeNo %u nach %u", no, lastWriteNo);
	lastWriteNo = no;
	CHECK((p[50] == 1) && ((p[51] & 0xfe) == 0), "WRITE: Version %d, flags 0x%02x", p[50], p[51]);
	CHECK((p[61] | p[62] | p[63]) == 0, "freie Bytes im WRITE nicht 0");
	if ((p[51] & 1) && statusNow()) return;	// Werte nur bei status = 1
	for (int i = 4; i < 49; i++) CHECK(p[i] == 0, "Wert 0x%02x an Stelle %d in einem WRITE ohne status = 1", p[i], i);
}

static ssize_t boardSend(int s, const void* data, size_t n, int flags)
{
	const uint8_t* p = data;
	int32_t header;
	uint8_t reply[64] = {0};
	CHECK((n == 6) || (n == 64), "Paket mit %zu Byte", n);
	if ((n != 6) && (n != 64)) return n;
	memcpy(&header, p, 4);
	if (sentCount < (int)sizeof(sent) - 1) sent[sentCount] = (header == MSG_READ) ? 'R' : (p[51] & 1) ? 'E' : 'N';
	sentCount++;						// zählt weiter, auch wenn sent voll ist
	if (header == MSG_WRITE) checkWrite(p);
	if (beforeReply) { beforeReply(); beforeReply = NULL; }
	if (lost()) return n;
	if (header == MSG_READ)
	{
		if (dropRead) { dropRead--; return n; }
		reads++;
		lastLen = n;
		memcpy(lastRead, p, n);
		header = (board.version && ((board.state == LOCKED) || (p[5] != board.version))) ? MSG_ESTOP : MSG_DATA;
		put(reply, 0, &header, 4);
		const int32_t steps = (int32_t)(int64_t)floor(board.position);
		put(reply, 4, &steps, 4);
		put(reply, 28, board.variable, 16);
		put(reply, 44, &board.inputs, 4);
		put(reply, 48, &board.mpgInputs, 2);
		reply[50] = noSeqEcho ? 0 : (uint8_t)(p[4] + wrongSeq);
		if (board.version)
		{
			reply[51] = board.version;
			put(reply, 52, &board.bootId, 4);
			reply[56] = board.releaseId;
			reply[57] = board.state;
			reply[58] = board.lockReason;
			reply[59] = board.lockModule;
			reply[60] = board.resetCause;
			reply[61] = board.lateFills;
		}
		if (staleFirst)
		{
			uint8_t stale[64];
			const int32_t old = steps - 50;
			memcpy(stale, reply, 64);
			memcpy(stale + 4, &old, 4);
			stale[50]--;
			answer(stale, 64);
		}
		if (staleEstop)
		{
			uint8_t stale[64];
			header = MSG_ESTOP;
			memcpy(stale, reply, 64);
			memcpy(stale, &header, 4);
			stale[50]--;
			stale[57] = LOCKED;
			answer(stale, 64);
			stale[4] = p[4];					// Bestätigung mit zufällig passender Nummer, aber falscher Länge
			answer(stale, 5);
		}
		if (!lost()) answer(reply, 64);
	}
	else if (header == MSG_WRITE)
	{
		if (dropWrite) { dropWrite--; return n; }
		CHECK(board.version == 1, "WRITE an eine Firmware mit Version %d", board.version);
		writes++;
		stops += !(p[51] & 1);
		lastLen = n;
		memcpy(lastWrite, p, n);
		header = acceptWrite(p, n) ? MSG_ACK : MSG_ESTOP;
		memcpy(reply, &header, 4);
		reply[4] = (uint8_t)(p[49] + wrongSeq + wrongAck);
		if (staleFirst)
		{
			uint8_t stale[64];
			memcpy(stale, reply, 64);
			stale[4]--;
			answer(stale, 5);
		}
		if (staleEstop)
		{
			uint8_t stale[64] = {0};
			header = MSG_ESTOP;
			memcpy(stale, &header, 4);
			stale[4] = p[49] - 1;
			answer(stale, 5);
			stale[4] = p[49];					// verspätete Antwort auf READ, das unterste Byte der Position passt zufällig
			answer(stale, 64);
		}
		if (!lost()) answer(reply, 5);
	}
	else CHECK(0, "unbekanntes Paket 0x%08x", header);
	return n;
}

static ssize_t boardRecv(int s, void* data, size_t n, int flags)
{
	if (!queued) return -1;
	const int len = (queueLen[0] < (int)n) ? queueLen[0] : (int)n;	// ein zu langes Datagramm wird abgeschnitten
	memcpy(data, queue[0], len);
	queued--;
	memmove(queue, queue + 1, sizeof(queue) - sizeof(queue[0]));
	memmove(queueLen, queueLen + 1, sizeof(queueLen) - sizeof(queueLen[0]));
	return len;
}

#define send boardSend
#define recv boardRecv
#include "../../LinuxCNC/components/Remora-eth/remora-eth-3.0.c"
#undef send
#undef recv

// ---------------------------------------------------------------- Ablauf
static int statusNow(void) { return *data->status; }
static int wired;						// remora.unhome und remora.joint.N.homed verdrahtet: halui fragt alle 20 ms ab
static int haluiAge, haluiOld, unhomeEdges;
static void (*beforeWrite)(void);		// ändert etwas zwischen read und write, wirkt einmal
static void (*beforeFreq)(void);			// ebenso zwischen read und update-freq
static int machineOff;					// „Maschine aus“ bei status = 1: LinuxCNC setzt motor-pos-cmd in jedem Zyklus auf motor-pos-fb (control.c, EMCMOT_MOTION_DISABLED)
static int maxPrints;					// meiste Meldungen in einem Zyklus
static uint32_t machineJoints = 1;		// Achsen, die LinuxCNC mit „Maschine ein“ freigibt
static uint32_t fixedJoints;			// enable hängt nicht an amp-enable-out, sondern steht fest: LinuxCNC nimmt es nicht weg
static int motionWired = 1;				// HAL-Zeile motion.motion-enabled => remora.motion-enabled vorhanden

// joint.N.amp-enable-out und motion.motion-enabled wechseln in LinuxCNC immer im selben Takt (control.c, set_operating_mode())
static void ampsOn(void)
{
	for (int i = 0; i < JOINTS; i++) if (machineJoints & (1U << i)) *data->stepperEnable[i] = 1;
	if (motionWired) *data->motionEnabled = 1;
}
static void ampsOff(void)
{
	for (int i = 0; i < JOINTS; i++) if (!(fixedJoints & (1U << i))) *data->stepperEnable[i] = 0;
	*data->motionEnabled = 0;
}

// „Maschine ein“ geht erst bei status = 1. Weg nimmt LinuxCNC die Freigabe mit machineOff, sonst später, hier bis zu press()
static void motionController(void)
{
	static int statusOld;
	if (*data->status && !statusOld)
	{
		for (int i = 0; i < JOINTS; i++) CHECK(!*data->stepperEnable[i], "status = 1, obwohl Achse %d schon freigegeben ist", i);
		CHECK(!*data->motionEnabled, "status = 1, obwohl motion-enabled schon 1 ist");
		ampsOn();
	}
	statusOld = *data->status;
	if (machineOff) ampsOff();
}

static void halui(void)
{
	if (++haluiAge < 20) return;
	haluiAge = 0;
	if (*data->unhome && !haluiOld)
	{
		unhomeEdges++;
		CHECK(!*data->status, "Referenz wird bei status = 1 gelöscht");
		if (wired) for (int i = 0; i < JOINTS; i++) *data->homed[i] = 0;
	}
	haluiOld = *data->unhome;
}

static void cycle(double command)		// ein Servo-Zyklus von LinuxCNC und 1 ms Board
{
	const long long start = now;
	const int printsBefore = prints;
	*data->pos_cmd[0] = command;
	pru_read(data, PERIOD);
	motionController();
	if (machineOff) *data->pos_cmd[0] = *data->pos_fb[0];
	CHECK(now - start <= 1000LL * reply_timeout_us + 10000, "read wartet %lld us", (now - start) / 1000);
	const long long middle = now;
	if (beforeFreq) { beforeFreq(); beforeFreq = NULL; }
	update_freq(data, PERIOD);
	if (beforeWrite) { beforeWrite(); beforeWrite = NULL; }
	pru_write(data, PERIOD);
	CHECK(now - middle <= 1000LL * reply_timeout_us + 10000, "write wartet %lld us", (now - middle) / 1000);
	if (((board.state == READY) || (board.state == RELEASED)) && (++board.age > 5)) endRelease();	// Zeitlimit der Firmware
	double hz = (board.state == RELEASED) ? board.speed : 0;
	if (hz > board.maxHz) hz = board.maxHz;
	if (hz < -board.maxHz) hz = -board.maxHz;
	if (board.enable & 1) board.position += hz * 0.001;
	halui();
	if (prints - printsBefore > maxPrints) maxPrints = prints - printsBefore;
	now = start + 1000000;
}
static void cycles(int n, double command) { while (n-- > 0) cycle(command); }

static void start(double scale, double accel, double p)
{
	board.maxHz = 500000;
	PRU_base_freq = 500000;
	CHECK(rtapi_app_main() == 0, "rtapi_app_main() schlägt fehl");
	data->pos_scale[0] = scale;
	data->maxaccel[0] = accel;
	*data->pgain[0] = p;
	*data->ff1gain[0] = 1;
	*data->enable = 1;
	*data->reset = 1;
	prints = 0;
}
static void connected(void)
{
	cycles(10, 0);
	CHECK(*data->status, "keine Verbindung: %s", lastText);
	prints = 0;
}
static void resetEdge(double command)	// neue Flanke an reset, der nächste Zyklus ist der erste mit reset = 1
{
	*data->reset = 0;
	cycle(command);
	*data->reset = 1;
}
static void press(double command)		// Notaus lösen, LinuxCNC hat die Achsen seit dem Ende der Freigabe längst gesperrt
{
	*data->enable = 1;
	if (!*data->status) ampsOff();
	resetEdge(command);
}
static int contains(const char* part) { return strstr(lastText, part) != NULL; }

typedef struct { double x, maxError, minHz, maxHz; int constant, held; } rapid_t;
static rapid_t rapid(double vmax, double accel, int ms, int loseEvery)
{
	rapid_t r = {0, 0, 1e9, -1e9, 0, 0};
	double v = 0, lastFb = 0;
	for (int i = 1; i <= ms; i++)
	{
		v = fmin(v + accel * 0.001, vmax);
		r.x += v * 0.001;
		if (loseEvery && (i % loseEvery == 0)) dropRead = 1;
		cycle(r.x);
		r.maxError = fmax(r.maxError, fabs(r.x - *data->pos_fb[0]));
		if ((v >= vmax) && (i > ms * 2 / 3))
		{
			r.constant++;
			r.minHz = fmin(r.minHz, data->freq[0]);
			r.maxHz = fmax(r.maxHz, data->freq[0]);
			if (*data->pos_fb[0] == lastFb) r.held++;
		}
		lastFb = *data->pos_fb[0];
	}
	return r;
}

// ---------------------------------------------------------------- grüne Fälle
static void rapidMove(void)
{
	start(320, 660, 50);
	connected();
	const rapid_t r = rapid(66.667, 600, 1500, 0);
	CHECK(*data->status && (prints == 0), "status %d, %d Meldungen", (int)*data->status, prints);
	CHECK(r.maxError < 0.05, "Schleppfehler %.3f mm", r.maxError);
	CHECK((r.minHz > 21333 * 0.99) && (r.maxHz < 21333 * 1.01), "Frequenz %.0f bis %.0f statt 21333 Hz", r.minHz, r.maxHz);
	INFO("Eilgang 320 Schritte/mm, 66,7 mm/s: Schleppfehler %.3f mm, %.0f bis %.0f Hz", r.maxError, r.minHz, r.maxHz);
}

static void rapidNegativeScale(void)
{
	start(-320, 660, 50);
	connected();
	const rapid_t r = rapid(66.667, 600, 1500, 0);
	CHECK((r.maxError < 0.05) && (r.maxHz < -21000), "Schleppfehler %.3f mm, %.0f Hz", r.maxError, r.maxHz);
	CHECK(board.position < -20000, "Board bei %.0f Schritten", board.position);
}

static void rapidWithLoss(void)
{
	start(320, 660, 50);
	connected();
	const rapid_t r = rapid(66.667, 600, 1500, 20);
	CHECK(*data->status, "einzelne Paketverluste trennen die Verbindung");
	CHECK(r.maxError < 0.2, "Schleppfehler %.3f mm", r.maxError);
	INFO("jede 20. Antwort verloren: Schleppfehler %.3f mm", r.maxError);
}

static void lostReplies(void)
{
	start(320, 660, 50);
	connected();
	dropRead = 2;
	cycles(2, 0);
	CHECK(*data->status, "2 verlorene READ trennen schon");
	cycles(5, 0);
	dropWrite = 2;
	cycles(2, 0);
	CHECK(*data->status, "2 verlorene WRITE trennen schon");
	cycles(5, 0);
	// Lesen klappt, Schreiben nicht: darf nicht unbemerkt bleiben
	dropWrite = 3;
	cycles(3, 0);
	CHECK(!*data->status, "3 verlorene WRITE nicht erkannt");

	// getrennt: nichts senden, Regler nicht aufziehen; Wiederverbinden nur mit neuer Flanke an reset
	dropWrite = 0;
	const int before = sentCount, stopsBefore = stops;
	cycles(50, 5.0);
	CHECK((sentCount == before + 1) && (stops == stopsBefore + 1), "getrennt: %d Pakete statt eines Nullkommandos", sentCount - before);
	CHECK(data->freq[0] == 0.0, "Regler läuft ohne Verbindung auf %.0f Hz", data->freq[0]);
	*data->reset = 0;
	cycle(5.0);
	*data->reset = 1;
	ampsOff();
	machineJoints = 0;
	cycles(3, 5.0);						// Nullkommando, Freigabe, erster Befehl
	CHECK(*data->status, "neue Flanke an reset verbindet nicht");
	CHECK(board.speed == 0, "erster Befehl nach dem Verbinden: %d Hz", board.speed);

	dropRead = 3;
	cycles(3, 0);
	CHECK(!*data->status, "3 verlorene READ nicht erkannt");
}

static void wrongReplies(void)
{
	start(320, 660, 50);
	connected();
	board.position = 100;
	wrongSeq = -1;						// Antworten auf eine frühere Anfrage
	cycle(0);
	CHECK(*data->pos_fb[0] == 0.0, "veraltete Antwort übernommen: %.3f", *data->pos_fb[0]);
	cycles(2, 0);
	CHECK(!*data->status, "falsche Paketnummern trennen nicht");
}

static void wrongAcks(int offset)				// Lesen klappt, nur die Bestätigungen gehören zu früheren WRITE
{
	start(320, 660, 50);
	connected();
	for (int i = 0; i < 5; i++)			// einzeln trennt sie nicht, auch nicht mehrmals mit einer richtigen dazwischen
	{
		wrongAck = offset;
		cycle(0);
		wrongAck = 0;
		cycle(0);
		CHECK(*data->status, "einzelne veraltete Bestätigung %d trennt (Nummer %d)", i, offset);
	}
	wrongAck = offset;
	cycles(3, 0);
	CHECK(!*data->status, "veraltete Bestätigungen gelten als gültig (Nummer %d)", offset);
}
static void ackOfRead(void) { wrongAcks(-1); }			// Nummer des READ davor
static void ackOfLastWrite(void) { wrongAcks(-2); }		// Nummer des vorigen WRITE

static void lateReplies(void)			// veraltete Antwort zuerst, die richtige folgt rechtzeitig: muss übernommen werden
{
	start(320, 660, 50);
	connected();
	staleFirst = 1;
	board.position = 100;
	cycle(0);
	CHECK(fabs(*data->pos_fb[0] - 100.0 / 320) < 1e-6, "richtige Antwort nach einer veralteten nicht übernommen: %.4f mm", *data->pos_fb[0]);
	cycles(10, 0);
	CHECK(*data->status, "veraltete Antworten vor den richtigen trennen die Verbindung");
}

static void estopReply(void)
{
	start(320, 660, 50);
	connected();
	board.state = LOCKED;
	board.lockReason = 17;
	pru_read(data, PERIOD);
	CHECK(!*data->status, "Not-Halt des Boards nicht übernommen");

	// Board bleibt gesperrt (B-14, Upload): weder Weiterlaufen noch Zurücksetzen gibt frei, es geht kein WRITE mehr raus
	const int before = writes, readsBefore = reads;
	ampsOff();							// sonst lehnt die Komponente schon deshalb ab (C-23)
	for (int i = 0; i < 20; i++)
	{
		*data->reset = i & 1;
		cycles(3, 0);
		CHECK(!*data->status, "Durchgang %d: trotz Not-Halt des Boards freigegeben", i);
	}
	CHECK(writes == before, "%d WRITE trotz Not-Halt", writes - before);
	CHECK((reads == readsBefore + 10) && contains("board locked"), "%d READ bei 10 Versuchen: %s", reads - readsBefore, lastText);
	restart(4712, 5);
	*data->homed[0] = 0;
	cycles(500, 0);
	press(0); cycle(0);					// neue Kennung: erst die Referenz löschen
	CHECK(!*data->status && *data->positionLost, "Neustart des Boards nicht erkannt");
	press(0); cycles(3, 0);
	CHECK(*data->status, "nach dem Neustart des Boards lässt sich nicht freigeben");
}

static void packetContents(void)
{
	int32_t i32;
	uint32_t u32;
	float f;
	start(320, 0, 0);
	connected();
	const int on[] = {0, 3, 15};
	for (int i = 0; i < 3; i++) *data->outputs[on[i]] = 1;
	for (int i = 0; i < VARIABLES; i++) *data->setPoint[i] = 1.5 + i;
	*data->stepperEnable[5] = 1;
	board.inputs = 0x80000005U;
	board.mpgInputs = 0x0201;
	for (int i = 0; i < 4; i++) board.variable[i] = 2.5f + i;
	board.position = 77;
	for (int i = 0; i < JOINTS; i++) data->freq[i] = 1000.4 * (i + 1) * ((i & 1) ? -1 : 1);
	pru_write(data, PERIOD);

	CHECK(lastLen == 64, "WRITE hat %d Byte", lastLen);
	for (int i = 0; i < JOINTS; i++)
	{
		memcpy(&i32, lastWrite + 4 + 4 * i, 4);
		CHECK(i32 == (int32_t)lround(data->freq[i]), "Achse %d: %d Hz gesendet, Soll %.1f", i, i32, data->freq[i]);
	}
	for (int i = 0; i < 4; i++) { memcpy(&f, lastWrite + 28 + 4 * i, 4); CHECK(f == 1.5f + i, "setPoint %d: %f", i, f); }
	CHECK(lastWrite[44] == 0x21, "Freigaben 0x%02x", lastWrite[44]);
	memcpy(&u32, lastWrite + 45, 4);
	CHECK(u32 == 0x8009U, "Ausgänge 0x%08x", u32);

	const uint8_t seq = lastWrite[49];
	pru_read(data, PERIOD);
	CHECK((lastLen == 6) && (lastRead[4] == (uint8_t)(seq + 1)), "READ: %d Byte, Nummer %d nach %d", lastLen, lastRead[4], seq);
	CHECK((*data->count[0] == 77) && (fabs(*data->pos_fb[0] - 77.0 / 320) < 1e-12), "Position %d", (int)*data->count[0]);
	for (int i = 0; i < 4; i++) CHECK(*data->processVariable[i] == 2.5 + i, "PV %d: %f", i, *data->processVariable[i]);
	for (int i = 0; i < 32; i++)
	{
		const int level = (board.inputs >> i) & 1;
		CHECK((*data->inputs[i] == level) && (*data->inputs[i + 32] == !level), "Eingang %d", i);
	}
	for (int i = 0; i < NVMPG_INPUTS; i++) CHECK(*data->NVMPGinputs[i] == ((board.mpgInputs >> i) & 1), "MPG-Taste %d", i);
}

static void limitsAndEnable(void)
{
	start(320, 100, 50);				// 100 mm/s^2 = 32 Hz je ms
	data->maxvel[0] = 10;				// 3200 Hz
	connected();
	double last = 0;
	for (int i = 0; i < 500; i++)
	{
		cycle(1000);
		CHECK(data->freq[0] - last <= 32.001, "Beschleunigung %.1f Hz je ms statt 32", data->freq[0] - last);
		last = data->freq[0];
	}
	CHECK(fabs(last - 3200) < 0.01, "Geschwindigkeit %.1f Hz statt 3200", last);
	*data->stepperEnable[0] = 0;
	cycle(1000);
	CHECK((data->freq[0] == 0.0) && (board.speed == 0) && ((board.enable & 1) == 0), "Achse gesperrt: %d Hz, Freigabe 0x%x",
		  board.speed, board.enable);
}

static void scaleZeroWhileRunning(void)
{
	start(320, 0, 50);
	connected();
	data->pos_scale[0] = 0;
	cycle(0);							// schon pru_read() rechnet mit 1.0
	CHECK(isfinite(*data->pos_fb[0]) && (board.speed == 0), "Position %f, gesendet %d Hz", *data->pos_fb[0], board.speed);
	cycles(50, 1.0);
	CHECK((data->pos_scale[0] == 1.0) && isfinite(data->freq[0]) && isfinite(*data->pos_fb[0]),
		  "Skalierung %f, Frequenz %f, Position %f", data->pos_scale[0], data->freq[0], *data->pos_fb[0]);
}

// ---------------------------------------------------------------- Verbinden und Trennen, Abschnitt 3 des Entwurfs
static void (*isolatedCase)(void);
static void runCase(int unused) { isolatedCase(); }
#define ISOLATED(run, from, to) for (int v = (from); v <= (to); v++) isolated(#run, run, v)

static void connectSequence(void)
{
	start(320, 660, 50);
	for (int i = 0; i < DIGITAL_OUTPUTS; i++) *data->outputs[i] = 1;		// dürfen erst bei status = 1 hinausgehen
	for (int i = 0; i < VARIABLES; i++) *data->setPoint[i] = 5;
	board.position = 1234;
	cycles(2, 0);
	CHECK(!*data->status && !strcmp(sent, "RNRE"), "nach 2 Zyklen: status %d, gesendet %s", (int)*data->status, sent);
	CHECK((board.state == RELEASED) && (board.enable == 0), "Board: Zustand %d, Freigaben 0x%x", board.state, board.enable);
	*data->pos_cmd[0] = 1234.0 / 320;
	pru_read(data, PERIOD);
	CHECK(*data->status && (*data->count[0] == 1234) && (fabs(*data->pos_fb[0] - 1234.0 / 320) < 1e-12),
		  "3. READ: status %d, Position %d", (int)*data->status, (int)*data->count[0]);
	CHECK(!*data->positionLost, "erster Kontakt gilt als verlorene Position");
	motionController();
	pru_write(data, PERIOD);
	CHECK(!strcmp(sent, "RNRERE") && (board.enable == 1), "gesendet %s, Freigaben 0x%x", sent, board.enable);
	CHECK((lastRead[5] == 1) && !memcmp(lastWrite + 52, &board.bootId, 4) && (lastWrite[56] == board.releaseId) && (lastWrite[51] == 1),
		  "Version, Boot-Kennung oder Freigabenummer falsch");
	CHECK((prints == 1) && contains("connected"), "%d Meldungen, letzte: %s", prints, lastText);
	CHECK((*data->boardState == RELEASED) && (*data->resetCause == 1) && !*data->boardLocked && !*data->versionError, "Diagnose falsch");
}

static void loseOne(int which)			// 5 Austausche zum Verbinden, danach die ersten 3 in Betrieb
{
	start(320, 660, 50);
	loseTransfer = which;
	int at = 0;
	for (int i = 1; i <= 20; i++)
	{
		cycle(0);
		if (*data->status && !at) at = i;
		CHECK(!at || *data->status, "Paket %d verloren: in Zyklus %d wieder getrennt", which, i);
	}
	CHECK(transfers > which, "Paket %d nie gesendet", which);
	CHECK(at && (at <= 12), "Paket %d verloren: verbunden in Zyklus %d", which, at);
	CHECK((prints == 1) && !*data->positionLost, "%d Meldungen, position-lost %d", prints, (int)*data->positionLost);
}
static void loseEachPacket(void) { ISOLATED(loseOne, 0, 15); }

static void noAnswer(void)
{
	start(320, 660, 50);
	linkUp = 0;
	cycles(49, 0);
	CHECK((sentCount == 49) && (prints == 0), "nach 49 Zyklen: %d Pakete, %d Meldungen", sentCount, prints);
	cycles(200, 0);
	CHECK((sentCount == 50) && !strchr(sent, 'N') && !strchr(sent, 'E'), "%d Pakete, %s", sentCount, sent);
	CHECK((prints == 1) && contains("no reply"), "%d Meldungen, letzte: %s", prints, lastText);
	linkUp = 1;
	cycles(50, 0);
	CHECK((sentCount == 50) && !*data->status, "ohne neue Flanke an reset verbunden");
	press(0);
	cycles(3, 0);
	CHECK(*data->status && (prints == 2), "neue Flanke verbindet nicht, %d Meldungen", prints);
}

static void lateAnswer(void)			// 46 verlorene Antworten reichen noch
{
	start(320, 660, 50);
	dropRead = 46;
	cycles(50, 0);
	CHECK(*data->status && (prints == 1), "nach 46 verlorenen Antworten nicht verbunden: %s", lastText);
}

static void wrongVersion(int version)	// 0: Firmware vor t2, -1: noch älter, ohne Paketnummern, 2: neuer
{
	start(320, 660, 50);
	board.version = (version < 0) ? 0 : version;
	noSeqEcho = (version < 0);
	int on = 0;
	for (int k = 0; k < 2048; k++)
	{
		*data->reset = k & 1;
		if ((k & 63) == 0) *data->enable = 0;	// auch der Abbruch beim Verbinden darf kein WRITE auslösen
		cycle(0);
		*data->enable = 1;
		on += *data->status;
	}
	CHECK((writes == 0) && !strchr(sent, 'N') && !strchr(sent, 'E'), "%d WRITE an die falsche Firmware", writes);
	CHECK(on == 0, "%d Zyklen verbunden", on);
	CHECK(maxPrints == 1, "%d Meldungen in einem Zyklus", maxPrints);
	if (version >= 0) CHECK(*data->versionError && contains(version ? "too new" : "too old"), "version-error %d: %s", (int)*data->versionError, lastText);
	else CHECK(contains("no reply"), "%s", lastText);	// Nummer 0 passt alle 256 Pakete zufällig

	// richtige Firmware aufgespielt: der Fehler verschwindet
	board.version = 1;
	noSeqEcho = 0;
	*data->enable = 0;
	cycles(5, 0);
	press(0);
	cycles(3, 0);
	CHECK(*data->status && !*data->versionError, "verbindet nach dem Firmware-Wechsel nicht: %s", lastText);
}
static void otherFirmware(void) { ISOLATED(wrongVersion, -1, 0); isolated("wrongVersion", wrongVersion, 2); }

static void lockedBoard(int reason)
{
	start(320, 660, 50);
	board.state = LOCKED;
	board.lockReason = reason;
	board.lockModule = 7;
	board.lateFills = 3;
	cycles(100, 0);
	CHECK(!*data->status && !strcmp(sent, "R"), "status %d, gesendet %s", (int)*data->status, sent);
	CHECK(*data->boardLocked && (*data->configError == (reason <= 9)), "board-locked %d, config-error %d", (int)*data->boardLocked, (int)*data->configError);
	CHECK((*data->boardState == LOCKED) && (*data->lockReason == reason) && (*data->lockModule == 7) && (*data->lateFills == 3), "Diagnose falsch");
	char part[40];
	snprintf(part, sizeof(part), "(reason %d, module 7)", reason);
	CHECK((prints == 1) && contains(part) && !contains("restart: unknown"), "%d Meldungen: %s", prints, lastText);
}
static void lockedBoards(void) { ISOLATED(lockedBoard, 1, 9); ISOLATED(lockedBoard, 16, 19); }

static void otherUser(void)
{
	start(320, 660, 50);
	board.state = RELEASED;				// jemand anderes hat freigegeben und sendet weiter
	for (int i = 0; i < 100; i++) { board.age = 0; cycle(0); }
	CHECK(!*data->status && !strchr(sent, 'E') && !strchr(sent, 'N') && (sentCount == 50), "gesendet %s", sent);
	CHECK((prints == 1) && contains("someone else"), "%d Meldungen: %s", prints, lastText);

	// er hört auf: das Board sperrt nach dem Zeitlimit und wir kommen im selben Versuch durch
	press(0);
	cycles(12, 0);
	CHECK(*data->status, "nach dem Ende der fremden Freigabe nicht verbunden: %s", lastText);
}

static void releasedByOther(void) { board.state = RELEASED; board.writeNo += 1000; board.age = 0; }
static void sameNumber(int lose)		// jemand anderes ist mit derselben Nummer schneller, unser WRITE wird abgelehnt oder geht verloren
{
	start(320, 660, 50);
	cycles(1, 0);
	beforeWrite = releasedByOther;
	dropWrite = lose;
	for (int i = 0; i < 100; i++)
	{
		cycle(0);
		board.age = 0;
		CHECK(!*data->status, "fremde Freigabe als eigene übernommen");
	}
	CHECK((prints == 1) && contains("someone else"), "%d Meldungen: %s", prints, lastText);
}
static void sameNumbers(void) { ISOLATED(sameNumber, 0, 1); }

static void oldRelease(void)				// eigene Freigabe von vorher läuft noch: gilt nicht, erst Nullkommando und neue Nummer
{
	start(320, 660, 50);
	connected();
	const uint8_t number = board.releaseId;
	dropWrite = 3;
	*data->enable = 0;
	cycles(3, 0);
	CHECK((board.state == RELEASED) && (dropWrite == 0), "Board steht schon, Zustand %d", board.state);
	press(0);
	board.age = 0;
	cycle(0);
	CHECK((board.state == RELEASED) && !*data->status, "alte Freigabe übernommen");
	cycles(12, 0);
	CHECK(*data->status && (board.releaseId != number), "nicht neu verbunden: %s", lastText);
}

static void neverReleased(int kind)		// Board nimmt das Nullkommando nie an oder meldet einen ungültigen Zustand
{
	start(320, 660, 50);
	if (kind == 0) neverReady = 1;
	if (kind == 1) board.state = 0;
	if (kind == 2) board.bootId = 0;
	if (kind == 3) board.state = 77;
	cycles(100, 0);
	CHECK(!*data->status && (reads == 50) && !strchr(sent, 'E'), "status %d, %d READ, gesendet %s", (int)*data->status, reads, sent);
	CHECK((kind == 0) || (writes == 0), "%d WRITE bei ungültigem Zustand", writes);
	CHECK((prints == 1) && contains("does not accept"), "%d Meldungen: %s", prints, lastText);
}
static void abortInvalid(int state)		// ungültiger Zustand: weder Position noch WRITE, auch nicht beim Abbruch
{
	start(320, 660, 50);
	board.state = state;
	board.position = 500;
	cycles(5, 0);
	*data->enable = 0;
	cycles(10, 0);
	CHECK((writes == 0) && (sentCount == 5) && (*data->count[0] == 0), "gesendet %s, Position %d", sent, (int)*data->count[0]);
}
static void neverReleasedAll(void) { ISOLATED(neverReleased, 0, 3); isolated("abortInvalid", abortInvalid, 0); isolated("abortInvalid", abortInvalid, 77); }

// Istwerte und Eingänge nur von einem Board, das läuft: Ein nicht gelesener Eingang sieht aus wie "nicht ausgelöst"
static int inputsAre(uint32_t bits, uint16_t mpg, float variable)
{
	int same = 1;
	for (int i = 0; i < 32; i++) same &= (*data->inputs[i] == ((bits >> i) & 1)) && (*data->inputs[i + 32] == !((bits >> i) & 1));
	for (int i = 0; i < NVMPG_INPUTS; i++) same &= (*data->NVMPGinputs[i] == ((mpg >> i) & 1));
	for (int i = 0; i < VARIABLES; i++) same &= (*data->processVariable[i] == variable + i);
	return same;
}
static void setInputs(uint32_t bits, uint16_t mpg, float variable)
{
	board.inputs = bits;
	board.mpgInputs = mpg;
	for (int i = 0; i < 4; i++) board.variable[i] = variable + i;
}
static void inputsHeld(int kind)		// Zustand 0, unbekannter Zustand, ohne Kennung, andere Version, gesperrt; ab 5 dasselbe beim Verbinden
{
	start(320, 660, 50);
	setInputs(0xA5000005U, 0x0201, 2.5f);
	connected();
	cycle(0);
	CHECK(inputsAre(0xA5000005U, 0x0201, 2.5f), "Voraussetzung: Eingänge nicht übernommen");
	if (kind >= 5) { *data->enable = 0; cycles(5, 0); }

	const uint32_t bootId = board.bootId;
	setInputs(0, 0, 0);
	switch (kind % 5)
	{
		case 0: board.state = 0; break;
		case 1: board.state = 77; break;
		case 2: board.bootId = 0; break;
		case 3: board.version = 2; break;
		case 4: board.state = LOCKED; board.lockReason = 7; break;
	}
	const int before = reads;
	if (kind >= 5) press(0);
	cycles(3, 0);
	CHECK(reads > before, "Voraussetzung: kein READ");
	CHECK(!*data->status && inputsAre(0xA5000005U, 0x0201, 2.5f), "Fall %d: ungültige Eingänge oder Istwerte übernommen", kind);

	board.state = WAITING;				// Board läuft wieder
	board.bootId = bootId;
	board.version = 1;
	setInputs(0x5A00000AU, 0x0102, 7.5f);
	*data->enable = 0;
	cycles(5, 0);
	press(0);
	cycles(3, 0);
	CHECK(*data->status && inputsAre(0x5A00000AU, 0x0102, 7.5f), "Fall %d: danach nicht aktuell: %s", kind, lastText);
}
static void inputsHeldAll(void) { ISOLATED(inputsHeld, 0, 9); }

static void releaseEnds(int kind)		// DATA in FREI: andere Kennung, andere Nummer, anderer Zustand, gesperrt, andere Version
{
	start(320, 660, 50);
	connected();
	static const char* const text[] = {"restarted", "ended the release", "ended the release", "locked", "ended the release", "too new", "restarted"};
	if (kind == 0) restart(0x1234, 2);
	if (kind == 1) board.releaseId++;
	if (kind == 2) board.state = WAITING;
	if (kind == 3) { board.state = LOCKED; board.lockReason = 17; }
	if (kind == 4) board.bootId = 0;
	if (kind == 5) board.version = 2;
	if (kind == 6) board.bootId++;			// alles andere passt zufällig
	const int before = sentCount;
	pru_read(data, PERIOD);
	CHECK(!*data->status, "status bleibt 1");
	pru_write(data, PERIOD);
	cycles(100, 0);
	CHECK((sentCount == before + 1) && !*data->status, "%d Pakete nach dem Ende der Freigabe", sentCount - before);
	CHECK((prints == 1) && contains(text[kind]), "%d Meldungen: %s", prints, lastText);
	CHECK(*data->positionLost == ((kind == 0) || (kind == 6)), "Stillstand: position-lost %d", (int)*data->positionLost);
	CHECK((kind != 0) || (*data->positionLost && (*data->resetCause == 2) && contains("watchdog") && contains("Position lost")), "%s", lastText);
}
static void releaseEndsAll(void) { ISOLATED(releaseEnds, 0, 6); }

static void abortConnecting(int after)	// enable fällt nach "after" Zyklen weg
{
	start(320, 660, 50);
	cycles(after, 0);
	CHECK(*data->status == (after == 3), "status %d nach %d Zyklen", (int)*data->status, after);
	*data->enable = 0;
	cycle(0);
	CHECK(!*data->status && (lastWrite[51] == 0) && (stops == 2), "%d Nullkommandos, gesendet %s", stops, sent);
	CHECK(board.state != RELEASED, "Board bleibt frei");
	const int before = sentCount;
	*data->enable = 1;					// ohne neue Flanke bleibt es aus
	cycles(100, 0);
	CHECK(!*data->status && (sentCount == before), "verbindet ohne neue Flanke: %s", sent);
	press(0);
	cycles(12, 0);
	CHECK(*data->status, "nach dem Abbruch nicht mehr verbunden: %s", lastText);
	CHECK(maxPrints == 1, "%d Meldungen in einem Zyklus", maxPrints);
}
static void abortBeforeAnswer(void)
{
	start(320, 660, 50);
	linkUp = 0;
	cycles(5, 0);
	*data->enable = 0;
	cycles(20, 0);
	CHECK(!strcmp(sent, "RRRRR") && (prints == 1), "gesendet %s, %d Meldungen", sent, prints);
}
static void enableOff(void) { *data->enable = 0; }
static void abortBetween(int after)		// enable fällt zwischen read und write weg: Nullkommando noch im selben Zyklus
{
	start(320, 660, 50);
	cycles(after, 0);
	beforeWrite = enableOff;
	cycle(0);
	CHECK(!*data->status && (sent[sentCount - 1] == 'N'), "status %d, gesendet %s", (int)*data->status, sent);
	const int before = sentCount;
	cycles(20, 0);
	CHECK((sentCount == before) && (board.state != RELEASED), "sendet weiter: %s", sent);
}
static void aborts(void) { ISOLATED(abortConnecting, 1, 3); ISOLATED(abortBetween, 0, 4); }

static void lostStops(int count)		// verlorene Nullkommandos beim Abschalten
{
	start(320, 660, 50);
	connected();
	rapid(66.667, 600, 1000, 0);
	const double from = board.position;
	const int before = sentCount;
	dropWrite = count;
	*data->enable = 0;
	int stopped = 0;
	for (int i = 1; i <= 30; i++)
	{
		cycle(100);
		CHECK(!*data->status, "status nach enable = 0");
		if ((board.state != RELEASED) && !stopped) stopped = i;
	}
	const int expected = (count < 3) ? count + 1 : 3;
	CHECK(sentCount - before == expected, "%d verloren: %d Nullkommandos", count, sentCount - before);
	CHECK(stopped && (stopped <= ((count < 3) ? count + 1 : 6)), "%d verloren: Board steht erst nach %d Zyklen", count, stopped);
	CHECK(prints == ((count < 3) ? 1 : 2), "%d verloren: %d Meldungen", count, prints);
	CHECK((count < 3) || (contains("not acknowledged") && contains("stopped already or stops by its own time limit")), "%s", lastText);
	INFO("%d Nullkommandos verloren: Board steht nach %d Zyklen, Nachlauf %.2f mm", count, stopped, (board.position - from) / 320);
}
static void lostStopsAll(void) { ISOLATED(lostStops, 0, 4); }

static void boardTimeout(void) { endRelease(); }
static void rejectedWrite(void)			// das Board sperrt zwischen READ und WRITE
{
	start(320, 660, 50);
	connected();
	beforeWrite = boardTimeout;
	cycle(0);
	CHECK(!*data->status && (prints == 1) && contains("rejected"), "status %d, %d Meldungen: %s", (int)*data->status, prints, lastText);
	cycles(100, 0);
	CHECK(!*data->status && (maxPrints == 1), "status %d", (int)*data->status);
	press(0);
	cycles(3, 0);
	CHECK(*data->status, "nicht wieder verbunden: %s", lastText);
}

static void foreignEstops(void)			// PRU_ESTOP zählt nur mit der Nummer und Länge der eigenen Anfrage
{
	start(320, 660, 50);
	staleEstop = 1;
	connected();
	cycles(300, 0);						// jede Paketnummer kommt vor
	CHECK(*data->status && (prints == 0), "fremdes PRU_ESTOP trennt: %s", lastText);
}

static void quiet(void)					// keine Meldungen und Pakete im Leerlauf, je Störung höchstens eine Meldung je Zustandswechsel
{
	start(320, 660, 50);
	connected();
	cycles(5000, 0);
	CHECK(prints == 0, "%d Meldungen in 5 s Betrieb", prints);
	linkUp = 0;
	cycles(5000, 0);
	CHECK(prints == 2, "Kabel ab: %d Meldungen in 5 s, letzte: %s", prints, lastText);
	const int before = sentCount;
	cycles(1000, 0);
	CHECK(sentCount == before, "sendet im Zustand AUS");
	CHECK(maxPrints == 1, "%d Meldungen in einem Zyklus", maxPrints);
}

static void pinList(void)				// Namen, Richtung und Vorgabe der neuen Pins; die alten bleiben
{
	static const struct { const char* name; hal_pin_dir_t dir; int value; } expected[] = {
		{"remora.enable", HAL_IN, 0}, {"remora.reset", HAL_IN, 0}, {"remora.motion-enabled", HAL_IN, 0}, {"remora.status", HAL_OUT, 0}, {"remora.joint.5.enable", HAL_IN, 0},
		{"remora.joint.0.counts", HAL_OUT, 0}, {"remora.output.15", HAL_IN, 0}, {"remora.input.31", HAL_OUT, 0}, {"remora.NVMPGinput.9", HAL_OUT, 0},
		{"remora.joint.0.homed", HAL_IN, 1}, {"remora.joint.5.homed", HAL_IN, 1}, {"remora.unhome", HAL_OUT, 0},
		{"remora.position-lost", HAL_OUT, 0}, {"remora.config-error", HAL_OUT, 0}, {"remora.version-error", HAL_OUT, 0},
		{"remora.board-locked", HAL_OUT, 0}, {"remora.board-state", HAL_OUT, 0}, {"remora.lock-reason", HAL_OUT, 0},
		{"remora.lock-module", HAL_OUT, 0}, {"remora.reset-cause", HAL_OUT, 0}, {"remora.late-fills", HAL_OUT, 0}};
	board.maxHz = 0;
	CHECK(rtapi_app_main() == 0, "rtapi_app_main() schlägt fehl");
	for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
	{
		int found = 0;
		for (int p = 0; p < pinCount; p++)
		{
			if (strcmp(pins[p].name, expected[i].name)) continue;
			found++;
			CHECK((pins[p].dir == expected[i].dir) && (*(volatile uint8_t*)pins[p].value == expected[i].value), "%s: Richtung oder Vorgabe", pins[p].name);
		}
		CHECK(found == 1, "%s: %d-mal vorhanden", expected[i].name, found);
	}
	CHECK(!strcmp(modname, "remora-eth-3.0"), "Komponentenname %s", modname);
}

// ---------------------------------------------------------------- Position und Referenz
static double moveAndSettle(void)		// eine Fahrt, danach Stillstand
{
	const rapid_t r = rapid(50, 600, 1000, 0);
	cycles(2100, r.x);
	CHECK(board.speed == 0, "Achse steht nicht: %d Hz", board.speed);
	return r.x;
}

static void stopAtRest(int kind)		// 0 Notaus, 1 Kabel ab, 2 Zeitlimit des Boards: im Stillstand bleibt die Referenz
{
	start(320, 660, 50);
	wired = 1;
	connected();
	const double x = moveAndSettle();
	const double before = *data->pos_fb[0];
	if (kind == 0) *data->enable = 0;
	if (kind == 1) linkUp = 0;
	if (kind == 2) endRelease();
	for (int i = 0; i < 2000; i++)
	{
		cycle(x);
		CHECK(!*data->positionLost && !*data->unhome, "Stillstand: Referenz gelöscht in Zyklus %d", i);
	}
	CHECK(!*data->status && *data->homed[0], "status %d", (int)*data->status);
	linkUp = 1;
	press(x);
	cycles(8, x);
	CHECK(*data->status && !*data->positionLost && (*data->pos_fb[0] == before), "status %d, Position %.4f statt %.4f", (int)*data->status, *data->pos_fb[0], before);
}
static void stopsAtRest(void) { ISOLATED(stopAtRest, 0, 2); }

static void stopInMotion(int kind)		// wie oben in Fahrt: Referenz löschen, danach verbindet die nächste Flanke
{
	start(320, 660, 50);
	wired = 1;
	connected();
	const rapid_t r = rapid(66.667, 600, 1000, 0);
	if (kind == 0) *data->enable = 0;
	if (kind == 1) linkUp = 0;
	if (kind == 2) endRelease();
	int zero = -1, first = -1, gone = -1;
	for (int i = 0; i < 1500; i++)
	{
		cycle(r.x);
		if (!*data->status && (zero < 0)) { zero = i; CHECK(*data->positionLost, "position-lost fehlt nach Stopp in Fahrt"); }
		if (*data->unhome && (first < 0)) first = i;
		if ((zero >= 0) && !*data->positionLost && (gone < 0)) gone = i;
	}
	CHECK((zero >= 0) && (zero <= 2), "status 0 erst in Zyklus %d", zero);
	CHECK((first - zero >= 500) && (first - zero <= 501), "erster Impuls %d ms nach status = 0", first - zero);
	CHECK((gone > first) && (gone - first <= 22) && !*data->homed[0] && !*data->unhome, "position-lost fällt %d ms nach dem Impuls", gone - first);
	CHECK((prints >= 1) && (maxPrints == 1) && (kind == 1 || contains("Position lost")), "%d Meldungen: %s", prints, lastText);

	linkUp = 1;
	press(r.x);
	for (int i = 0; (i < 10) && !*data->status; i++) cycle(*data->pos_fb[0]);
	CHECK(*data->status && !*data->positionLost, "nach dem Löschen nicht verbunden: %s", lastText);
	CHECK(*data->count[0] == (int32_t)floor(board.position), "Position %d, Board %.0f", (int)*data->count[0], board.position);
}
static void stopsInMotion(void) { ISOLATED(stopInMotion, 0, 2); }

static void secondJoint(double hz)		// Achse 1 fährt unabhängig von der Bahn, das Board-Modell zählt sie nicht
{
	data->pos_scale[1] = 1;				// die Rückmeldung bleibt 0, die Regelabweichung also gleich
	data->maxaccel[1] = 0;
	*data->pgain[1] = 1000;
	*data->pos_cmd[1] = hz / 1000 + ((hz > 0) - (hz < 0));		// 1 Schritt Totband
	machineJoints |= 2;
	if (*data->status) *data->stepperEnable[1] = 1;
}
static void jointsOff(void) { *data->stepperEnable[0] = 0; }
static void bothOff(void) { *data->stepperEnable[0] = *data->stepperEnable[1] = 0; }
static void jointAndEnableOff(void) { *data->stepperEnable[0] = 0; *data->enable = 0; }

// remora.joint.N.enable fällt in Fahrt weg: 0 vor update-freq wie amp-enable-out, 1 zwischen update-freq und write, 2 und 3 ebenso mit
// remora.enable (Notaus), 4 remora.enable einen Zyklus später, 5 nur einen Zyklus lang, 6 beide Achsen, 7 nur Achse 1, Achse 0 fährt weiter
static void jointOffInMotion(int kind)
{
	start(320, 660, 50);
	wired = 1;
	if (kind >= 6) secondJoint(-1000);
	connected();
	const rapid_t r = rapid(66.667, 600, 1000, 0);
	const int stopsBefore = stops;
	CHECK(*data->status && (board.speed != 0) && (prints == 0), "Vorbereitung: %s", lastText);
	if (kind == 1) beforeWrite = jointsOff;
	else if (kind == 2) jointAndEnableOff();
	else if (kind == 3) beforeWrite = jointAndEnableOff;
	else if (kind == 6) bothOff();
	else if (kind == 7) *data->stepperEnable[1] = 0;
	else jointsOff();
	cycle(r.x);
	CHECK(!*data->status && *data->positionLost, "status %d, position-lost %d", (int)*data->status, (int)*data->positionLost);
	CHECK((stops == stopsBefore + 1) && (board.state != RELEASED), "kein Nullkommando im selben Zyklus");
	if (kind == 4) *data->enable = 0;
	if (kind == 5) *data->stepperEnable[0] = 1;
	cycles(1000, r.x);
	const char* text = (kind == 2 || kind == 3) ? ": disabled by LinuxCNC. Position lost" : (kind == 6) ? ": joint 0 1 disabled while moving"
		: (kind == 7) ? ": joint 1 disabled while moving" : ": joint 0 disabled while moving";
	CHECK((prints == 1) && contains(text) && contains("Position lost"), "%d Meldungen: %s", prints, lastText);
	CHECK((stops == stopsBefore + 1) && (unhomeEdges == 1) && !*data->homed[0] && !*data->positionLost, "%d Nullkommandos, %d Impulse, Referenz %d", stops - stopsBefore, unhomeEdges, (int)*data->homed[0]);

	press(*data->pos_fb[0]);
	for (int i = 0; (i < 10) && !*data->status; i++) cycle(*data->pos_fb[0]);
	cycles(100, *data->pos_fb[0]);
	CHECK(*data->status && !*data->positionLost, "danach nicht verbunden: %s", lastText);
}
static void jointsOffInMotion(void) { ISOLATED(jointOffInMotion, 0, 7); }

static void jointOffAtRest(int kind)	// im Stillstand ändert sich nichts, 1: eine andere Achse fährt dabei
{
	start(320, 660, 50);
	wired = 1;
	if (kind == 1) secondJoint(1000);
	connected();
	const double x = moveAndSettle();
	const int stopsBefore = stops;
	for (int n = 0; n < 3; n++)
	{
		*data->stepperEnable[0] = n & 1;
		if (n == 2) *data->stepperEnable[2] = 1;		// noch nie benutzt, an und wieder aus
		for (int i = 0; i < 100; i++) { cycle(x); CHECK(*data->status && !*data->positionLost, "Stillstand: %s", lastText); }
		*data->stepperEnable[2] = 0;
	}
	CHECK((prints == 0) && (stops == stopsBefore) && *data->homed[0], "%d Meldungen: %s", prints, lastText);
	secondJoint(0);
	cycles(20, x);
	*data->enable = 0;
	cycle(x);
	CHECK(!*data->positionLost, "Notaus im Stillstand löscht die Referenz");
}

static void sendFrequency(double hz)	// ein Zyklus mit fester Frequenz für Achse 0, ohne update-freq
{
	data->freq[0] = hz;
	pru_write(data, PERIOD);
	CHECK(*data->status, "Vorbereitung mit %g Hz", hz);
	now += 1000000;
	pru_read(data, PERIOD);
}

static void jointOffRounding(int kind)	// es zählt, was zuletzt gesendet wurde: ganze Schritte/s und nur mit Freigabe der Achse
{
	static const struct { double first, second; int enabled, lost; } v[] = {{0.6, 0.6, 1, 1}, {-0.6, -0.6, 1, 1}, {0.4, 0.4, 1, 0}, {-0.4, -0.4, 1, 0}, {1000, 0.4, 1, 0}, {0, 1000, 0, 0}};
	start(320, 0, 0);
	connected();
	const double freq[2] = {v[kind].first, v[kind].second};
	for (int i = 0; i < 2; i++)
	{
		if ((i == 1) && !v[kind].enabled) *data->stepperEnable[0] = 0;		// update-freq hat schon gerechnet, die Achse stand
		sendFrequency(freq[i]);
	}
	*data->stepperEnable[0] = 0;
	data->freq[0] = 0;
	pru_write(data, PERIOD);
	CHECK((*data->positionLost == v[kind].lost) && (*data->status == !v[kind].lost), "zuletzt %g Hz: position-lost %d", freq[1], (int)*data->positionLost);
}

static void jointOffAfterLostStop(int lose)	// Das WRITE mit 0 Hz geht verloren: Das Board fährt noch, wenn die Achse im nächsten Zyklus gesperrt wird
{
	start(320, 0, 0);
	connected();
	for (int i = 0; i < 2; i++)
	{
		if (i && lose) dropWrite = 1;
		sendFrequency(i ? 0 : 1000);
	}
	*data->stepperEnable[0] = 0;
	pru_write(data, PERIOD);
	CHECK((*data->positionLost == lose) && (*data->status == !lose), "0 Hz %s: position-lost %d", lose ? "verloren" : "bestätigt", (int)*data->positionLost);
}

static void jointsOffAtRest(void) { ISOLATED(jointOffAfterLostStop, 0, 1); ISOLATED(jointOffAtRest, 0, 1); ISOLATED(jointOffRounding, 0, 5); }

static void fixedEnable(void)			// enable fest auf 1, die Sollposition springt in Fahrt einmal auf die Istposition
{
	start(320, 660, 50);
	wired = 1;
	connected();
	rapid(66.667, 600, 1000, 0);
	const double x = *data->pos_fb[0];
	double last = data->freq[0];
	int braking = 0;
	CHECK(last > 20000, "keine Fahrt: %.0f Hz", last);
	for (int i = 0; i < 2000; i++)
	{
		cycle(x);
		CHECK(*data->status && !*data->positionLost, "Rampe beendet die Freigabe in Zyklus %d", i);
		CHECK(fabs(data->freq[0] - last) <= 660 * 320 * 0.001 + 0.01, "Sprung um %.0f Hz", data->freq[0] - last);
		last = data->freq[0];
		if (board.speed) braking = i;
	}
	CHECK((braking > 50) && (braking < 1500) && (board.speed == 0) && (prints == 0), "Bremsen %d ms, %d Meldungen: %s", braking, prints, lastText);
	CHECK(*data->homed[0] && !unhomeEdges, "Referenz gelöscht");
}

static void notWired(void)				// ohne die HAL-Zeilen bleibt es bis zum Neustart von LinuxCNC gesperrt
{
	start(320, 660, 50);
	connected();
	const rapid_t r = rapid(66.667, 600, 1000, 0);
	*data->enable = 0;
	cycles(500, r.x);
	int on = 0;
	for (int i = 0; i < 5000; i++)
	{
		cycle(r.x);
		on += *data->unhome;
	}
	CHECK((on >= 1990) && (on <= 2010) && (unhomeEdges == 10), "unhome in 5 s: %d ms an, %d Impulse", on, unhomeEdges);
	CHECK(*data->positionLost, "position-lost fällt, obwohl die Achse referenziert ist");
	const int before = prints, sentBefore = sentCount;
	for (int i = 0; i < 20; i++) { press(r.x); cycles(60, r.x); CHECK(!*data->status, "verbindet mit alter Referenz"); }
	CHECK((prints == before + 20) && contains("connect remora.unhome"), "%d Meldungen bei 20 Versuchen: %s", prints - before, lastText);
	CHECK((sentCount == sentBefore + 20) && !strpbrk(sent + sentBefore, "NE"), "sendet mehr als READ: %s", sent + sentBefore);
}

static void lateHomed(void)				// eine laufende Referenzfahrt wird erst nach status = 0 fertig
{
	start(320, 660, 50);
	wired = 1;
	*data->homed[0] = 0;
	connected();
	const rapid_t r = rapid(10, 600, 1000, 0);
	*data->enable = 0;
	cycles(15, r.x);
	*data->homed[0] = 1;
	cycles(1000, r.x);
	CHECK(!*data->homed[0] && (unhomeEdges == 1), "verspätete Referenz bleibt gültig");
	CHECK(!*data->positionLost, "position-lost bleibt stehen");
}

static void unusedJoints(void)			// nur benutzte Achsen zählen, auch wenn sie inzwischen gesperrt sind
{
	start(320, 660, 50);
	connected();
	*data->stepperEnable[1] = 1;
	cycles(5, 0);
	*data->stepperEnable[1] = 0;
	const rapid_t r = rapid(50, 600, 500, 0);
	*data->enable = 0;
	*data->homed[0] = 0;
	cycles(1000, r.x);
	CHECK(*data->positionLost, "Achse 1 war freigegeben und ist noch referenziert");
	*data->homed[1] = 0;				// 2 bis 5 stehen weiter auf der Vorgabe 1
	cycle(r.x);
	CHECK(!*data->positionLost && !*data->unhome, "unbenutzte Achsen halten position-lost fest");
}

static void motionWindow(int zeros)		// Frequenz ungleich 0 in den letzten 10 Zyklen
{
	start(320, 0, 0);
	connected();
	pru_read(data, PERIOD);
	data->freq[0] = 1;
	pru_write(data, PERIOD);
	data->freq[0] = 0.4;				// wird als 0 gesendet
	for (int i = 0; i < zeros; i++) { now += 1000000; pru_read(data, PERIOD); pru_write(data, PERIOD); }
	*data->enable = 0;
	pru_read(data, PERIOD);
	CHECK(*data->positionLost == (zeros < 10), "%d Zyklen nach der letzten Frequenz: position-lost %d", zeros, (int)*data->positionLost);
}
static void motionWindows(void) { ISOLATED(motionWindow, 8, 11); }

static void stepsAfterRelease(int kind)	// Zähler ändert sich nach dem Ende der Freigabe, 1: Board danach gesperrt
{
	start(320, 660, 50);
	wired = 1;
	connected();
	const double x = moveAndSettle();
	*data->enable = 0;
	cycles(1000, x);
	CHECK(!*data->positionLost, "schon vorher verloren");
	board.position += 1000;
	if (kind) { board.state = LOCKED; board.lockReason = 16; }
	prints = 0;
	press(x);
	cycles(1, x);
	CHECK(!*data->status && *data->positionLost && (prints == 1) && contains("Position lost"), "status %d: %s", (int)*data->status, lastText);
	CHECK(*data->count[0] == (int32_t)floor(board.position), "Position %d, Board %.0f", (int)*data->count[0], board.position);
	cycles(100, x);
	CHECK(!*data->positionLost && !*data->homed[0], "Referenz nicht gelöscht");
	if (kind) return;
	const int32_t steps = (int32_t)floor(board.position);
	press(x);
	cycles(3, x);
	CHECK(*data->status && (*data->count[0] == steps), "Position %d statt %d: %s", (int)*data->count[0], steps, lastText);
}
static void stepsAfterReleaseAll(void) { ISOLATED(stepsAfterRelease, 0, 1); }

static void settling(int value)			// Totband des Reglers: im Stillstand wird sicher 0 Hz gesendet, egal wo die Achse hält
{
	static const double gain[] = {50, 10, 1, 50}, scale[] = {320, 3000, 160, -320};
	static const int limit[] = {2100, 2100, 8000, 2100};		// ms nach dem Ende der Fahrt
	const int mode = value % 4, millisteps = value / 4;
	start(scale[mode], 660, gain[mode]);
	connected();
	const rapid_t r = rapid(10, 600, 200, 0);
	const double x = (floor(r.x * fabs(scale[mode])) + 40 + millisteps * 0.001) / fabs(scale[mode]);
	int last = 0;
	for (int i = 1; i <= 12000; i++) { cycle(x); if (board.speed) last = i; }
	CHECK(last < limit[mode], "%d/1000 Schritt, Regler %d: noch nach %d ms Fahrbefehl", millisteps, mode, last);
	*data->enable = 0;
	cycle(x);
	CHECK(!*data->positionLost, "Notaus im Stillstand löscht die Referenz");
}
static void controllerAtRest(void) { for (int v = 0; v < 4000; v += 77) isolated("settling", settling, v); }

static void overflow(int direction)		// C-19: der Zähler läuft über, die Position nicht
{
	start(320, 660, 50);
	const double from = direction * 2147483000.0;
	board.position = from;
	cycles(3, from / 320);
	cycles(10, from / 320);
	CHECK(*data->status, "nicht verbunden: %s", lastText);
	double x = from / 320, worst = 0;
	for (int i = 0; i < 2000; i++)
	{
		x += direction * 0.02;
		cycle(x);
		worst = fmax(worst, fabs(*data->pos_fb[0] - board.position / 320));	// ein Zyklus Fahrt: 0,02 mm
	}
	cycles(500, x);
	CHECK(fabs(board.position) > 2147490000.0, "kein Überlauf: %.0f", board.position);
	CHECK(*data->status && (worst < 0.1), "Position springt um %.3f mm", worst);
	CHECK(fabs(*data->pos_fb[0] - board.position / 320) < 0.01, "Position %.3f, Board %.3f mm", *data->pos_fb[0], board.position / 320);
	CHECK(*data->count[0] == (int32_t)(uint32_t)(int64_t)floor(board.position), "counts %d", (int)*data->count[0]);
	*data->enable = 0;
	cycles(100, x);
	*data->positionLost = 0;
	press(x);
	cycles(4, x);
	CHECK(*data->status && (fabs(*data->pos_fb[0] - x) < 0.01), "nach dem Wiederverbinden %.3f statt %.3f mm", *data->pos_fb[0], x);
}
static void overflows(void) { isolated("overflow", overflow, 1); isolated("overflow", overflow, -1); }

static void shortRestart(void)			// Board startet zwischen zwei Paketen neu: keine Antwort fehlt
{
	start(320, 660, 50);
	wired = 1;
	connected();
	const double x = moveAndSettle();
	const double before = *data->pos_fb[0];
	restart(0x55555555, 3);
	cycle(x);
	CHECK(!*data->status && *data->positionLost && contains("DMA protection"), "status %d: %s", (int)*data->status, lastText);
	for (int i = 0; i < 700; i++) { cycle(x); CHECK(*data->pos_fb[0] == before, "Position springt auf %.3f", *data->pos_fb[0]); }
	CHECK(!*data->homed[0] && !*data->positionLost, "Referenz nicht gelöscht");
	press(x);
	cycles(3, x);
	CHECK(*data->status && (*data->pos_fb[0] == before), "status %d, Position %.3f statt %.3f", (int)*data->status, *data->pos_fb[0], before);
	board.position += 32;				// ab hier zählt der neue Zähler weiter
	pru_read(data, PERIOD);
	CHECK(fabs(*data->pos_fb[0] - before - 0.1) < 1e-9, "Position %.4f nach 32 Schritten", *data->pos_fb[0] - before);
}

static void restartLocked(void)			// Neustart mit fehlerhafter Konfiguration: gesperrt und Position verloren
{
	start(320, 660, 50);
	connected();
	moveAndSettle();
	restart(0x77, 5);
	board.state = LOCKED;
	board.lockReason = 7;
	board.lockModule = 4;
	cycle(0);
	CHECK(!*data->status && *data->positionLost && *data->configError && contains("module 4") && contains("Position lost"), "%s", lastText);
	restart(0x78, 5);					// richtige Datei hochgeladen, nächste Kennung
	*data->homed[0] = 0;
	cycles(1000, 0);
	CHECK(!*data->positionLost, "position-lost bleibt stehen");
	press(0);
	cycles(1, 0);
	CHECK(!*data->status && *data->positionLost && !*data->configError, "neue Kennung nicht erkannt: %s", lastText);
	press(0);
	cycles(3, 0);
	CHECK(*data->status, "nicht verbunden: %s", lastText);
}

// ---------------------------------------------------------------- behobene Befunde: schlagen an, wenn der Fehler zurückkommt
static void boardRestart(void)			// C-1: Position nach Board-Neustart falsch, ohne dass LinuxCNC es erfährt
{
	start(320, 660, 50);
	wired = 1;
	connected();
	const rapid_t r = rapid(50, 600, 3000, 0);
	cycles(2100, r.x);
	const double before = *data->pos_fb[0];
	CHECK(*data->status && (fabs(before - r.x) < 0.05), "Position %.3f statt %.3f mm", before, r.x);
	linkUp = 0;
	cycles(50, before);
	CHECK(!*data->status, "Ausfall des Boards nicht erkannt");
	restart(0x4711, 1);
	linkUp = 1;
	press(before);
	for (int i = 0; i < 700; i++)
	{
		cycle(before);
		CHECK(!*data->status, "nach dem Neustart ohne neue Referenz freigegeben");
		CHECK(*data->pos_fb[0] == before, "Position springt von %.3f auf %.3f mm", before, *data->pos_fb[0]);
		if (i == 0) CHECK(*data->positionLost, "LinuxCNC erfährt nichts vom Neustart: position-lost 0");
	}
	CHECK(!*data->homed[0], "Referenz nicht gelöscht");
	press(before);
	cycles(5, before);
	INFO("vor dem Neustart %.3f mm, danach %.3f mm, status %d, homed %d", before, *data->pos_fb[0], (int)*data->status, (int)*data->homed[0]);
	CHECK(*data->status && (*data->pos_fb[0] == before), "nach dem Löschen der Referenz nicht verbunden: %s", lastText);
}

static void stopCommand(void)			// C-8: enable = 0 beendete nur das Senden, das Board fuhr weiter
{
	start(320, 660, 50);
	connected();
	const rapid_t r = rapid(66.667, 600, 1000, 0);
	const double from = board.position;
	const int before = stops;
	CHECK(from > 320 * 50, "keine Fahrt vor dem Sperren: Board bei %.0f Schritten", from);
	*data->enable = 0;
	cycle(r.x);
	CHECK(!*data->status, "enable = 0 nimmt status nicht weg");
	CHECK((stops == before + 1) && (board.state != RELEASED), "kein Nullkommando im selben Zyklus");
	cycles(30, r.x);
	CHECK(stops == before + 1, "%d Nullkommandos trotz Bestätigung", stops - before);
	CHECK(board.position - from < 320 * 0.07, "Nachlauf %.2f mm", (board.position - from) / 320);
	INFO("enable = 0 bei 66,7 mm/s: %d Nullkommando, Nachlauf %.2f mm", stops - before, (board.position - from) / 320);
}

static void severalAttempts(void)		// C-15: eine verlorene Antwort bei der Reset-Flanke, danach kein neuer Versuch
{
	start(320, 660, 50);
	dropRead = 1;
	cycles(4, 0);
	CHECK(dropRead == 0, "kein READ gesendet");
	CHECK(*data->status, "eine Antwort verloren: nicht verbunden, %d weitere Anfragen", reads);
}

// C-23: Eine Achse ist vor status = 1 schon freigegeben: fest auf 1 statt an amp-enable-out, oder die Maschine war noch an
static int earlyJoint;					// -1: motion-enabled statt einer Achse (C-23b)
static hal_bit_t* earlyPin(void) { return (earlyJoint < 0) ? data->motionEnabled : data->stepperEnable[earlyJoint]; }
static void ampOn(void) { *earlyPin() = 1; }
static void refused(int attempts, int packets)	// abgelehnt, und es bleibt dabei, bis eine neue Flanke kommt
{
	char part[48];
	if (earlyJoint < 0) snprintf(part, sizeof(part), "not connected, motion-enabled is 1");
	else snprintf(part, sizeof(part), "joint %d enabled", earlyJoint);
	cycles(100, 5);
	CHECK(!*data->status && (sentCount == packets), "status %d, danach noch %d Pakete: %s", (int)*data->status, sentCount - packets, sent);
	CHECK((board.state != RELEASED) && (board.speed == 0) && (board.enable == 0) && (board.position == 0), "Board: Zustand %d, %d Hz, Position %.1f", board.state, board.speed, board.position);
	CHECK((prints == attempts) && contains(part) && contains((earlyJoint < 0) ? "motion.motion-enabled" : "amp-enable-out") && contains("still on"), "%d Meldungen bei %d Versuchen: %s", prints, attempts, lastText);
	CHECK(!*data->positionLost, "position-lost ohne Freigabe");
}

// value % 8: Zeitpunkt, in jedem der drei Zyklen des Verbindens vor read, während read wartet, zwischen read und write. Nach dem
// letzten read ist status schon 1, das ist C-23b. value / 8: 0 Achse 0, 1 Achse 5 (unbenutzt), 2 Achse 0 mit ctrl_type=v,
// 3 die Bestätigung der Freigabe geht verloren (nur Zeitpunkt 6 und 7), 4 motion-enabled statt einer Achse
static void enabledEarly(int value)
{
	static const char* const expected[] = {"", "RN", "RN", "RNN", "RNRN", "RNRN", "RNREN", "RNRERN"};
	const int at = value % 8, kind = value / 8;
	earlyJoint = (kind == 4) ? -1 : (kind == 1) ? 5 : 0;
	if (kind == 2) ctrl_type[0] = "v";
	if (kind == 3) loseTransfer = 7;		// R, N und R mit ihren Antworten, dann E
	start(320, 660, 50);
	if (kind == 2) *data->vel_cmd[0] = 50;
	cycles(at / 3, 5);
	if (at == 6) CHECK(board.state == RELEASED, "Voraussetzung: Board noch nicht frei");
	if (at % 3 == 0) ampOn();
	else if (at % 3 == 1) beforeReply = ampOn;
	else beforeWrite = ampOn;
	cycle(5);
	CHECK(!strcmp(sent, expected[at]), "gesendet %s statt %s", sent, expected[at]);
	CHECK(board.state != RELEASED, "Board bleibt frei");
	const int before = sentCount;
	refused(1, before);

	resetEdge(5);							// immer noch 1: wieder abgelehnt, ohne ein Paket
	refused(2, before);
	*earlyPin() = 0;						// berichtigt: erst die nächste Flanke zählt
	refused(2, before);
	if (kind == 2) *data->vel_cmd[0] = 0;
	press(0);
	cycles(12, 0);
	CHECK(*data->status && (prints == 3) && (maxPrints == 1), "danach nicht verbunden, %d Meldungen: %s", prints, lastText);
}

static void enabledSeveral(void)		// alle Achsen stehen in einer Meldung
{
	start(320, 660, 50);
	for (int i = 0; i < JOINTS; i++) *data->stepperEnable[i] = 1;
	cycles(100, 0);
	CHECK(!*data->status && (sentCount == 0) && (prints == 1) && contains("joint 0 1 2 3 4 5 enabled"), "%d Pakete, %d Meldungen: %s", sentCount, prints, lastText);
}

static void enabledNoAnswer(void)		// ohne gültige Antwort geht kein WRITE hinaus, auch kein Nullkommando
{
	start(320, 660, 50);
	linkUp = 0;
	cycles(5, 0);
	beforeWrite = ampOn;
	cycle(0);
	CHECK(!strcmp(sent, "RRRRRR"), "gesendet %s", sent);
	refused(1, 6);
}

static void ampOnEnableOff(void) { ampOn(); *data->enable = 0; }
static void enabledAndDisabled(int between)	// remora.enable = 0 geht vor: nur dessen Meldung
{
	start(320, 660, 50);
	cycles(1, 0);
	if (between) beforeWrite = ampOnEnableOff;
	else ampOnEnableOff();
	cycles(100, 0);
	CHECK(!*data->status && (board.state != RELEASED) && !strchr(sent, 'E'), "status %d, gesendet %s", (int)*data->status, sent);
	CHECK((prints == 1) && contains("disabled by LinuxCNC while connecting"), "%d Meldungen: %s", prints, lastText);
}

static void quickReset(void)			// Abriss in Fahrt, zurückgesetzt, bevor LinuxCNC die Achsen gesperrt hat
{
	start(320, 660, 50);
	wired = 1;
	connected();
	rapid(66.667, 600, 1000, 0);
	linkUp = 0;
	for (int i = 0; (i < 10) && *data->status; i++) cycle(*data->pos_fb[0]);
	CHECK(!*data->status && *data->stepperEnable[0], "Voraussetzung: getrennt, Achse noch freigegeben");
	linkUp = 1;
	cycles(3, 0);
	const int before = sentCount;
	resetEdge(*data->pos_fb[0]);
	cycles(100, 0);
	CHECK(!*data->status && (sentCount == before) && contains("still on"), "status %d, %d Pakete: %s", (int)*data->status, sentCount - before, lastText);
	cycles(1000, 0);
	press(*data->pos_fb[0]);
	for (int i = 0; (i < 10) && !*data->status; i++) cycle(*data->pos_fb[0]);
	CHECK(*data->status, "danach nicht verbunden: %s", lastText);
}
static void enabledEarlyAll(void)
{
	ISOLATED(enabledEarly, 0, 23);
	ISOLATED(enabledEarly, 30, 31);
	ISOLATED(enabledAndDisabled, 0, 1);
}

// C-6: NaN fiel durch alle Grenzen und ging als größte negative Zahl hinaus. value / 3: welcher Wert, value % 3: NaN, +/- unendlich
enum { BAD_COMMAND, BAD_PGAIN, BAD_FF1GAIN, BAD_DEADBAND, BAD_SCALE, BAD_MAXVEL, BAD_MAXACCEL, BAD_VELOCITY, BAD_VALUES };
static hal_float_t* invalidPin(int kind)	// NULL: der Sollwert
{
	hal_float_t* const pins[BAD_VALUES] = {NULL, data->pgain[0], data->ff1gain[0], data->deadband[0], &data->pos_scale[0], &data->maxvel[0],
			&data->maxaccel[0], data->vel_cmd[0]};
	return pins[kind];
}
static const double invalid[] = {NAN, INFINITY, -INFINITY};
static void invalidPrepare(int kind)		// verbunden, Achse 0 steht bei 500 mm
{
	if (kind == BAD_VELOCITY) ctrl_type[0] = "v";
	start(320, 1e6, 50);				// maxaccel so hoch, dass ein Sprung der Vorsteuerung ungebremst durchkäme
	data->maxvel[0] = 100;				// 32000 Hz
	board.position = 320 * 500;			// weit weg von 0: ein auf 0 gesetztes prev_cmd fiele auf
	cycles(10, 500);
}

// Im Stillstand: 0 Hz und eine Meldung, Freigabe und Referenz bleiben. LinuxCNC fährt schon los, während der Wert noch ungültig ist
static void invalidValue(int value)
{
	const int kind = value / 3;
	double x = 500;
	invalidPrepare(kind);
	hal_float_t* const pin = invalidPin(kind);
	CHECK(*data->status && (board.speed == 0), "Vorbereitung: %d Hz, %s", board.speed, lastText);
	prints = 0;

	const double before = (kind == BAD_VELOCITY) ? 50 : pin ? *pin : 0, maxvel = data->maxvel[0], maxaccel = data->maxaccel[0];
	for (int event = 1; event <= 3; event++)	// der zweite kommt bald danach, der dritte nach mehr als einer Sekunde
	{
		if (pin) *pin = invalid[value % 3];
		for (int i = 0; i < 5; i++)
		{
			cycle(pin ? (x += 0.05) : invalid[value % 3]);	// ein gültiger Sollwert läuft weiter
			CHECK((data->freq[0] == 0) && (*data->freq_cmd[0] == 0) && (board.speed == 0), "Zyklus %d: gesendet %d Hz", i, board.speed);
		}
		CHECK(*data->status && !*data->positionLost && (prints == ((event == 3) ? 2 : 1)) && contains("joint 0 stopped"), "Ereignis %d: status %d, %d Meldungen: %s",
			  event, (int)*data->status, prints, lastText);
		if (pin) *pin = before;
		CHECK((data->maxvel[0] == maxvel) && (data->maxaccel[0] == maxaccel), "Grenzen verändert: %f, %f", data->maxvel[0], data->maxaccel[0]);
		for (int i = 0; i < ((event == 2) ? 1100 : 20); i++)
		{
			cycle(x += 0.05);
			// 16000 Hz und der Rückstand aus 7 Zyklen (0,39 mm * 50 * 320 = 6250 Hz); ein Sprung der Vorsteuerung ginge an die Grenze von 32000
			CHECK(fabs(data->freq[0]) < 23000, "Zyklus %d nach der Rückkehr: Sprung auf %.0f Hz", i, data->freq[0]);
		}
		if (event == 2) CHECK(fabs(data->freq[0] - 16000) < 500, "fährt nicht normal weiter: %.0f Hz", data->freq[0]);
		if ((event == 2) && (kind != BAD_VELOCITY)) CHECK(fabs(x - *data->pos_fb[0]) < 0.06, "Schleppfehler %.3f mm", x - *data->pos_fb[0]);
		if (kind == BAD_VELOCITY) *pin = 0;
		cycles(300, x);
		CHECK(board.speed == 0, "steht nicht vor dem nächsten Ereignis: %d Hz", board.speed);
	}
	CHECK(*data->homed[0] && (stops == 1), "Referenz %d, %d Nullkommandos", (int)*data->homed[0], stops);
}

// C-6b in Fahrt: Ende der Freigabe und Nullkommando im selben Zyklus, Position verloren. Der Wert bleibt bis nach dem nächsten Verbinden ungültig
static void invalidMoving(int value)
{
	const int kind = value / 3;
	double x;
	invalidPrepare(kind);
	wired = 1;
	hal_float_t* const pin = invalidPin(kind);
	const double atRest = pin ? *pin : 0;	// kurz vorher schon einmal im Stillstand: Die Meldung in Fahrt darf deshalb nicht fehlen
	if (pin) *pin = invalid[value % 3];
	cycle(pin ? 500 : invalid[value % 3]);
	CHECK(*data->status && contains("joint 0 stopped"), "Vorbereitung im Stillstand: %s", lastText);
	if (pin) *pin = (kind == BAD_VELOCITY) ? 50 : atRest;
	for (x = 500; x < 510; ) cycle(x += 0.05);		// 16000 Hz
	CHECK(*data->status && (abs(board.speed - 16000) < 500), "Vorbereitung: %d Hz, %s", board.speed, lastText);
	prints = 0;
	const int stopsBefore = stops;
	const double before = pin ? *pin : 0;
	if (pin) *pin = invalid[value % 3];
	cycle(pin ? (x += 0.05) : invalid[value % 3]);
	CHECK(!*data->status && *data->positionLost && (data->freq[0] == 0), "status %d, position-lost %d, %.0f Hz", (int)*data->status, (int)*data->positionLost, data->freq[0]);
	CHECK((stops == stopsBefore + 1) && (board.state != RELEASED), "kein Nullkommando im selben Zyklus");
	CHECK((prints == 2) && strstr(textBefore, "joint 0 stopped, a value is NaN or infinite") && contains(": joint 0 with an invalid value while moving") && contains("Position lost"),
		  "%d Meldungen: %s%s", prints, textBefore, lastText);
	const double stopped = board.position;
	cycles(1000, pin ? x : invalid[value % 3]);
	CHECK((prints == 2) && (stops == stopsBefore + 1) && (board.position == stopped), "%d Meldungen: %s", prints, lastText);
	CHECK((unhomeEdges == 1) && !*data->homed[0] && !*data->positionLost, "%d Impulse, Referenz %d", unhomeEdges, (int)*data->homed[0]);

	const double here = stopped / 320;		// der nächste Versuch verbindet, die Achse steht dabei: keine neue Störung
	press(pin ? here : invalid[value % 3]);
	cycles(50, pin ? here : invalid[value % 3]);
	CHECK(*data->status && !*data->positionLost && (board.speed == 0) && (board.position == stopped) && contains("joint 0 stopped"), "neu verbunden: status %d, %d Hz: %s",
		  (int)*data->status, board.speed, lastText);
	if (pin) *pin = (kind == BAD_VELOCITY) ? 0 : before;
	cycles(100, here);
	CHECK(*data->status && (fabs(board.position - stopped) <= 1), "nach der Rückkehr %.1f Schritte", board.position - stopped);
}
static void invalidValues(void)
{
	for (int v = 0; v < 3 * BAD_VALUES; v++)
	{
		if ((v % 3 != 0) && ((v / 3 == BAD_MAXVEL) || (v / 3 == BAD_MAXACCEL))) continue;	// unendlich ist hier erlaubt: infiniteLimits()
		isolated("invalidValue", invalidValue, v);
		isolated("invalidMoving", invalidMoving, v);
	}
}

static void infiniteLimits(void)		// unendliche Grenzen werden wie bisher begrenzt, negativ heißt ohne eigene Grenze
{
	start(320, INFINITY, 50);
	data->maxvel[0] = INFINITY;
	connected();
	const rapid_t r = rapid(66.667, 600, 1500, 0);
	CHECK((r.maxError < 0.07) && (prints == 0) && isfinite(data->maxvel[0]) && isfinite(data->maxaccel[0]), "Schleppfehler %.3f mm, maxvel %f, maxaccel %f: %s",
		  r.maxError, data->maxvel[0], data->maxaccel[0], lastText);
}

static void invalidBeforeConnect(void)	// Sollwert schon vor dem Verbinden NaN: keine Bewegung, danach normal
{
	start(320, 0, 50);
	board.position = 320 * 500;
	cycles(20, NAN);
	CHECK(*data->status && (board.speed == 0) && (prints == 2) && contains("joint 0 stopped"), "status %d, %d Hz, %d Meldungen: %s", (int)*data->status,
		  board.speed, prints, lastText);
	cycle(500);
	CHECK(board.speed == 0, "Sprung auf %d Hz", board.speed);

	*data->enable = 0;					// getrennt mit NaN, verbunden mit gültigem Sollwert: keine Meldung
	cycles(100, NAN);
	prints = 0;
	press(500);
	for (int i = 0; i < 10; i++) { cycle(500); CHECK(board.speed == 0, "Zyklus %d nach dem Verbinden: %d Hz", i, board.speed); }
	CHECK(*data->status && (prints == 1) && contains("connected"), "%d Meldungen: %s", prints, lastText);
}

static void invalidBetween(void)		// ändert sich zwischen read und update-freq, dazu Rechenüberlauf und Periode 0
{
	start(320, 0, 50);
	board.position = 320 * 500;
	cycles(10, 500);
	data->pos_scale[0] = NAN;
	pru_read(data, PERIOD);
	CHECK(isnan(*data->pos_fb[0]), "Voraussetzung: Position %f", *data->pos_fb[0]);
	data->pos_scale[0] = 320;
	*data->pos_cmd[0] = 500.05;			// Rückmeldung NaN: Mit Regelabweichung 0 führe nur noch die Vorsteuerung
	prints = 0;
	update_freq(data, PERIOD);
	pru_write(data, PERIOD);
	CHECK((board.speed == 0) && (prints == 1), "Rückmeldung NaN: gesendet %d Hz, %d Meldungen", board.speed, prints);
	cycles(1100, 500);

	cycle(1e308);						// endlich, aber die Rechnung läuft über
	CHECK((board.speed == 0) && (prints == 2), "Rechenüberlauf: gesendet %d Hz, %d Meldungen", board.speed, prints);
	cycle(500.05);						// nur die Regelabweichung zählt: (0,05 mm - Totband) * 50 * 320
	CHECK((board.speed == 750) && (data->prev_cmd[0] == 500.05) && (prints == 2), "danach %d Hz, %d Meldungen", board.speed, prints);
	cycles(300, 500);

	pru_read(data, PERIOD);
	update_freq(data, 0);
	pru_write(data, PERIOD);
	CHECK(board.speed == 0, "Periode 0: gesendet %d Hz", board.speed);
	cycles(3, 500);
	CHECK(*data->status && (board.speed == 0), "nach Periode 0: %d Hz", board.speed);
}

// C-6b: scale ist nur beim READ ungültig und vor update-freq wieder richtig, Achse 0 und 1 fahren. pos-fb ist falsch, bei unendlich 0.
// value % 3: NaN, +/- unendlich, value / 3: 1 im Geschwindigkeitsmodus
static double scaleBefore;
static void scaleBack(void) { data->pos_scale[0] = scaleBefore; }
static void invalidReadMoving(int value)
{
	const int velocity = value / 3;
	if (velocity) ctrl_type[0] = "v";
	start(320, 660, 50);
	wired = 1;
	secondJoint(-1000);
	connected();
	if (velocity) *data->vel_cmd[0] = 50;	// den Pin gibt es nur in diesem Modus
	const rapid_t r = rapid(66.667, 600, 1000, 0);
	int32_t second;
	memcpy(&second, lastWrite + 8, 4);
	CHECK(*data->status && (board.speed > 1000) && (second != 0) && (prints == 0), "Vorbereitung: %d und %d Hz, %s", board.speed, (int)second, lastText);
	const int stopsBefore = stops;
	scaleBefore = data->pos_scale[0];
	data->pos_scale[0] = invalid[value % 3];
	beforeFreq = scaleBack;
	cycle(r.x);
	CHECK((data->pos_scale[0] == 320) && ((value % 3) ? (*data->pos_fb[0] == 0) : isnan(*data->pos_fb[0])), "Voraussetzung: scale %f, Position %f", data->pos_scale[0], *data->pos_fb[0]);
	CHECK(!*data->status && *data->positionLost, "status %d, position-lost %d", (int)*data->status, (int)*data->positionLost);
	CHECK((stops == stopsBefore + 1) && (board.state != RELEASED), "kein Nullkommando im selben Zyklus");
	for (int i = 0; i < JOINTS; i++)
	{
		int32_t hz;
		memcpy(&hz, lastWrite + 4 + 4 * i, 4);
		CHECK(hz == 0, "Achse %d: gesendet %d Hz", i, (int)hz);
	}
	CHECK((prints == 2) && strstr(textBefore, "joint 0 stopped") && contains(": joint 0 with an invalid value while moving") && contains("Position lost"),
		  "%d Meldungen: %s%s", prints, textBefore, lastText);
	const double stopped = board.position;
	if (velocity) *data->vel_cmd[0] = 0;
	cycles(1000, stopped / 320);
	CHECK((prints == 2) && (stops == stopsBefore + 1) && (board.position == stopped), "%d Meldungen: %s", prints, lastText);

	press(stopped / 320);				// neu verbunden: Das erste READ ist gültig, nichts bleibt hängen
	cycles(50, stopped / 320);
	CHECK(*data->status && (*data->pos_fb[0] == *data->count[0] / 320.0) && (prints == 3) && contains("connected"), "neu verbunden: status %d, Position %f, %d Meldungen: %s",
		  (int)*data->status, *data->pos_fb[0], prints, lastText);
	if (velocity) *data->vel_cmd[0] = 10;
	cycles(50, stopped / 320 + 1);
	CHECK((board.position > stopped + 100) && (prints == 3), "fährt nicht wieder: %.1f Schritte", board.position - stopped);
}
static void invalidReadMovings(void) { ISOLATED(invalidReadMoving, 0, 5); }

static void invalidSeveral(void)		// im Stillstand je Achse eine Meldung, die anderen Achsen fahren weiter
{
	start(320, 660, 50);
	machineJoints |= 1U << 3;			// Achse 3 ist freigegeben und steht, Achse 5 ist gesperrt
	connected();
	data->pos_scale[3] = NAN;
	*data->pgain[5] = INFINITY;
	const rapid_t r = rapid(66.667, 600, 1500, 0);
	CHECK((prints == 2) && contains("joint 5 stopped"), "%d Meldungen: %s", prints, lastText);
	CHECK((data->freq[3] == 0) && (data->freq[5] == 0) && (r.maxError < 0.05), "%f, %f Hz, Achse 0 Schleppfehler %.3f mm", data->freq[3], data->freq[5], r.maxError);
	CHECK(*data->status && !*data->positionLost, "status %d, position-lost %d", (int)*data->status, (int)*data->positionLost);
}

// Achse 0 und 1 fahren. Ungültig: 0 beide, 1 nur Achse 0, 2 nur Achse 1, 3 Achse 0 und die stehende Achse 2, 4 Achse 0 und Achse 1 gesperrt,
// 5 Achse 0 und im selben Zyklus gesperrt, 6 Achse 0 und Notaus
static void invalidSeveralMoving(int kind)
{
	start(320, 660, 50);
	secondJoint(-1000);
	machineJoints |= 4;
	connected();
	const rapid_t r = rapid(66.667, 600, 1000, 0);
	int32_t second;
	memcpy(&second, lastWrite + 8, 4);
	CHECK(*data->status && (board.speed != 0) && (second != 0) && (prints == 0), "Vorbereitung: %d und %d Hz, %s", board.speed, (int)second, lastText);
	const int stopsBefore = stops;
	if (kind != 2) data->pos_scale[0] = INFINITY;
	if ((kind == 0) || (kind == 2)) *data->pos_cmd[1] = NAN;
	if (kind == 3) *data->pos_cmd[2] = NAN;
	if (kind == 4) *data->stepperEnable[1] = 0;
	if (kind == 5) beforeWrite = jointsOff;
	if (kind == 6) beforeWrite = enableOff;
	cycle(r.x);
	CHECK(!*data->status && *data->positionLost && (stops == stopsBefore + 1) && (board.state != RELEASED), "status %d, position-lost %d, %d Nullkommandos",
		  (int)*data->status, (int)*data->positionLost, stops - stopsBefore);
	const char* text = (kind == 0) ? ": joint 0 1 with an invalid value while moving" : (kind == 2) ? ": joint 1 with an invalid value while moving"
		: (kind == 6) ? ": disabled by LinuxCNC. Position lost" : ": joint 0 with an invalid value while moving";
	CHECK((prints == (((kind == 0) || (kind == 3)) ? 3 : 2)) && contains(text) && contains("Position lost"), "%d Meldungen: %s", prints, lastText);
	cycle(r.x);
	for (int i = 0; i < JOINTS; i++) CHECK((data->freq[i] == 0) && (*data->freq_cmd[i] == 0), "Achse %d danach: %f Hz", i, data->freq[i]);
	cycles(100, r.x);
	CHECK((stops == stopsBefore + 1) && !*data->status && (prints <= 3), "%d Meldungen: %s", prints, lastText);
}
static void invalidSeveralMovings(void) { ISOLATED(invalidSeveralMoving, 0, 6); }

// Es zählt der zuletzt gesendete Befehl, nicht das Fenster von 10 Zyklen: 0 bestätigte 0 Hz direkt nach der Fahrt, 1 das WRITE mit 0 Hz ging
// verloren (das Board fährt noch), 2 gerundet 1 Hz, 3 gerundet 0 Hz
static void invalidAfterMotion(int kind)
{
	static const struct { double freq[2]; int lose, lost; } v[] = {{{1000, 0}, 0, 0}, {{1000, 0}, 1, 1}, {{0.6, 0.6}, 0, 1}, {{0.4, 0.4}, 0, 0}};
	start(320, 0, 0);
	connected();
	for (int i = 0; i < 2; i++)
	{
		if (i && v[kind].lose) dropWrite = 1;
		sendFrequency(v[kind].freq[i]);
	}
	*data->pos_cmd[0] = NAN;
	update_freq(data, PERIOD);
	pru_write(data, PERIOD);
	CHECK((*data->positionLost == v[kind].lost) && (*data->status == !v[kind].lost), "Fall %d: status %d, position-lost %d", kind, (int)*data->status, (int)*data->positionLost);
	CHECK((prints == 1 + v[kind].lost) && (v[kind].lost || contains("joint 0 stopped")), "%d Meldungen: %s", prints, lastText);
	cycles(20, 0);
	CHECK((*data->positionLost == v[kind].lost) && (*data->status == !v[kind].lost), "Fall %d später: status %d, position-lost %d", kind, (int)*data->status, (int)*data->positionLost);
}
static void invalidAfterMotions(void) { ISOLATED(invalidAfterMotion, 0, 3); }

// Skalierung im Stillstand bei laufender Maschine korrigiert: 0 Hz bis zum nächsten gültigen READ, erst dann stimmt die Position.
// value % 3: vorher NaN, +/- unendlich, value / 3: 0 die nächsten 2 READ gehen verloren, 1 die Änderung kommt zwischen read und update-freq,
// 2 ebenso, aber die falsche galt nur für dieses eine read, 3 wie 2, dazu geht das nächste READ verloren
static void scaleCorrected(int value)
{
	const double wrong = invalid[value % 3];
	const int kind = value / 3, once = kind >= 2, losing = (kind == 0) ? 2 : (kind == 3) ? 1 : 0;
	start(once ? 320 : wrong, 0, 50);
	board.position = 320 * 500;
	cycles(20, 500);
	CHECK(*data->status && (board.speed == 0) && ((*data->pos_fb[0] == 500) == once), "Vorbereitung: status %d, %d Hz, Position %f", (int)*data->status, board.speed, *data->pos_fb[0]);
	prints = 0;
	if (kind == 0) data->pos_scale[0] = 320;
	else
	{
		scaleBefore = 320;
		data->pos_scale[0] = wrong;
		beforeFreq = scaleBack;
		cycle(500.05);
		CHECK(board.speed == 0, "Korrektur nach dem read: %d Hz", board.speed);
	}
	CHECK(data->pos_scale[0] == 320, "Voraussetzung: scale %f", data->pos_scale[0]);
	dropRead = losing;
	for (int i = 0; i < losing; i++)		// LinuxCNC fährt schon los
	{
		cycle(500.05);
		CHECK((board.speed == 0) && !(*data->pos_fb[0] == 500), "READ %d verloren: %d Hz, Position %f", i, board.speed, *data->pos_fb[0]);
	}
	CHECK(dropRead == 0, "Voraussetzung: %d READ nicht verloren", dropRead);
	cycle(500.05);						// gültiges READ, nur die Regelabweichung zählt: (0,05 mm - Totband) * 50 * 320
	CHECK((*data->pos_fb[0] == 500) && (board.speed == 750), "nach dem READ: %d Hz, Position %f", board.speed, *data->pos_fb[0]);
	cycles(300, 500.05);
	CHECK((board.speed == 0) && (fabs(board.position - 320 * 500.05) <= 1.5), "am Ende %d Hz, %.1f Schritte", board.speed, board.position);
	CHECK(*data->status && !*data->positionLost && (prints == once), "status %d, %d Meldungen: %s", (int)*data->status, prints, lastText);
}
static void scalesCorrected(void) { ISOLATED(scaleCorrected, 0, 11); }

// Endliche Änderung im Stillstand: Bis zum nächsten READ passen Soll- und Istposition noch zusammen, die Achse steht. Danach meldet LinuxCNC den
// Schleppfehler und sperrt sie. value 0: 160 auf 320, das nächste READ geht verloren, 1: zwischen read und update-freq, 2 und 3 ebenso 320 auf 160
static void scaleDoubled(void) { data->pos_scale[0] = 320; }
static void scaleHalved(void) { data->pos_scale[0] = 160; }
static void scaleChanged(int value)
{
	const double scale = (value / 2) ? 320 : 160, at = 160000 / scale;
	void (*const change)(void) = (value / 2) ? scaleHalved : scaleDoubled;
	start(scale, 0, 50);
	board.position = 160000;
	cycles(20, at);
	CHECK(*data->status && (board.speed == 0) && (*data->pos_fb[0] == at), "Vorbereitung: status %d, %d Hz, Position %f", (int)*data->status, board.speed, *data->pos_fb[0]);
	prints = 0;
	if (value % 2) beforeFreq = change;
	else
	{
		change();
		dropRead = 1;
	}
	cycle(at);
	CHECK((dropRead == 0) && (data->pos_scale[0] != scale), "Voraussetzung: scale %f", data->pos_scale[0]);
	CHECK((board.speed == 0) && (*data->pos_fb[0] == at), "Zyklus der Änderung: %d Hz, Position %f", board.speed, *data->pos_fb[0]);
	*data->stepperEnable[0] = 0;		// Schleppfehler
	for (int i = 0; i < 20; i++)
	{
		cycle(at);
		CHECK((board.speed == 0) && (board.position == 160000), "Zyklus %d nach der Änderung: %d Hz", i, board.speed);
	}
	CHECK(*data->pos_fb[0] == 160000 / data->pos_scale[0], "Position %f", *data->pos_fb[0]);
	CHECK(*data->status && !*data->positionLost && (prints == 0), "status %d, %d Meldungen: %s", (int)*data->status, prints, lastText);
}
static void scalesChanged(void) { ISOLATED(scaleChanged, 0, 3); }

static void fastFeedback(int direction)	// C-7: der Spike-Filter hielt die Rückmeldung ab 250 Schritten je Zyklus an, hier 498
{
	start(3000, 440, 10);
	board.position = direction * (2147483648.0 - 200000);		// Überlauf mitten in der schnellen Fahrt
	const double from = board.position / 3000;
	cycles(10, from);
	CHECK(*data->status, "nicht verbunden: %s", lastText);
	prints = 0;
	double x = from, worst = 0;
	int fast = 0;
	for (int i = 0; i < 2000; i++)
	{
		x += direction * fmin(0.4 * i, 166) * 0.001;
		const double steps = floor(board.position);				// pru_read() kommt vor der Bewegung dieses Zyklus
		const double old = *data->pos_fb[0];
		if (i % 100 == 99) dropRead = 1;						// der nächste READ holt beide Zyklen nach
		cycle(x);
		if (i % 100 == 99) continue;
		fast += fabs(*data->pos_fb[0] - old) * 3000 > 250;
		worst = fmax(worst, fabs(*data->pos_fb[0] * 3000 - steps));
		CHECK(*data->count[0] == (int32_t)(uint32_t)(int64_t)steps, "Zyklus %d: counts %d, Board %.0f", i, (int)*data->count[0], steps);
	}
	CHECK((fast > 1000) && (fabs(board.position) > 2147483648.0 + 100000), "nur %d schnelle Zyklen, Board bei %.0f", fast, board.position);
	CHECK(worst < 0.01, "Rückmeldung bis %.1f Schritte daneben", worst);
	CHECK(*data->status && (prints == 0), "status %d, %d Meldungen: %s", (int)*data->status, prints, lastText);
	if (direction > 0) INFO("498 kHz: Rückmeldung folgt in jedem Zyklus, auch über den Zählerüberlauf (%d Zyklen über 250 Schritten)", fast);
}
static void fastFeedbacks(void) { isolated("fastFeedback", fastFeedback, 1); isolated("fastFeedback", fastFeedback, -1); }

// P2-1: schon beim Laden 0 wurde nicht abgefangen (old_scale beginnt auch mit 0), pos-fb wurde NaN. value % 3: 0 und beide Vorzeichen
// winzig, value / 3: vor dem ersten Zyklus, später im Betrieb, im getrennten Zustand
static void scaleTooSmall(int value)
{
	static const double small[] = {0, 1e-21, -1e-21};
	const int when = value / 3;
	start(when ? 320 : small[value % 3], 0, 50);
	board.position = 100;
	if (when == 1) { connected(); data->pos_scale[0] = small[value % 3]; }
	if (when == 2) { *data->enable = 0; cycles(5, 0); data->pos_scale[0] = small[value % 3]; *data->enable = 1; resetEdge(0); }
	for (int i = 0; i < 10; i++)
	{
		cycle(100);
		CHECK((*data->pos_fb[0] == 100) || (*data->pos_fb[0] == (double)*data->count[0]), "Zyklus %d: Position %f, Zähler %d", i, *data->pos_fb[0], (int)*data->count[0]);
		CHECK(data->pos_scale[0] == 1.0, "Zyklus %d: Skalierung %g", i, data->pos_scale[0]);
	}
	CHECK(*data->status, "nicht verbunden: %s", lastText);
	cycles(500, 200);
	CHECK(fabs(*data->pos_fb[0] - 200) <= 2, "fährt nicht mit Skalierung 1: Position %f", *data->pos_fb[0]);
}
static void scalesTooSmall(void) { ISOLATED(scaleTooSmall, 0, 8); }

// ---------------------------------------------------------------- C-22: Wartezeit gegen den Servo-Zyklus
static void waitForReply(int n)			// read und write zusammen halten den Servo-Thread höchstens einen Zyklus auf
{
	static const struct { int timeout_us; long period, expected_us; } values[] = {
		{250, 1000000, 250}, {500, 1000000, 500}, {501, 1000000, 500}, {2000, 1000000, 500}, {50, 1000000, 50},
		{2000, 4000000, 2000}, {250, 500000, 250}, {250, 250000, 125}};
	const int timeout = values[n].timeout_us, limited = (values[n].expected_us < timeout);
	const long period = values[n].period;
	char part[40];

	reply_timeout_us = timeout;
	start(320, 660, 50);				// der Wert selbst bleibt beim Laden erlaubt
	*data->reset = 0;
	for (int i = 0; i < 1000; i++) { now += period; pru_read(data, period); update_freq(data, period); pru_write(data, period); }
	snprintf(part, sizeof(part), "reply_timeout_us=%d ", timeout);
	CHECK(prints == limited, "%d us bei %ld ns: %d Meldungen, letzte: %s", timeout, period, prints, lastText);
	CHECK(!limited || contains(part), "Meldung ohne den Wert: %s", lastText);

	*data->reset = 1;
	for (int i = 0; i < 10; i++) { now += period; pru_read(data, period); update_freq(data, period); pru_write(data, period); }
	CHECK(*data->status && (prints == limited + 1), "%d Meldungen, keine Verbindung: %s", prints, lastText);
	linkUp = 0;
	const long long begin = now;
	pru_read(data, period);
	const long long middle = now;
	update_freq(data, period);
	pru_write(data, period);
	const long long expected = 1000LL * values[n].expected_us;
	CHECK((middle - begin >= expected) && (middle - begin < expected + 10000), "%d us bei %ld ns: read wartet %lld ns", timeout, period, middle - begin);
	CHECK((now - middle >= expected) && (now - middle < expected + 10000), "%d us bei %ld ns: write wartet %lld ns", timeout, period, now - middle);
	CHECK(reply_timeout_us == timeout, "Einstellung geändert: %d", reply_timeout_us);
}
static void waitsForReply(void) { ISOLATED(waitForReply, 0, 7); }

static void periodChanges(void)			// die Grenze folgt der Periode in beide Richtungen, gemeldet wird je Kürzung einmal
{
	static const struct { long period, expected_us; } steps[] = {{500000, 250}, {4000000, 2000}, {1000000, 500}, {2000000, 1000}};

	reply_timeout_us = 2000;
	start(320, 660, 50);
	connected();
	for (unsigned n = 0; n < sizeof(steps) / sizeof(steps[0]); n++)
	{
		const long period = steps[n].period;
		const long long expected = 1000LL * steps[n].expected_us;
		const int before = prints, limited = (steps[n].expected_us < 2000);

		linkUp = 0;						// schon im ersten Takt mit der neuen Periode
		now += period;
		const long long begin = now;
		pru_read(data, period);
		const long long middle = now;
		update_freq(data, period);
		pru_write(data, period);
		linkUp = 1;
		CHECK((middle - begin >= expected) && (middle - begin < expected + 10000), "%ld ns: read wartet %lld ns", period, middle - begin);
		CHECK((now - middle >= expected) && (now - middle < expected + 10000), "%ld ns: write wartet %lld ns", period, now - middle);

		for (int i = 0; i < 100; i++)	// die Verbindung steht und bleibt bestehen
		{
			now += period;
			pru_read(data, period);
			update_freq(data, period);
			pru_write(data, period);
			CHECK(*data->status, "%ld ns, Takt %d: Verbindung weg: %s", period, i, lastText);
		}
		CHECK(prints == before + limited, "%ld ns: %d Meldungen statt %d, letzte: %s", period, prints - before, limited, lastText);
	}
}

// ---------------------------------------------------------------- C-23b: enable steht fest auf 1, „Maschine aus“ zeigt nur motion-enabled
#define MOTION_LINE "net motion-enabled motion.motion-enabled => remora.motion-enabled"

static void fixedThenCorrected(void)	// solange enable fest steht, bleibt es gesperrt (C-23), berichtigt verbindet es
{
	machineOff = 0;
	const int before = sentCount;
	press(*data->pos_fb[0]);
	cycles(100, *data->pos_fb[0]);
	CHECK(!*data->status && (sentCount == before) && contains("enabled before the machine is on"), "status %d, %d Pakete: %s", (int)*data->status, sentCount - before, lastText);
	fixedJoints = 0;
	press(*data->pos_fb[0]);
	for (int i = 0; (i < 10) && !*data->status; i++) cycle(*data->pos_fb[0]);
	cycles(100, *data->pos_fb[0]);
	CHECK(*data->status && !*data->positionLost, "danach nicht verbunden: %s", lastText);
}

static void machineOffFixedEnable(void)	// „Maschine aus“ oder Schleppfehler in Fahrt: die Achse fuhr ungebremst weiter
{
	start(320, 660, 50);
	wired = 1;
	machineJoints = 0;
	connected();
	*data->stepperEnable[0] = 1;		// setp, LinuxCNC nimmt sie nicht mehr weg
	fixedJoints = 1;
	rapid(66.667, 600, 1000, 0);
	const double before = data->freq[0];
	const int stopsBefore = stops;
	CHECK((before > 20000) && *data->status && (prints == 0), "Vorbereitung: %.0f Hz, %s", before, lastText);
	machineOff = 1;						// Regelabweichung 0, aber die Vorsteuerung (ff1gain 1) macht aus der eigenen Bewegung den nächsten Fahrbefehl
	cycle(0);
	CHECK(!*data->status && *data->positionLost, "status %d, position-lost %d", (int)*data->status, (int)*data->positionLost);
	CHECK((stops == stopsBefore + 1) && (board.state != RELEASED) && (board.speed == 0), "kein Nullkommando im selben Zyklus, %d Hz", board.speed);
	const double stopped = board.position;
	cycles(10000, 0);
	CHECK((board.position == stopped) && (stops == stopsBefore + 1), "danach %.0f Schritte, %d Nullkommandos", board.position - stopped, stops - stopsBefore);
	CHECK((prints == 1) && contains(": joint 0 enabled, but the machine is off") && contains(MOTION_LINE) && contains("Position lost"), "%d Meldungen: %s", prints, lastText);
	CHECK((unhomeEdges == 1) && !*data->homed[0] && !*data->positionLost, "%d Impulse, Referenz %d", unhomeEdges, (int)*data->homed[0]);
	INFO("enable nach status = 1 fest auf 1, Maschine aus bei %.0f Hz: Nullkommando im selben Zyklus", before);
	fixedThenCorrected();
}

// feste Achsen, dazu Stillstand oder Fahrt: 0 Achse 0 steht, 1 und 2 unbenutzte Achse 5 bei stehender und fahrender Achse 0, 3 ctrl_type=v,
// 4 und 5 Achse 0 und 1 fahren, nur eine von beiden steht fest, 6 alle Achsen
static void fixedEnableKind(int kind)
{
	static const struct { uint32_t fixed; int moving; const char* text; } v[] = {
		{1, 0, ": joint 0 enabled, but"}, {1U << 5, 0, ": joint 5 enabled, but"}, {1U << 5, 1, ": joint 5 enabled, but"}, {1, 1, ": joint 0 enabled, but"},
		{1, 1, ": joint 0 enabled, but"}, {2, 1, ": joint 1 enabled, but"}, {0x3f, 1, ": joint 0 1 2 3 4 5 enabled, but"}};
	const int moving = v[kind].moving;
	if (kind == 3) ctrl_type[0] = "v";
	start(320, 660, 50);
	wired = 1;
	if ((kind == 4) || (kind == 5)) secondJoint(-1000);
	connected();
	fixedJoints = v[kind].fixed;
	for (int i = 0; i < JOINTS; i++) if (fixedJoints & (1U << i)) *data->stepperEnable[i] = 1;
	if (kind == 3) *data->vel_cmd[0] = 50;	// den Pin gibt es nur in diesem Modus
	const double x = moving ? rapid(66.667, 600, 1000, 0).x : moveAndSettle();
	CHECK(*data->status && ((board.speed != 0) == moving) && (prints == 0), "Vorbereitung: %d Hz, %s", board.speed, lastText);
	const int stopsBefore = stops;
	const double before = board.position;

	machineOff = 1;
	cycle(x);
	CHECK(!*data->status && (*data->positionLost == moving), "status %d, position-lost %d", (int)*data->status, (int)*data->positionLost);
	CHECK((stops == stopsBefore + 1) && (board.state != RELEASED), "kein Nullkommando im selben Zyklus");
	if (kind == 3) *data->vel_cmd[0] = 0;
	cycles(1000, x);
	CHECK((prints == 1) && contains(v[kind].text) && contains(MOTION_LINE) && (contains("Position lost") == moving), "%d Meldungen: %s", prints, lastText);
	CHECK((stops == stopsBefore + 1) && (board.position == before), "%d Nullkommandos, danach %.0f Schritte", stops - stopsBefore, board.position - before);
	CHECK((unhomeEdges == moving) && (*data->homed[0] == !moving) && !*data->positionLost, "%d Impulse, Referenz %d", unhomeEdges, (int)*data->homed[0]);
	fixedThenCorrected();
}
static void fixedEnableKinds(void) { ISOLATED(fixedEnableKind, 0, 6); }

static void missingLine(int later)		// HAL-Zeile fehlt: „Maschine ein“ im Takt von status = 1 oder erst später
{
	start(320, 660, 50);
	wired = 1;
	motionWired = 0;
	if (later)
	{
		machineOff = 1;
		connected();
		cycles(100, 0);
		CHECK(*data->status && (prints == 0), "ohne „Maschine ein“ getrennt: %s", lastText);
		prints = 1;						// wie ohne connected(): „connected“ zählt mit
		machineOff = 0;
		beforeFreq = ampsOn;
	}
	cycles(100, 5);
	CHECK(!*data->status && (prints == 2) && contains(": joint 0 enabled, but the machine is off") && contains(MOTION_LINE), "status %d, %d Meldungen: %s", (int)*data->status, prints, lastText);
	CHECK((board.state != RELEASED) && (board.speed == 0) && (board.enable == 0) && (board.position == 0), "Board: Zustand %d, %d Hz, Position %.1f", board.state, board.speed, board.position);
	CHECK((stops == 2) && !*data->positionLost && *data->homed[0] && !unhomeEdges, "%d Nullkommandos, position-lost %d", stops, (int)*data->positionLost);

	motionWired = 1;					// Zeile ergänzt
	press(0);
	cycles(12, 0);
	CHECK(*data->status && (prints == 3), "danach nicht verbunden, %d Meldungen: %s", prints, lastText);
}
static void motionEnabledMissing(void) { ISOLATED(missingLine, 0, 1); }

static void motionAndJointEarly(void)	// beide schon 1: C-23 geht vor, seine Meldung nennt die Achse
{
	start(320, 660, 50);
	*data->stepperEnable[0] = *data->motionEnabled = 1;
	cycles(100, 0);
	CHECK(!*data->status && (sentCount == 0) && (prints == 1) && contains("not connected, joint 0 enabled before"), "%d Pakete, %d Meldungen: %s", sentCount, prints, lastText);
}
static void motionEnabledEarly(void)	// Pin fest auf 1 oder Maschine noch an, Zeitpunkte wie bei enabledEarly()
{
	ISOLATED(enabledEarly, 32, 39);
	isolatedCase = motionAndJointEarly;
	isolated("motionAndJointEarly", runCase, 0);
}

static double jog(double x)				// rund 7 mm mit 600 mm/s^2 und bis 50 mm/s, danach Stillstand
{
	double v = 0;
	for (int i = 0; i < 300; i++)
	{
		v = (i < 150) ? fmin(v + 0.6, 50) : fmax(v - 0.6, 0);
		cycle(x += v * 0.001);
	}
	cycles(1000, x);
	CHECK((board.speed == 0) && (fabs(*data->pos_fb[0] - x) < 0.02), "Fahrt bis %.3f: Position %.3f, %d Hz", x, *data->pos_fb[0], board.speed);
	return x;
}

static void machineOnOffAt(int later)	// richtig verdrahtet, „Maschine ein“ im Takt von status = 1 oder erst später: nie eine Abschaltung
{
	double x = 0, v = 0;
	start(320, 660, 50);
	wired = 1;
	machineOff = later;
	connected();
	for (int n = 0; n < 4; n++)
	{
		if (n || later)
		{
			machineOff = 1;
			cycles(1 + 50 * n, x);
			CHECK(!*data->motionEnabled && !*data->stepperEnable[0], "Voraussetzung: Maschine aus");
			machineOff = 0;
			beforeFreq = ampsOn;
		}
		x = jog(x);
		CHECK(*data->motionEnabled && *data->stepperEnable[0], "Voraussetzung: Maschine ein");
		CHECK(*data->status && !*data->positionLost && *data->homed[0] && (stops == 1) && (prints == 0), "Durchgang %d: status %d, %d Nullkommandos, %d Meldungen: %s", n,
			  (int)*data->status, stops, prints, lastText);
	}
	for (int i = 0; i < 500; i++)
	{
		v = fmin(v + 0.6, 50);
		cycle(x += v * 0.001);
	}
	CHECK(*data->status && (board.speed > 15000) && (prints == 0), "Vorbereitung: %d Hz, %s", board.speed, lastText);
	machineOff = 1;						// F2 in Fahrt: die alte Meldung, nicht die der fehlenden HAL-Zeile
	cycle(x);
	CHECK(!*data->status && *data->positionLost && (stops == 2) && (board.state != RELEASED), "status %d, %d Nullkommandos", (int)*data->status, stops);
	cycles(1000, x);
	CHECK((prints == 1) && contains(": joint 0 disabled while moving") && (unhomeEdges == 1), "%d Meldungen: %s", prints, lastText);
	machineOff = 0;
	press(*data->pos_fb[0]);
	cycles(10, *data->pos_fb[0]);
	CHECK(*data->status && !*data->positionLost, "danach nicht verbunden: %s", lastText);
}
static void machineOnOff(void) { ISOLATED(machineOnOffAt, 0, 1); }

// Neue Maschine ohne Notaus-Taster, verdrahtet wie LinuxCNC/remora-rt1052-basic: remora.enable und remora.reset kommen nur aus iocontrol, also von den
// Knöpfen am Bildschirm, remora.status geht direkt auf emc-enable-in. Alle Eingänge des Boards sind 0.
static void noEstopButton(void)
{
	double x = 0;
	start(320, 660, 50);
	wired = 1;
	*data->enable = 0;					// user-enable-out, LinuxCNC startet im Notaus
	*data->reset = 0;					// user-request-enable
	machineOff = 1;
	cycles(200, 0);
	CHECK(!*data->status && (sentCount == 0) && (prints == 0) && (board.inputs == 0), "im Notaus: %d Pakete, %s", sentCount, lastText);
	for (int n = 0; n < 2; n++)
	{
		prints = 0;
		*data->enable = 1;				// „Notaus lösen“ am Bildschirm
		*data->reset = 1;
		cycles(20, x);
		*data->reset = 0;				// der Impuls ist kurz
		cycles(100, x);
		CHECK(*data->status && (prints == 1) && contains("connected"), "Durchgang %d nicht frei: %s", n, lastText);
		machineOff = 0;					// „Maschine ein“
		beforeFreq = ampsOn;
		x = jog(x);
		CHECK(*data->status && (prints == 1) && (fabs(board.position - x * 320) <= 2), "Durchgang %d: status %d, %.0f Schritte: %s", n, (int)*data->status, board.position, lastText);
		machineOff = 1;					// „Maschine aus“ und Notaus am Bildschirm
		cycles(100, x);
		CHECK(*data->status && (prints == 1), "Maschine aus im Stillstand: %s", lastText);
		*data->enable = 0;
		cycles(100, x);
		CHECK(!*data->status && !*data->positionLost && *data->homed[0] && (board.state != RELEASED), "Notaus am Bildschirm: status %d", (int)*data->status);
	}
}

int main(int argc, char** argv)
{
	#define CASE(group, run) {group, #run, run}
	static const struct { const char* group; const char* name; void (*run)(void); } cases[] = {
		CASE("gruen", rapidMove), CASE("gruen", rapidNegativeScale), CASE("gruen", rapidWithLoss), CASE("gruen", lostReplies),
		CASE("gruen", wrongReplies), CASE("gruen", ackOfRead), CASE("gruen", ackOfLastWrite), CASE("gruen", lateReplies),
		CASE("gruen", estopReply), CASE("gruen", packetContents), CASE("gruen", limitsAndEnable), CASE("gruen", scaleZeroWhileRunning),
		CASE("gruen", pinList),
		CASE("verbinden", connectSequence), CASE("verbinden", loseEachPacket), CASE("verbinden", noAnswer), CASE("verbinden", lateAnswer),
		CASE("verbinden", otherFirmware), CASE("verbinden", lockedBoards), CASE("verbinden", otherUser), CASE("verbinden", oldRelease), CASE("verbinden", sameNumbers), CASE("verbinden", neverReleasedAll),
		CASE("verbinden", inputsHeldAll), CASE("verbinden", releaseEndsAll), CASE("verbinden", aborts), CASE("verbinden", abortBeforeAnswer), CASE("verbinden", lostStopsAll),
		CASE("verbinden", rejectedWrite), CASE("verbinden", foreignEstops), CASE("verbinden", quiet),
		CASE("position", stopsAtRest), CASE("position", stopsInMotion), CASE("position", jointsOffInMotion), CASE("position", jointsOffAtRest), CASE("position", fixedEnable), CASE("position", notWired), CASE("position", lateHomed),
		CASE("position", unusedJoints), CASE("position", motionWindows), CASE("position", stepsAfterReleaseAll), CASE("position", controllerAtRest),
		CASE("position", overflows), CASE("position", shortRestart), CASE("position", restartLocked),
		CASE("C-1", boardRestart), CASE("C-8", stopCommand), CASE("C-15", severalAttempts),
		CASE("C-6", invalidValues), CASE("C-6", infiniteLimits), CASE("C-6", invalidBeforeConnect), CASE("C-6", invalidBetween), CASE("C-6", invalidReadMovings), CASE("C-6", invalidSeveral),
		CASE("C-6", invalidSeveralMovings), CASE("C-6", invalidAfterMotions), CASE("C-6", scalesCorrected), CASE("C-6", scalesChanged),
		CASE("C-7", fastFeedbacks), CASE("C-16", loadAndUnload), CASE("C-22", waitsForReply), CASE("C-22", periodChanges), CASE("P2-1", scalesTooSmall),
		CASE("C-23", enabledEarlyAll), CASE("C-23", enabledSeveral), CASE("C-23", enabledNoAnswer), CASE("C-23", quickReset),
		CASE("C-23b", machineOffFixedEnable), CASE("C-23b", fixedEnableKinds), CASE("C-23b", motionEnabledMissing), CASE("C-23b", motionEnabledEarly),
		CASE("C-23b", machineOnOff), CASE("C-23b", noEstopButton)};
	const char* what = (argc > 1) ? argv[1] : "gruen";

	int found = 0;
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		if (strcmp(what, cases[i].group)) continue;
		found++;
		isolatedCase = cases[i].run;
		isolated(cases[i].name, runCase, 0);
	}
	CHECK(found > 0, "unbekannter Fall %s", what);
	return result();
}
