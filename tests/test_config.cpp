// Prüfung der Konfiguration beim Start (D-12): configLoader.cpp, moduleConfig.h und die create...()-Funktionen aller Module.
// Echt ist der ganze Weg vom JSON-Text bis zum angelegten Modul, nachgebildet ist nur die Hardware. Die Reihenfolge der
// Aufrufe in load() entspricht ST_SETUP in remora-rt1052.cpp, main() selbst läuft am PC nicht.
#include "config/configLoader.cpp"
#include "modules/encoder/encoder.cpp"
#include "modules/nvmpg/nvmpg.cpp"
#include "modules/pwm/spindlePwm.cpp"
#include "modules/qdc/qdc.cpp"
#include "modules/qdc/portInterrupt.cpp"
#include "thread/createThreads.h"
#include "check.h"
#include <string>
#include <vector>

// ---------------------------------------------------------------- was die Firmware in remora-rt1052.cpp anlegt
bool hasBaseThread, hasServoThread, hasDMAthread, hasQDC, DMAthreadRunning;
const char* board;
Module* MPG;
mpgData_t mpgData;
volatile mpgData_t* ptrMpgData = &mpgData;
volatile uint16_t* ptrNVMPGInputs;
volatile float* ptrSetPoint[VARIABLES];
volatile float* ptrProcessVariable[VARIABLES];

#define ARM_SLOT_SIZE 16					// JSON_OBJECT_SIZE(1) auf dem Cortex-M7, am PC größer

struct Loaded
{
	lockReason_t reason;
	int module;
	size_t armBytes;						// Bedarf im JSON-Puffer auf dem Board
	ConfigClaims claimed;
};

static size_t slots(JsonVariant v)
{
	size_t n = 0;
	for (JsonPair p : v.as<JsonObject>()) n += 1 + slots(p.value());
	for (JsonVariant e : v.as<JsonArray>()) n += 1 + slots(e);
	return n;
}

static DynamicJsonDocument big(4 * JSON_BUFF_SIZE), small(1000);	// am PC braucht ein Eintrag mehr Platz als auf dem Board

static Loaded load(const std::string& json, bool smallBuffer = false, lockReason_t before = LOCK_NONE)	// before: Grund vor dem Laden
{
	DynamicJsonDocument& doc = smallBuffer ? small : big;

	hasBaseThread = hasServoThread = hasDMAthread = hasQDC = false;
	base_freq = PRU_BASEFREQ;
	servo_freq = PRU_SERVOFREQ;
	board = nullptr;
	fakeEncoders = 0;
	fakeXbarPins = 0;

	ConfigLoader loader;
	if (before != LOCK_NONE) loader.fail(before);
	const bool parsed = loader.parse(doc, json.data(), json.size());
	if (parsed)
	{
		loader.checkTopLevel(doc);
		board = doc["Board"];
		loader.loadThreads(doc);
	}
	createThreads();
	if (parsed) loader.loadModules(doc);
	else ModuleConfig::claimed = ConfigClaims();

	CHECK(loader.ok() == (loader.reason() == LOCK_NONE), "ok() widerspricht dem Grund");
	const size_t n = slots(doc.as<JsonVariant>());
	return {loader.reason(), loader.moduleNumber(), doc.memoryUsage() - n * (JSON_OBJECT_SIZE(1) - ARM_SLOT_SIZE), ModuleConfig::claimed};
}

static int count(uint32_t mask) { int n = 0; for (; mask != 0U; mask &= mask - 1U) n++; return n; }
static int pins(const ConfigClaims& c)						// nur die der Module
{
	const ConfigClaims fixed;
	int n = 0;
	for (int i = 1; i < 5; i++) n += count(c.pins[i] & ~fixed.pins[i]);
	return n;
}
static bool uses(const ConfigClaims& c, const char* pin)
{
	uint8_t port = 0, number = 0;
	return Pin::parse(pin, port, number) && (((c.pins[port] >> number) & 1U) != 0U);
}

static std::string readFile(const std::string& name)
{
	std::string text;
	FILE* file = fopen(name.c_str(), "rb");		// kein ifstream: unter Windows kann eine fremde libstdc++-6.dll im PATH stehen
	CHECK(file != nullptr, "%s fehlt", name.c_str());
	for (int c; (file != nullptr) && ((c = fgetc(file)) != EOF);) text += (char)c;
	if (file != nullptr) fclose(file);
	return text;
}
static std::string here() { const std::string f = __FILE__; return f.substr(0, f.find_last_of("/\\") + 1); }

