// C-11 / B-8: ein invertierter Ausgang ist im sicheren Zustand high und muss das vom Anlegen an sein, nicht erst mit dem ersten
// Servo-Takt. Alle anderen Ausgänge beginnen low. Angelegt wie in der Firmware: JSON -> createDigitalPin().
#include "modules/digitalPin/digitalPin.h"
#include "check.h"
#include "fakes/link.h"
#include "firmware_globals.h"

static constexpr uint32_t PIN = 1U << 7;
static int wrongLevel;								// Ausgang getrieben und dabei nicht auf dem sicheren Pegel
static bool safeLevel;

static void watch(GPIO_Type* gpio, uint32_t, uint32_t after)
{
	if ((gpio == GPIO2) && ((gpio->GDIR & PIN) != 0U) && (((after & PIN) != 0U) != safeLevel)) wrongLevel++;
}

static void create(const char* mode, const char* invert)
{
	comms = new RemoraComms();
	fakeLink::startBoard();
	servoThread = new pruThread(GPT2, GPT2_IRQn, servo_freq);
	newModuleConfig();
	module["Pin"] = "P2_7";
	module["Mode"] = mode;
	module["Data Bit"] = 3;
	if (invert != nullptr) module["Invert"] = invert;
	CHECK(createDigitalPin() == LOCK_NONE, "%s: abgelehnt", mode);
}

static bool level() { return (fakeGpio[2].DR & PIN) != 0U; }

// before: Pegel im Datenregister vor dem Anlegen
static void output(const char* invert, bool safe, bool before)
{
	const char* name = (invert == nullptr) ? "ohne Invert" : invert;
	fakeOnGpio = nullptr;
	fakeGpio[2].GDIR = 0;
	fakeGpio[2].change(before ? PIN : 0U);
	wrongLevel = 0;
	safeLevel = safe;
	fakeOnGpio = watch;
	create("Output", invert);
	CHECK((fakeGpio[2].GDIR & PIN) != 0U, "%s: kein Ausgang", name);
	CHECK(level() == safe, "Invert %s: nach dem Anlegen %s", name, level() ? "high" : "low");
	for (int i = 0; i < 5; i++) servoThread->run();
	CHECK((level() == safe) && (wrongLevel == 0), "Invert %s: ohne Verbindung nicht auf dem sicheren Pegel (%d mal)", name, wrongLevel);

	fakeOnGpio = nullptr;							// ab hier darf der Ausgang schalten
	for (int i = 0; i < 4; i++) { fakeLink::send(); comms->runModule(); }
	fakeLink::command.outputs = 1U << 3;
	fakeLink::send();
	comms->runModule();
	servoThread->run();
	CHECK(level() != safe, "Invert %s: schaltet nicht ein", name);
	fakeLink::command.outputs = 0U;
	fakeLink::send();
	comms->runModule();
	servoThread->run();
	CHECK(level() == safe, "Invert %s: schaltet nicht aus", name);
}

int main()
{
	for (bool before : {false, true})
	{
		output("True", true, before);
		output("False", false, before);
		output(nullptr, false, before);
	}

	// andere Nutzer von Pin: Ausgang beginnt low
	fakeGpio[2].change(PIN);
	Pin other("P2_7", OUTPUT);
	CHECK(!level(), "Pin ohne Pegelangabe beginnt high");

	// ein invertierter Eingang bleibt ein Eingang
	fakeGpio[2].change(0U);
	create("Input", "True");
	servoThread->run();
	CHECK(((fakeGpio[2].GDIR & PIN) == 0U) && !level(), "invertierter Eingang wird getrieben");
	CHECK((txData.inputs & (1U << 3)) != 0U, "invertierter Eingang: low wird nicht als 1 gemeldet");
	return result();
}
