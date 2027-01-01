// C-13: Tasten des Handrads (NVMPG). Das Modul leert den Empfangspuffer in jedem Servo-Takt, läuft nach einem Überlauf weiter und
// lässt keine Taste gedrückt stehen. Angelegt wie in der Firmware: JSON -> createNVMPG(). Nachgebildet ist der LPUART (fake_modules.h).
#include "modules/nvmpg/nvmpg.cpp"
#include "check.h"
#include "fakes/link.h"
#include "firmware_globals.h"

Module* MPG;
mpgData_t mpgData;
volatile mpgData_t* ptrMpgData = &mpgData;
volatile uint16_t* ptrNVMPGInputs;

static uint16_t inputs() { return txData.NVMPGinputs; }
static uint16_t bit(int button) { return (uint16_t)(1U << (button - 2)); }
static void down(int button) { fakeLpuart.receive((uint8_t)button); }
static void up(int button) { fakeLpuart.receive((uint8_t)(0x80 | button)); }
static uint16_t tick() { servoThread->run(); return inputs(); }

static void create()
{
	fakeLpuart = FakeLpuart();
	txData.NVMPGinputs = 0;
	servoThread = new pruThread(GPT2, GPT2_IRQn, servo_freq);
	newModuleConfig();
	module["Comment"] = "NVMPG";
	CHECK(createNVMPG() == LOCK_NONE, "abgelehnt");
}

static void everyButton()
{
	create();
	CHECK(tick() == 0U, "Taste ohne Empfang");
	for (int button = 2; button <= 15; button++)
	{
		down(button);
		for (int i = 0; i < 50; i++) CHECK(tick() == bit(button), "Taste %d gedrückt: 0x%04x", button, inputs());
		up(button);
		for (int i = 0; i < 50; i++) CHECK(tick() == 0U, "Taste %d losgelassen: 0x%04x", button, inputs());
	}
	down(3); down(5);
	CHECK(tick() == (bit(3) | bit(5)), "zwei Tasten: 0x%04x", inputs());
	up(3);
	CHECK(tick() == bit(5), "eine davon losgelassen: 0x%04x", inputs());
}

static void burst()								// mehrere Bytes in einem Takt: alle im selben Takt, kein Druck und kein Loslassen geht unter
{
	create();
	down(2); down(3); down(4); down(5);
	CHECK(tick() == (bit(2) | bit(3) | bit(4) | bit(5)), "4 Bytes in einem Takt: 0x%04x", inputs());
	up(2); up(3); up(4); up(5);
	CHECK(tick() == 0U, "4-mal losgelassen: 0x%04x", inputs());

	down(2); up(2); down(3); up(3);
	CHECK(tick() == (bit(2) | bit(3)), "kurzer Druck nicht sichtbar: 0x%04x", inputs());
	CHECK(tick() == 0U, "kurzer Druck bleibt stehen: 0x%04x", inputs());

	down(6);
	tick();
	up(6); down(6);
	CHECK(tick() == 0U, "Loslassen vor dem nächsten Druck nicht sichtbar: 0x%04x", inputs());
	CHECK(tick() == bit(6), "nächster Druck fehlt: 0x%04x", inputs());
	up(6); down(6);
	tick();
	up(6);										// kommt, während der zweite Druck noch aussteht
	CHECK(tick() == bit(6), "zweiter Druck fehlt: 0x%04x", inputs());
	CHECK(tick() == 0U, "nach dem Loslassen: 0x%04x", inputs());
}

static void overrun()							// mehr als 4 Bytes: das Loslassen kann dabei sein, danach geht der Empfang weiter
{
	create();
	down(7);
	tick();
	down(2); down(3); down(4); down(5); up(7); up(5);
	CHECK(fakeLpuart.stat == kLPUART_RxOverrunFlag, "kein Überlauf nachgebildet");
	CHECK(tick() == (bit(2) | bit(3) | bit(4) | bit(5)), "vor dem Überlauf empfangen: 0x%04x", inputs());
	CHECK(fakeLpuart.stat == 0U, "Fehlerflags stehen noch: 0x%x", (unsigned)fakeLpuart.stat);
	for (int i = 0; i < 100; i++) CHECK(tick() == 0U, "nach dem Überlauf steht eine Taste: 0x%04x", inputs());
	down(9);
	CHECK(tick() == bit(9), "kein Empfang nach dem Überlauf: 0x%04x", inputs());
	up(9);
	CHECK(tick() == 0U, "Loslassen nach dem Überlauf: 0x%04x", inputs());
}