// ---------------------------------------------------------------- jede Modulart einmal, fehlerfrei
static const std::string FULL = R"({
"Board": "EC500",
"Threads": [ {"Thread": "Base", "Frequency": 60000}, {"Thread": "Servo", "Frequency": 2000}, {"Thread": "DMA", "Frequency": 500000} ],
"Modules": [
{"Thread": "DMA", "Type": "DMAstepgen", "Comment": "1", "Joint Number": 0, "Step Pin": "P1_1", "Direction Pin": "P1_2", "Step Length": 5, "Step Space": 6, "Dir Setup": 7, "Dir Hold": 8},
{"Thread": "Base", "Type": "Stepgen", "Comment": "2", "Joint Number": 1, "Step Pin": "P1_3", "Direction Pin": "P1_14"},
{"Thread": "Base", "Type": "Encoder", "Comment": "3", "PV[i]": 0, "ChA Pin": "P4_1", "ChB Pin": "P4_2", "Index Pin": "P4_3", "Data Bit": 10},
{"Thread": "Base", "Type": "QDC", "Comment": "4", "PV[i]": 1, "ChA Pin": "P4_13", "ChB Pin": "P4_14", "Index Pin": "P4_27", "Data Bit": 11, "ENC No": 2, "Filter PER": 9, "Filter CNT": 4},
{"Thread": "Servo", "Type": "Digital Pin", "Comment": "5", "Pin": "P4_20", "Mode": "Input", "Data Bit": 0, "Invert": "True", "Modifier": "Pull Up"},
{"Thread": "Servo", "Type": "Digital Pin", "Comment": "6", "Pin": "P4_21", "Mode": "Output", "Data Bit": 1, "Invert": "False"},
{"Thread": "Servo", "Type": "Spindle PWM", "Comment": "7", "SP[i]": 0, "Max RPM": 24000},
{"Thread": "Servo", "Type": "NVMPG", "Comment": "8"}
] })";

static std::string change(const std::string& from, const std::string& to)
{
	const size_t at = FULL.find(from);
	CHECK((at != std::string::npos) && (FULL.find(from, at + 1) == std::string::npos), "'%s' kommt nicht genau einmal vor", from.c_str());
	if (at == std::string::npos) return FULL;
	return std::string(FULL).replace(at, from.size(), to);
}

// Prüfung vor dem letzten ACK des Uploads (checkJson() in main): dieselben Gründe, nur die Einträge in "Modules" fehlen
static void expectUpload(const std::string& json, int reason, const char* name)
{
	base_freq = 11111;
	servo_freq = 2222;
	fakeXbarPins = 0;
	ConfigLoader upload;
	const bool usable = upload.checkUpload(big, json.data(), json.size());
	CHECK((usable == (reason == LOCK_NONE)) && (upload.reason() == reason) && (upload.moduleNumber() == 0), "%s: Upload mit Grund %d statt %d", name, upload.reason(), reason);
	CHECK((base_freq == 11111U) && (servo_freq == 2222U) && (fakeXbarPins == 0), "%s: der Upload ändert die laufende Firmware", name);
}

static void expect(const std::string& json, int reason, int module, const char* name)
{
	expectUpload(json, (module == 0) ? reason : LOCK_NONE, name);
	const Loaded r = load(json);
	CHECK((r.reason == reason) && (r.module == module), "%s: Grund %d, Modul %d statt Grund %d, Modul %d", name, r.reason, r.module, reason, module);
}
static void expectChange(const std::string& from, const std::string& to, int reason, int module)
{
	expect(change(from, to), reason, module, (from + "  ->  " + to).c_str());
}
static void addModule(const std::string& entry, int reason)		// als Nummer 9
{
	expectChange("\"Comment\": \"8\"}", "\"Comment\": \"8\"},\n{" + entry + "}", reason, (reason == LOCK_NONE) ? 0 : 9);
}

