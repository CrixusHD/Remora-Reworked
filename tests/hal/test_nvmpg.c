// Unveränderte Komponente nvmpg.c (Handrad) mit echten LinuxCNC-Headern. HAL-Funktionen und Sockets sind Attrappen.
// Aufruf: test_nvmpg tasten | laden
#include "hal_attrappe.h"

static uint8_t lastPacket[64];
static int packets, sendErrors, sendFails;
static ssize_t displaySend(int s, const void* packet, size_t n, int flags)
{
	CHECK(n == 57, "Paket mit %d Bytes", (int)n);
	if (sendFails) { sendErrors++; errno = EAGAIN; return -1; }
	memcpy(lastPacket, packet, (n < sizeof(lastPacket)) ? n : sizeof(lastPacket));
	packets++;
	return (ssize_t)n;
}

#define send displaySend
#include "../../LinuxCNC/components/NVMPG/nvmpg.c"
#undef send

// ---------------------------------------------------------------- Ablauf: 1 ms Servo-Takt, Anzeige 4-mal je Sekunde wie im Beispiel
static void cycles(int n) { while (n-- > 0) update(data, 1000000); }

static void start(void)
{
	CHECK(rtapi_app_main() == 0, "rtapi_app_main() schlägt fehl");
	*data->updateFreq = 4;
	*data->mpgX1inc = 0.001;
	*data->commsStatus = 1;
	cycles(100);						// mitten zwischen zwei Anzeigen
}

static int axis(void)					// ausgewählte Achse, -1: keine oder mehrere
{
	const int selected[] = {*data->xSelect, *data->ySelect, *data->zSelect, *data->aSelect, *data->bSelect, *data->cSelect};
	int found = -1, n = 0;
	for (int i = 0; i < 6; i++) if (selected[i]) { found = i; n++; }
	return (n == 1) ? found : -1;
}

static void shortPress(void)			// C-13: 30 ms, die Anzeige läuft nur alle 250 ms
{
	start();
	for (int i = 1; i <= 12; i++)
	{
		*data->axisDown = 1;
		cycles(1);
		CHECK(axis() == i % 6, "Druck %d wirkt nicht im selben Takt: Achse %d", i, axis());
		cycles(29);
		*data->axisDown = 0;
		cycles(30);
		CHECK(axis() == i % 6, "Druck %d: Achse %d statt %d", i, axis(), i % 6);
	}
	*data->axisUp = 1;
	cycles(1);
	*data->axisUp = 0;
	cycles(1000);
	CHECK(axis() == 5, "Druck von einem Takt: Achse %d statt 5", axis());
	CHECK(lastPacket[offsetof(mpgData_t, axis_select)] == 5, "Anzeige: Achse %d", lastPacket[offsetof(mpgData_t, axis_select)]);
}

static void heldButton(void)			// ein Druck wirkt einmal, egal wie lange; Loslassen wirkt nicht
{
	start();
	*data->axisDown = 1;
	*data->multiplierInc = 1;
	cycles(3000);
	CHECK((axis() == 1) && (fabs(*data->mpgScale - 0.01) < 1e-12), "gehalten: Achse %d, Schrittweite %f", axis(), *data->mpgScale);
	*data->axisDown = 0;
	*data->multiplierInc = 0;
	cycles(3000);
	CHECK((axis() == 1) && (fabs(*data->mpgScale - 0.01) < 1e-12), "losgelassen: Achse %d, Schrittweite %f", axis(), *data->mpgScale);
}

static void bothButtons(void)			// die zweite Taste zählt, die noch gehaltene erste nicht noch einmal
{
	start();
	*data->axisUp = 1;
	cycles(400);
	CHECK(axis() == 5, "auf: Achse %d", axis());
	*data->axisDown = 1;
	cycles(400);
	CHECK(axis() == 0, "ab bei gehaltenem auf: Achse %d", axis());
	*data->axisUp = 0;
	cycles(400);
	CHECK(axis() == 0, "auf losgelassen: Achse %d", axis());
	*data->axisDown = 0;
	cycles(400);
	*data->axisUp = *data->axisDown = 1;
	cycles(400);
	CHECK(axis() == 5, "beide im selben Takt: Achse %d", axis());
}

