// A-4: fehlt "Dir Setup" oder "Dir Hold", gelten 5 us statt 1 us, und das Board meldet es auf der UART. Ein angegebener Wert bleibt.
#include "fakes/dma_axis.h"
#include <random>

static char uart[1 << 16];							// Puffer von stdout, enthält die Meldungen seit dem letzten fflush()

static bool reported(const char* key)
{
	return strstr(uart, (std::string("\"") + key + "\" is missing").c_str()) != nullptr;
}

// Zeiten in us, -1 = fehlt in der Konfiguration
static void times(int hold, int setup, int expectedHold, int expectedSetup)
{
	char name[60];
	snprintf(name, sizeof(name), "Hold %d, Setup %d", hold, setup);

	dmaPlayer::init();
	EdgeRecorder pins(12, 20, &dmaPlayer::slot);
	txData.jointFeedback[0] = 0;
	newModuleConfig();
	module["Joint Number"] = 0;
	module["Step Pin"] = "P1_12";
	module["Direction Pin"] = "P1_20";
	module["Step Length"] = 2;
	module["Step Space"] = 2;
	if (hold >= 0) module["Dir Hold"] = hold;
	if (setup >= 0) module["Dir Setup"] = setup;
	fflush(stdout);
	memset(uart, 0, sizeof(uart));
	CHECK(createDMAstepgen() == LOCK_NONE, "%s: abgelehnt", name);
	CHECK(reported("Dir Hold") == (hold < 0), "%s: Meldung zu Dir Hold falsch", name);
	CHECK(reported("Dir Setup") == (setup < 0), "%s: Meldung zu Dir Setup falsch", name);

	fakeLink::command.jointEnable = 1U;
	dmaPlayer::startConnected();
	std::mt19937 g(7);
	for (int i = 0; i < 2000; i++)
	{
		fakeLink::command.jointFreqCmd[0] = (int)(g() % 400001) - 200000;
		dmaPlayer::runMs(1);
	}
	fakeLink::command.jointFreqCmd[0] = 0;
	dmaPlayer::runMs(8);
	CHECK(pins.position == txData.jointFeedback[0], "%s: ausgegeben %lld, gemeldet %d", name, (long long)pins.position, (int)txData.jointFeedback[0]);
	CHECK(pins.minHold == expectedHold, "%s: Nachlauf %d us, erwartet %d", name, pins.minHold, expectedHold);
	CHECK(pins.minSetup == expectedSetup, "%s: Vorlauf %d us, erwartet %d", name, pins.minSetup, expectedSetup);
	INFO("%-20s Nachlauf %d us, Vorlauf %d us", name, pins.minHold, pins.minSetup);
}

int main()
{
	CHECK(setvbuf(stdout, uart, _IOFBF, sizeof(uart)) == 0, "Ausgabe nicht mitlesbar");
	times(-1, -1, 5, 5);
	times(-1, 3, 5, 3);
	times(3, -1, 3, 5);
	times(0, 0, 1, 1);								// 0 ist angegeben und bleibt der kürzeste Wert
	times(1, 1, 1, 1);
	times(10, 10, 10, 10);
	fflush(stdout);
	setvbuf(stdout, nullptr, _IONBF, 0);
	return result();
}