// ----------------------------------------------------------------
static void validConfigurations()
{
	Loaded r = load(FULL);
	CHECK((r.reason == LOCK_NONE) && (r.module == 0), "fehlerfrei: Grund %d, Modul %d", r.reason, r.module);
	CHECK(hasBaseThread && hasServoThread && hasDMAthread && hasQDC, "Threads nicht vorgemerkt");
	CHECK((base_freq == 60000U) && (servo_freq == 2000U), "Frequenzen %u, %u", (unsigned)base_freq, (unsigned)servo_freq);
	CHECK(pins(r.claimed) == 13, "%d Pins", pins(r.claimed));
	CHECK((fakeEncoders == 2U) && (fakeXbarPins == 2) && (MPG != nullptr), "QDC oder Handrad nicht angelegt");

	// was fehlen darf
	expectChange(", \"Dir Setup\": 7, \"Dir Hold\": 8", "", 0, 0);
	expectChange(", \"Index Pin\": \"P4_3\", \"Data Bit\": 10", "", 0, 0);
	expectChange(", \"Index Pin\": \"P4_27\", \"Data Bit\": 11", "", 0, 0);
	expectChange(", \"Filter PER\": 9, \"Filter CNT\": 4", "", 0, 0);
	expectChange(", \"Invert\": \"True\", \"Modifier\": \"Pull Up\"", "", 0, 0);
	expectChange(", \"Max RPM\": 24000", "", 0, 0);
	expectChange("\"Comment\": \"8\"", "\"Comment\": 8", 0, 0);
	expectChange("\"Board\": \"EC500\",", "", 0, 0);
	CHECK(board == nullptr, "Board");

	// Eingang und Ausgang dürfen dieselbe Bitnummer haben, die Grenzen gehören dazu
	expectChange("\"Output\", \"Data Bit\": 1", "\"Output\", \"Data Bit\": 0", 0, 0);
	expectChange("\"Output\", \"Data Bit\": 1", "\"Output\", \"Data Bit\": 31", 0, 0);
	expectChange("\"Joint Number\": 1", "\"Joint Number\": 5", 0, 0);
	expectChange("\"PV[i]\": 1", "\"PV[i]\": 3", 0, 0);
	expectChange("\"Step Length\": 5", "\"Step Length\": 255", 0, 0);
	expectChange("\"Filter CNT\": 4", "\"Filter CNT\": 7", 0, 0);
	expectChange("\"Frequency\": 2000", "\"Frequency\": 4000", 0, 0);

	// ohne Threads gelten die Vorgaben
	expectChange("\"Threads\": [ {\"Thread\": \"Base\", \"Frequency\": 60000}, {\"Thread\": \"Servo\", \"Frequency\": 2000}, {\"Thread\": \"DMA\", \"Frequency\": 500000} ],", "", 0, 0);
	CHECK((base_freq == PRU_BASEFREQ) && (servo_freq == PRU_SERVOFREQ), "Vorgabe der Frequenzen");
}

static void unreadable()
{
	expect("", LOCK_JSON_INVALID, 0, "leer");
	expect("\xFF\xFF\xFF", LOCK_JSON_INVALID, 0, "gelöschtes Flash");
	expect(FULL.substr(0, FULL.size() / 2), LOCK_JSON_INVALID, 0, "abgeschnitten");
	expectChange("\"P4_20\",", "\"P4_20\"", LOCK_JSON_INVALID, 0);				// Komma fehlt
	expectChange("\"Invert\": \"False\"", "\"Invert\": False", LOCK_JSON_INVALID, 0);
	expectChange("\"Comment\": \"5\"", "\"Comment\": \"5", LOCK_JSON_INVALID, 0);

	// Klammer zu viel: alles dahinter fehlt sonst stillschweigend
	expectChange("\"Comment\": \"2\", \"Joint Number\": 1, \"Step Pin\": \"P1_3\", \"Direction Pin\": \"P1_14\"}", "\"Joint Number\": 1, \"Step Pin\": \"P1_3\", \"Direction Pin\": \"P1_14\"}]}", LOCK_JSON_INVALID, 0);
	expect(FULL + "}", LOCK_JSON_INVALID, 0, "Klammer am Ende");
	expect(FULL + " \r\n\t", 0, 0, "Leerzeichen am Ende");

	// Die Länge aus dem Flash zählt, nicht das erste NUL. Nur Auffüllbytes am Ende (Upload: bis zu 3) sind erlaubt.
	const std::string nul(1, '\0');
	for (int n = 1; n <= 4; n++) expect(FULL + std::string((size_t)n, '\0'), 0, 0, "Auffüllbytes am Ende");
	expect(FULL + "\r\n" + nul, 0, 0, "Zeilenende und NUL");
	expect(FULL + nul + "}", LOCK_JSON_INVALID, 0, "Text hinter NUL");
	expect(FULL + nul + FULL, LOCK_JSON_INVALID, 0, "zweite Konfiguration hinter NUL");
	expect(FULL + nul + "\n", LOCK_JSON_INVALID, 0, "Zeilenende hinter NUL");
	expect(FULL + "\xFF", LOCK_JSON_INVALID, 0, "gelöschtes Flash am Ende");
	expect(nul + FULL, LOCK_JSON_INVALID, 0, "NUL am Anfang");
	expect(nul + nul, LOCK_JSON_INVALID, 0, "nur NUL");
	expectChange("\"Threads\"", nul + "\"Threads\"", LOCK_JSON_INVALID, 0);
	expectChange("\"Comment\": \"5\"", "\"Comment\": \"" + nul + "5\"", LOCK_JSON_INVALID, 0);
	{
		ConfigLoader exact;														// hinter der Länge steht im Flash weiterer Text
		CHECK(exact.parse(big, (FULL + "}").c_str(), FULL.size()), "liest über die Länge hinaus");
	}

	const Loaded r = load(FULL, true);
	CHECK((r.reason == LOCK_JSON_TOO_LARGE) && (r.module == 0) && (pins(r.claimed) == 0), "zu groß: Grund %d", r.reason);
	expect(FULL.substr(0, 1) + "\"Comment\": \"" + std::string(5 * JSON_BUFF_SIZE, 'x') + "\"," + FULL.substr(1), LOCK_JSON_TOO_LARGE, 0, "zu groß");
}