static void multiplier(void)
{
	static const double scales[] = {0.01, 0.1, 1.0, 0.001};
	start();
	CHECK(fabs(*data->mpgScale - 0.001) < 1e-12, "vor dem ersten Druck: Schrittweite %f statt x1", *data->mpgScale);	// C-18
	for (int i = 0; i < 8; i++)
	{
		*data->multiplierInc = 1;
		cycles(1);
		CHECK(fabs(*data->mpgScale - scales[i % 4]) < 1e-12, "Druck %d: Schrittweite %f statt %f", i, *data->mpgScale, scales[i % 4]);
		*data->multiplierInc = 0;
		cycles(20);
	}
	CHECK(axis() == 0, "Achse geändert: %d", axis());
	*data->mpgX1inc = 0.002;
	cycles(1);
	CHECK(fabs(*data->mpgScale - 0.002) < 1e-12, "mpg-x1-inc im Betrieb geändert: Schrittweite %f", *data->mpgScale);
	*data->mpgX1inc = NAN;
	cycles(1);
	CHECK(*data->mpgScale == 0, "mpg-x1-inc ungültig: Schrittweite %f", *data->mpgScale);
	*data->mpgX1inc = 1e308;			// Überlauf erst durch x10
	*data->multiplierInc = 1;
	cycles(1);
	CHECK(*data->mpgScale == 0, "Überlauf: Schrittweite %f", *data->mpgScale);
}

static int moving(int n)				// Position ändert sich in jedem Takt, Ergebnis: gesendete Pakete
{
	packets = 0;
	while (n-- > 0) { *data->xPos += 0.01; cycles(1); }
	return packets;
}

static void displayAfterPress(void)		// die neue Achse und Schrittweite gelten sofort, also zeigt die Anzeige sie auch sofort
{
	start();
	cycles(1000);
	packets = 0;
	*data->axisDown = 1;
	cycles(1);
	CHECK((packets == 1) && (lastPacket[offsetof(mpgData_t, axis_select)] == 1), "Achse nach einem Takt: %d Pakete, Anzeige %d", packets,
		  lastPacket[offsetof(mpgData_t, axis_select)]);
	cycles(20);
	*data->axisDown = 0;
	cycles(1000);
	CHECK(packets == 1, "gehalten und losgelassen: %d Pakete statt 1", packets);
	*data->multiplierInc = 1;
	cycles(1);
	CHECK((packets == 2) && (lastPacket[offsetof(mpgData_t, mpg_multiplier)] == 1), "Schrittweite nach einem Takt: %d Pakete, Anzeige %d", packets,
		  lastPacket[offsetof(mpgData_t, mpg_multiplier)]);

	cycles(2);							// das Board reicht das letzte Paket noch weiter und würde ein weiteres verlieren
	*data->axisDown = 1;
	cycles(3);
	CHECK(packets == 2, "nächstes Paket nach weniger als 6 ms");
	cycles(6);
	CHECK((packets == 3) && (lastPacket[offsetof(mpgData_t, axis_select)] == 2), "nach 12 ms: %d Pakete, Anzeige %d", packets,
		  lastPacket[offsetof(mpgData_t, axis_select)]);

	*data->axisDown = *data->multiplierInc = 0;
	for (int i = 0; i < 260; i++)		// auch direkt nach einem Anzeigetakt, der nichts zu senden hatte
	{
		cycles(251);
		packets = 0;
		*data->multiplierInc = 1;
		cycles(1);
		CHECK(packets == 1, "Druck %d: %d Pakete im selben Takt", i, packets);
		*data->multiplierInc = 0;
		cycles(i);
	}

	cycles(1000);
	sendFails = 1;						// Wiederholungen nur im normalen Anzeigetakt
	*data->axisDown = 1;
	cycles(1);
	CHECK(sendErrors == 1, "%d Versuche im ersten Takt", sendErrors);
	cycles(200);
	CHECK(sendErrors == 1, "%d Versuche in 200 ms", sendErrors);
	cycles(100);
	CHECK(sendErrors == 2, "%d Versuche in 300 ms", sendErrors);
}