static void lineErrors()
{
	create();
	down(4);
	tick();
	fakeLpuart.receive(0x00, LPUART_DATA_FRETSC_MASK);		// Kabel ab: Leitung bleibt low
	CHECK(tick() == 0U, "Rahmenfehler: Taste bleibt stehen 0x%04x", inputs());
	fakeLpuart.receive(0x03, LPUART_DATA_FRETSC_MASK);
	CHECK((tick() == 0U) && (tick() == 0U), "Byte mit Rahmenfehler drückt eine Taste: 0x%04x", inputs());
	down(5); fakeLpuart.receive(0x00, LPUART_DATA_FRETSC_MASK);
	CHECK((tick() == 0U) && (tick() == 0U), "Druck direkt vor dem Rahmenfehler: 0x%04x", inputs());
	down(5);
	tick();
	up(5); down(5); fakeLpuart.receive(0x00, LPUART_DATA_FRETSC_MASK); down(6);
	CHECK(tick() == bit(6), "Rahmenfehler zwischen zwei Tasten: 0x%04x", inputs());
	up(6);
	CHECK(tick() == 0U, "Loslassen nach dem Rahmenfehler: 0x%04x", inputs());
	down(5);
	tick();
	fakeLpuart.receive(0x00, LPUART_DATA_FRETSC_MASK); down(5);		// das Loslassen bleibt sichtbar, der neue Druck folgt im nächsten Takt
	CHECK(tick() == 0U, "gehaltene Taste nach dem Rahmenfehler: 0x%04x", inputs());
	CHECK(tick() == bit(5), "neuer Druck nach dem Rahmenfehler: 0x%04x", inputs());
	up(5);
	CHECK(tick() == 0U, "losgelassen: 0x%04x", inputs());
	fakeLpuart.receive(0x03, LPUART_DATA_NOISY_MASK);
	CHECK(tick() == bit(3), "Byte mit Störung, aber gültigem Rahmen: 0x%04x", inputs());
	CHECK(fakeLpuart.stat == 0U, "Fehlerflags stehen noch: 0x%x", (unsigned)fakeLpuart.stat);

	const int before = fakeLpuartSends;
	fakeLpuart.receive(0x00);
	fakeLpuart.receive(0x81);
	up(3);
	MPG->configure();
	CHECK(tick() == 0U, "ungültige Tastennummern: 0x%04x", inputs());
	CHECK(fakeLpuartSends == before + 1, "Anzeige im selben Takt: %d Pakete", fakeLpuartSends - before);
}

static void invalidBytes()							// nur 0x0_ und 0x8_ sind Tasten, alles andere ändert nichts
{
	create();
	down(9);
	tick();
	for (int value = 0; value < 256; value++)
	{
		const int button = value & 0x0f;
		if (((value & 0x70) == 0) && (button >= 2)) continue;
		fakeLpuart.receive((uint8_t)value);
		CHECK((tick() == bit(9)) && (tick() == bit(9)), "Byte 0x%02x: 0x%04x", value, inputs());
	}
	up(9);
	CHECK(tick() == 0U, "losgelassen: 0x%04x", inputs());
}

static void randomEvents()							// beliebige Folgen ohne Überlauf: jeder Tastenstand kommt spätestens im nächsten Takt an
{
	create();
	uint32_t seed = 1;
	uint16_t held = 0;
	int bad = 0;
	for (int i = 0; i < 200000; i++)
	{
		uint16_t touched = 0;
		seed = seed * 1103515245U + 12345U;
		for (uint32_t n = (seed >> 16) % 5U; n > 0U; n--)
		{
			seed = seed * 1103515245U + 12345U;
			const int button = 2 + (int)((seed >> 16) % 14U);
			((held & bit(button)) != 0U) ? up(button) : down(button);
			held ^= bit(button);
			touched |= bit(button);
		}
		const uint16_t before = inputs();
		const uint16_t now = tick();
		if ((touched & ~(before ^ now)) != 0) bad++;			// jede Änderung ist eine Flanke, auch Druck und Loslassen in einem Takt
		if ((i % 7 == 0) && (tick() != held)) bad++;
	}
	CHECK(bad == 0, "%d Abweichungen", bad);
}

int main()
{
	everyButton();
	burst();
	overrun();
	lineErrors();
	invalidBytes();
	randomEvents();
	return result();
}