static void topLevel()
{
	expect("{}", LOCK_NO_CONFIG, 0, "leeres Objekt");
	expect("[1, 2]", LOCK_NO_CONFIG, 0, "Liste");
	expect("7", LOCK_NO_CONFIG, 0, "Zahl");
	expect("{\"Board\": \"EC500\", \"Modules\": []}", LOCK_NO_CONFIG, 0, "leere Liste Modules");
	expect("{\"Board\": \"EC500\", \"Modules\": {}}", LOCK_NO_CONFIG, 0, "Modules ist keine Liste");
	expect("{\"Modules\": null}", LOCK_NO_CONFIG, 0, "Modules null");
	expectChange("\"Modules\"", "\"Module\"", LOCK_NO_CONFIG, 0);
	expectChange("\"Threads\"", "\"Threds\"", LOCK_NO_CONFIG, 0);
	expectChange("\"Board\": \"EC500\"", "\"Board\": 500", LOCK_NO_CONFIG, 0);
	expectChange("\"Comment\": \"8\"}\n]", "\"Comment\": \"8\"}\n], \"Modules\": [{\"Thread\": \"Servo\", \"Type\": \"NVMPG\"}]", LOCK_NO_CONFIG, 0);
}

static void threads()
{
	expectChange("\"Frequency\": 2000", "\"Frequency\": 249", LOCK_THREAD, 0);
	CHECK(servo_freq == PRU_SERVOFREQ, "ungültige Frequenz übernommen");
	expectChange("\"Frequency\": 2000", "\"Frequency\": 4001", LOCK_THREAD, 0);
	expectChange("\"Frequency\": 60000", "\"Frequency\": 0", LOCK_THREAD, 0);
	expectChange("\"Frequency\": 60000", "\"Frequency\": 100001", LOCK_THREAD, 0);
	expectChange("\"Frequency\": 60000", "\"Frequency\": -60000", LOCK_THREAD, 0);
	expectChange("\"Frequency\": 60000", "\"Frequency\": \"60000\"", LOCK_THREAD, 0);
	expectChange("\"Frequency\": 60000", "\"Frequenz\": 60000", LOCK_THREAD, 0);
	expectChange(", \"Frequency\": 60000", "", LOCK_THREAD, 0);
	expectChange("{\"Thread\": \"Base\", \"F", "{\"Thread\": \"base\", \"F", LOCK_THREAD, 0);
	expectChange("{\"Thread\": \"Base\", \"F", "{\"F", LOCK_THREAD, 0);
	expectChange("{\"Thread\": \"Base\", \"Frequency\": 60000}", "3", LOCK_THREAD, 0);
	expectChange("{\"Thread\": \"Base\", \"Frequency\": 60000}", "{\"Thread\": \"Base\", \"Frequency\": 60000, \"Frequency\": 40000}", LOCK_THREAD, 0);
	expectChange("{\"Thread\": \"Base\", \"Frequency\": 60000}", "{\"Thread\": \"Servo\", \"Frequency\": 1000}", LOCK_DUPLICATE, 0);
	expect("{\"Threads\": {}, \"Modules\": [{\"Thread\": \"Servo\", \"Type\": \"NVMPG\"}]}", LOCK_THREAD, 0, "Threads ist keine Liste");
	CHECK(MPG != nullptr, "die Module laden trotzdem");
}