static void updateFrequency(void)		// ungültig: 4 Hz wie im Beispiel; höher als der Servo-Takt: jeder Takt
{
	static const double invalid[] = {0, -0.0, -4, NAN, INFINITY, -INFINITY};
	start();
	CHECK((moving(2000) >= 7) && (packets <= 9), "4 Hz: %d Pakete in 2 s", packets);
	for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
	{
		*data->updateFreq = invalid[i];
		CHECK((moving(2000) >= 7) && (packets <= 9), "update-freq %f: %d Pakete in 2 s statt 8", invalid[i], packets);
	}
	*data->updateFreq = 5000;
	CHECK(moving(1000) == 1000, "5000 Hz: %d Pakete in 1000 Takten", packets);
	*data->updateFreq = 1e-300;
	CHECK(moving(1000) == 0, "1e-300 Hz: %d Pakete", packets);
}

static void display(void)				// die Anzeige behält ihren Takt und bekommt den letzten Stand
{
	start();
	cycles(1000);
	packets = 0;
	for (int i = 0; i < 40; i++)
	{
		*data->axisDown = 1;
		cycles(25);
		*data->axisDown = 0;
		cycles(25);
	}
	CHECK(packets == 40, "%d Pakete für 40 Tastendrücke", packets);
	cycles(250);
	CHECK(lastPacket[offsetof(mpgData_t, axis_select)] == axis(), "Anzeige: Achse %d statt %d", lastPacket[offsetof(mpgData_t, axis_select)], axis());
	packets = 0;
	cycles(2000);
	CHECK(packets == 0, "%d Pakete ohne Änderung", packets);
	CHECK((moving(2000) >= 7) && (packets <= 9), "%d Pakete in 2 s Fahrt statt 8", packets);
	*data->xPos = 0;
	cycles(300);
	packets = 0;

	*data->commsStatus = 0;				// ohne Verbindung nichts senden, danach den Stand nachholen
	*data->multiplierInc = 1;
	cycles(1000);
	CHECK(packets == 0, "sendet ohne Verbindung");
	*data->commsStatus = 1;
	cycles(300);
	CHECK((packets == 1) && (lastPacket[offsetof(mpgData_t, mpg_multiplier)] == 1), "%d Pakete, Schrittweite %d", packets,
		  lastPacket[offsetof(mpgData_t, mpg_multiplier)]);
}

static void displayNotSent(void)		// scheitert das Senden, bleibt der Stand vorgemerkt, versucht wird es im Anzeigetakt
{
	start();
	cycles(1000);
	packets = prints = 0;
	sendFails = 1;
	*data->axisDown = 1;
	*data->multiplierInc = 1;
	cycles(30);
	*data->axisDown = 0;				// das Loslassen meldet nichts Neues
	*data->multiplierInc = 0;
	cycles(1970);
	CHECK((sendErrors >= 7) && (sendErrors <= 9), "%d Versuche in 2 s statt 8", sendErrors);
	CHECK((packets == 0) && (prints == 1), "%d Pakete, %d Meldungen statt einer", packets, prints);
	sendFails = 0;
	cycles(300);
	CHECK((packets == 1) && (lastPacket[offsetof(mpgData_t, axis_select)] == 1) && (lastPacket[offsetof(mpgData_t, mpg_multiplier)] == 1),
		  "nach dem Fehler %d Pakete, Achse %d, Schrittweite %d", packets, lastPacket[offsetof(mpgData_t, axis_select)],
		  lastPacket[offsetof(mpgData_t, mpg_multiplier)]);
	cycles(2000);
	CHECK(packets == 1, "%d Pakete ohne Änderung", packets - 1);
	sendFails = 1;
	*data->axisDown = 1;
	cycles(1000);
	CHECK(prints == 2, "nächster Fehler: %d Meldungen statt 2", prints);
}

static void (*isolatedCase)(void);
static void runCase(int unused) { isolatedCase(); }

int main(int argc, char** argv)
{
	#define CASE(group, run) {group, #run, run}
	static const struct { const char* group; const char* name; void (*run)(void); } cases[] = {
		CASE("tasten", shortPress), CASE("tasten", heldButton), CASE("tasten", bothButtons), CASE("tasten", multiplier), CASE("tasten", display),
		CASE("tasten", displayNotSent), CASE("tasten", displayAfterPress), CASE("tasten", updateFrequency),
		CASE("laden", loadAndUnload)};
	const char* what = (argc > 1) ? argv[1] : "tasten";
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