static void moduleTypeErrors()
{
	expectChange("\"Thread\": \"Servo\", \"Type\": \"NVMPG\"", "\"Type\": \"NVMPG\"", LOCK_MODULE_TYPE, 8);
	expectChange("\"Thread\": \"Servo\", \"Type\": \"NVMPG\"", "\"Thread\": \"Servo\"", LOCK_MODULE_TYPE, 8);
	expectChange("\"Type\": \"NVMPG\"", "\"Type\": \"NVMPGS\"", LOCK_MODULE_TYPE, 8);
	expectChange("\"Type\": \"NVMPG\"", "\"Type\": 5", LOCK_MODULE_TYPE, 8);
	expectChange("\"Thread\": \"DMA\", \"Type\"", "\"Thread\": \"Dma\", \"Type\"", LOCK_MODULE_TYPE, 1);
	expectChange("\"Thread\": \"DMA\", \"Type\"", "\"Thread\": \"Base\", \"Type\"", LOCK_MODULE_TYPE, 1);		// Art gibt es, nur nicht dort
	expectChange("\"Thread\": \"Base\", \"Type\": \"Stepgen\"", "\"Thread\": \"DMA\", \"Type\": \"Stepgen\"", LOCK_MODULE_TYPE, 2);
	expectChange("{\"Thread\": \"Servo\", \"Type\": \"NVMPG\", \"Comment\": \"8\"}", "null", LOCK_MODULE_TYPE, 8);
	expectChange("{\"Thread\": \"Servo\", \"Type\": \"NVMPG\", \"Comment\": \"8\"}", "{}", LOCK_MODULE_TYPE, 8);
}

// jeder Pflichtwert: fehlt, falscher Typ, außerhalb; jeder optionale: falsch geschrieben
static void moduleValues()
{
	struct Value { int module; const char* pair; std::vector<const char*> wrong; bool required; };
	const std::vector<Value> values = {
		{1, "\"Joint Number\": 0",			{"-1", "6", "\"0\"", "0.5", "true", "null", "4294967296"}, true},
		{1, "\"Step Pin\": \"P1_1\"",		{"\"P2_1\"", "\"P1_32\"", "\"1_1\"", "11", "null", "\"\""}, true},
		{1, "\"Direction Pin\": \"P1_2\"",	{"\"P4_2\"", "\"p1_2\""}, true},
		{1, "\"Step Length\": 5",			{"256", "-1", "\"5\""}, true},
		{1, "\"Step Space\": 6",			{"256", "-1", "\"6\""}, true},
		{1, "\"Dir Setup\": 7",				{"256", "-1", "\"7\"", "null"}, false},
		{1, "\"Dir Hold\": 8",				{"256", "-1", "\"8\""}, false},
		{2, "\"Joint Number\": 1",			{"-1", "6"}, true},
		{2, "\"Step Pin\": \"P1_3\"",		{"\"P5_3\"", "\"P1_3x\""}, true},
		{2, "\"Direction Pin\": \"P1_14\"",	{"\"P0_4\""}, true},
		{3, "\"PV[i]\": 0",					{"-1", "4"}, true},
		{3, "\"ChA Pin\": \"P4_1\"",		{"\"P4-1\""}, true},
		{3, "\"ChB Pin\": \"P4_2\"",		{"\"P4_\""}, true},
		{3, "\"Index Pin\": \"P4_3\"",		{"\"x\"", "null"}, false},
		{3, "\"Data Bit\": 10",				{"32", "-1", "\"10\""}, true},
		{4, "\"PV[i]\": 1",					{"-1", "4"}, true},
		{4, "\"ChA Pin\": \"P4_13\"",		{"\"P4_\""}, true},
		{4, "\"ChB Pin\": \"P4_14\"",		{"7"}, true},
		{4, "\"Index Pin\": \"P4_27\"",		{"\"P1_27\"", "\"P2_1\"", "27"}, false},
		{4, "\"Data Bit\": 11",				{"32", "-1"}, true},
		{4, "\"ENC No\": 2",				{"0", "5", "\"2\""}, true},
		{4, "\"Filter PER\": 9",			{"256", "-1"}, false},
		{4, "\"Filter CNT\": 4",			{"8", "-1"}, false},
		{5, "\"Pin\": \"P4_20\"",			{"\"P4_40\"", "\"P4_020\"", "420"}, true},
		{5, "\"Mode\": \"Input\"",			{"\"input\"", "\"In\"", "0"}, true},
		{5, "\"Data Bit\": 0",				{"32", "-1", "\"0\"", "1.5"}, true},
		{5, "\"Invert\": \"True\"",			{"true", "\"Treu\"", "\"true\"", "1", "null"}, false},
		{5, "\"Modifier\": \"Pull Up\"",	{"\"Pullup\"", "2"}, false},
		{6, "\"Pin\": \"P4_21\"",			{"\"P4_32\""}, true},
		{6, "\"Mode\": \"Output\"",			{"\"Out\""}, true},
		{6, "\"Data Bit\": 1,",				{"32,"}, true},
		{7, "\"SP[i]\": 0",					{"-1", "4", "\"0\""}, true},
	};
	for (const Value& v : values)
	{
		const std::string pair = v.pair;
		const size_t colon = pair.find(": ");
		for (const char* wrong : v.wrong) expectChange(pair, pair.substr(0, colon + 2) + wrong, LOCK_MODULE_VALUE, v.module);

		// Tippfehler im Schlüssel: unbekannter Schlüssel, auch wenn der richtige fehlen dürfte
		expectChange(pair, pair.substr(0, colon - 1) + "x\"" + pair.substr(colon), LOCK_MODULE_VALUE, v.module);
		if (v.required) expectChange(", " + pair, (pair.back() == ',') ? "," : "", LOCK_MODULE_VALUE, v.module);
	}
	for (const char* p : {"P3_28", "P3_31", "P4_32"}) expectChange("\"P4_21\"", "\"" + std::string(p) + "\"", LOCK_MODULE_VALUE, 6);	// gibt es nicht
	expectChange("\"P4_21\"", "\"P3_27\"", 0, 0);
	expectChange("\"Comment\": \"8\"", "\"Pin\": \"P4_5\"", LOCK_MODULE_VALUE, 8);
	// "}, {" fehlt: aus zwei Endschaltern wird einer
	expectChange("\"Comment\": \"6\", \"Pin\": \"P4_21\"", "\"Pin\": \"P4_22\", \"Mode\": \"Input\", \"Data Bit\": 3, \"Pin\": \"P4_21\"", LOCK_MODULE_VALUE, 6);
}

static void pinRouting()
{
	expectChange("\"P4_13\"", "\"P4_12\"", LOCK_PIN_ROUTING, 4);
	CHECK((fakeEncoders == 0U) && (fakeXbarPins == 0), "QDC trotzdem angelegt");
	expectChange("\"P4_14\"", "\"P1_15\"", LOCK_PIN_ROUTING, 4);
	expectChange("\"P4_14\"", "\"P4_00\"", 0, 0);							// nur EC500
	expectChange("\"P4_14\"", "\"P4_0\"", LOCK_PIN_ROUTING, 4);				// muxPinsXBAR() kennt nur "P4_00"
	expectChange("\"P4_14\"", "\"P4_16\"", LOCK_PIN_ROUTING, 4);			// nur EC300
	std::string ec300 = change("\"EC500\"", "\"EC300\"");
	const std::string pin = "\"P4_14\"";
	expect(std::string(ec300).replace(ec300.find(pin), pin.size(), "\"P4_16\""), 0, 0, "P4_16 auf EC300");
	expect(std::string(ec300).replace(ec300.find(pin), pin.size(), "\"P4_00\""), LOCK_PIN_ROUTING, 4, "P4_00 auf EC300");
	for (const char* p : {"P3_21", "P3_23", "P4_15", "P3_16", "P3_17", "P3_22"}) expectChange(pin, "\"" + std::string(p) + "\"", 0, 0);
}

// Pads, die nach dem Start nicht auf GPIO stehen: Ein Eingang dort sähe immer aus wie „nicht ausgelöst“ (Belege in moduleConfig.h)
static void padsWithoutGpio()
{
	const auto pin = [](const char* p, int reason)
	{
		const int module = (reason == LOCK_NONE) ? 0 : 5;
		expectChange("\"P4_20\"", "\"" + std::string(p) + "\"", reason, module);	// Eingang
		expectChange("\"P4_21\"", "\"" + std::string(p) + "\"", reason, module ? 6 : 0);	// Ausgang
	};
	for (const char* p : {"P1_4", "P1_5"}) pin(p, LOCK_DUPLICATE);											// Boot-Modus
	for (const char* p : {"P1_6", "P1_7", "P1_8", "P1_9", "P1_09", "P1_11"}) pin(p, LOCK_DUPLICATE);		// JTAG / SWD
	for (const char* p : {"P3_5", "P3_05", "P3_6", "P3_7", "P3_8", "P3_9", "P3_10", "P3_11"}) pin(p, LOCK_DUPLICATE);	// Quad-Flash
	for (const char* p : {"P1_10", "P1_0", "P1_12", "P3_1", "P3_4", "P3_12"}) pin(p, LOCK_NONE);			// Nachbarn sind GPIO, P1_10 durch BOARD_InitPins()
}

static void duplicates()
{
	// Pins: innerhalb eines Moduls, über Modularten hinweg, andere Schreibweise, fest vergebene
	expectChange("\"P1_2\"", "\"P1_1\"", LOCK_DUPLICATE, 1);
	expectChange("\"P1_14\"", "\"P1_1\"", LOCK_DUPLICATE, 2);
	expectChange("\"P4_2\"", "\"P4_1\"", LOCK_DUPLICATE, 3);
	expectChange("\"P4_27\"", "\"P4_13\"", LOCK_DUPLICATE, 4);
	expectChange("\"P4_14\"", "\"P4_13\"", LOCK_DUPLICATE, 4);
	expectChange("\"P4_20\"", "\"P4_3\"", LOCK_DUPLICATE, 5);
	expectChange("\"P4_20\"", "\"P4_03\"", LOCK_DUPLICATE, 5);
	expectChange("\"P4_21\"", "\"P4_20\"", LOCK_DUPLICATE, 6);
	expectChange("\"P4_21\"", "\"P2_0\"", LOCK_DUPLICATE, 7);				// Spindel-PWM
	for (const char* p : {"P3_0", "P2_16", "P2_17", "P2_20", "P2_28", "P2_29", "P2_31"}) expectChange("\"P4_21\"", "\"" + std::string(p) + "\"", LOCK_DUPLICATE, 6);

	expectChange("\"Joint Number\": 1", "\"Joint Number\": 0", LOCK_DUPLICATE, 2);
	expectChange("\"PV[i]\": 1", "\"PV[i]\": 0", LOCK_DUPLICATE, 4);
	expectChange("\"Mode\": \"Input\", \"Data Bit\": 0", "\"Mode\": \"Input\", \"Data Bit\": 10", LOCK_DUPLICATE, 5);	// Index-Bit Encoder
	expectChange("\"Mode\": \"Input\", \"Data Bit\": 0", "\"Mode\": \"Input\", \"Data Bit\": 11", LOCK_DUPLICATE, 5);	// Index-Bit QDC
	expectChange("\"Data Bit\": 11", "\"Data Bit\": 10", LOCK_DUPLICATE, 4);

	addModule(R"("Thread": "Servo", "Type": "NVMPG")", LOCK_DUPLICATE);
	addModule(R"("Thread": "Servo", "Type": "Spindle PWM", "SP[i]": 0)", LOCK_DUPLICATE);
	addModule(R"("Thread": "Servo", "Type": "Spindle PWM", "SP[i]": 1)", LOCK_DUPLICATE);			// derselbe Pin
	addModule(R"("Thread": "DMA", "Type": "DMAstepgen", "Joint Number": 1, "Step Pin": "P1_16", "Direction Pin": "P1_17", "Step Length": 1, "Step Space": 1)", LOCK_DUPLICATE);
	addModule(R"("Thread": "Base", "Type": "QDC", "PV[i]": 2, "ENC No": 2, "ChA Pin": "P3_21", "ChB Pin": "P3_23")", LOCK_DUPLICATE);
	addModule(R"("Thread": "Base", "Type": "QDC", "PV[i]": 2, "ENC No": 3, "ChA Pin": "P3_21", "ChB Pin": "P3_23")", LOCK_NONE);
	addModule(R"("Thread": "Servo", "Type": "Digital Pin", "Pin": "P4_5", "Mode": "Output", "Data Bit": 1)", LOCK_DUPLICATE);
	addModule(R"("Thread": "Servo", "Type": "Digital Pin", "Pin": "P4_5", "Mode": "Input", "Data Bit": 1)", LOCK_NONE);
}

// Der Fehler überspringt nur sein Modul, gemeldet wird der erste
static void afterAnError()
{
	std::string json = change("\"Output\"", "\"Outptu\"");						// Modul 6
	const std::string joint = "\"Joint Number\": 1";
	json.replace(json.find(joint), joint.size(), "\"Joint Number\": 9");		// Modul 2
	const Loaded r = load(json);
	CHECK((r.reason == LOCK_MODULE_VALUE) && (r.module == 2), "erster Grund: %d, Modul %d", r.reason, r.module);
	CHECK(!uses(r.claimed, "P1_3") && !uses(r.claimed, "P4_21"), "fehlerhaftes Modul angelegt");
	CHECK(uses(r.claimed, "P1_1") && uses(r.claimed, "P4_1") && uses(r.claimed, "P4_13") && uses(r.claimed, "P4_20") && uses(r.claimed, "P2_0"), "übrige Module fehlen");
	CHECK(hasBaseThread && hasServoThread && hasDMAthread, "Threads");

	// ein übersprungenes Modul belegt nichts: der Pin ist für das nächste frei
	json = change("\"Pin\": \"P4_20\", \"Mode\"", "\"X\": 1, \"Pin\": \"P4_21\", \"Mode\"");
	CHECK(count(load(json).claimed.outputBits) == 1, "Pin des übersprungenen Moduls bleibt belegt");

	// der Ausgang eines geladenen Moduls wird trotz des Fehlers im sicheren Zustand gehalten
	comms = new RemoraComms();
	json = change("\"Comment\": \"8\"", "\"Coment\": \"8\"");
	const std::string inv = "\"Invert\": \"False\"";
	json.replace(json.find(inv), inv.size(), "\"Invert\": \"True\"");
	CHECK(load(json).module == 8, "Vorbereitung");
	rxData.outputs = 0xFFFFFFFFU;
	servoThread->run();
	CHECK(((GPIO4->DR >> 21) & 1U) == 1U, "invertierter Ausgang nicht im sicheren Zustand");

	ConfigLoader loader;														// Gründe aus main()
	loader.fail(LOCK_SAFE_MODE);
	loader.fail(LOCK_MODULE_VALUE, 3);
	CHECK((loader.reason() == LOCK_SAFE_MODE) && (loader.moduleNumber() == 0) && !loader.ok(), "erster Grund bleibt");
	ConfigLoader late;
	late.fail(LOCK_MODULE_VALUE, 300);
	CHECK(late.moduleNumber() == 255, "Modulnummer läuft über");
}

static void files()
{
	const std::string root = here() + "../LinuxCNC/";
	const std::vector<std::string> names = {
		here() + "konfigurationen/maschine-ec500.txt",
		root + "ec300-rt1052.txt", root + "ec500-rt1052-DMA-ENC.txt", root + "ec500-rt1052-DMA.txt", root + "ec500-rt1052.txt", root + "nvem-rt1052.txt",
		root + "remora-ec500-DMA/ec500-rt1052-DMA-ENC.txt", root + "remora-ec500-DMA/ec500-rt1052-DMA.txt",
		root + "remora-ec500-DMA_closed_loop/ec500-rt1052-DMA_ENC_Closed_Loop.txt", root + "remora-rt1052-basic/ec500-rt1052.txt",
	};
	for (const std::string& name : names)
	{
		expectUpload(readFile(name), LOCK_NONE, name.c_str());
		const Loaded r = load(readFile(name));
		CHECK((r.reason == LOCK_NONE) && (r.module == 0), "%s: Grund %d, Modul %d", name.c_str(), r.reason, r.module);
		CHECK(r.armBytes <= JSON_BUFF_SIZE, "%s: braucht auf dem Board %d von %d Byte", name.c_str(), (int)r.armBytes, JSON_BUFF_SIZE);
		printf("### %s: %d Byte im JSON-Puffer des Boards\n", name.c_str(), (int)r.armBytes);
	}

	const Loaded machine = load(readFile(names[0]));
	CHECK((count(machine.claimed.joints) == 3) && (count(machine.claimed.inputBits) == 14) && (pins(machine.claimed) == 6 + 14 + 1), "Maschine unvollständig geladen");
	CHECK((servo_freq == 1000U) && hasDMAthread && !hasBaseThread, "Maschine: Threads");

	const char defaultConfig[] = DEFAULT_CONFIG;
	const std::string defaultText(defaultConfig, sizeof(defaultConfig));
	const Loaded d = load(defaultText);
	CHECK((d.reason == LOCK_NONE) && (count(d.claimed.joints) == 3) && (count(d.claimed.inputBits) == 3), "Default: Grund %d, Modul %d", d.reason, d.module);

	// main() merkt sich vorher LOCK_NO_CONFIG (jsonFromFlash()): Die fehlerfreie Vorgabe hebt den Grund nicht auf
	const Loaded locked = load(defaultText, false, LOCK_NO_CONFIG);
	CHECK((locked.reason == LOCK_NO_CONFIG) && (locked.module == 0) && (count(locked.claimed.joints) == 3), "Default mit Grund 3: Grund %d, Modul %d", locked.reason, locked.module);
}

// run.py --config: dieselbe Prüfung für eine eigene Datei. Die Einzelheiten schreibt die Firmware nach stdout.
static int checkFile(const char* name)
{
	const std::string text = readFile(name);
	Loaded r = load(text);
	if ((r.reason == LOCK_NONE) && (text.size() > 7677U)) r.reason = LOCK_JSON_TOO_LARGE;				// checkJson(), der Upload lehnt sie ab
	if ((r.reason == LOCK_NONE) && (r.armBytes > JSON_BUFF_SIZE)) r.reason = LOCK_JSON_TOO_LARGE;		// der Puffer am PC ist größer
	fprintf(stderr, "GRUND %d MODUL %d\n", r.reason, r.module);
	return (checksFailed || (r.reason != LOCK_NONE)) ? 1 : 0;
}

int main(int argc, char** argv)
{
	if (argc > 1) return checkFile(argv[1]);
	validConfigurations();
	unreadable();
	topLevel();
	threads();
	moduleTypeErrors();
	moduleValues();
	pinRouting();
	padsWithoutGpio();
	duplicates();
	afterAnError();
	files();
	return result();
}
