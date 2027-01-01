// assert, lwIP-Asserts und abort(): Stelle in .noinit ablegen, SafeStop, Meldung beim nächsten Start (safety/assertStop.cpp).
// Benutzt das echte LWIP_ASSERT und das echte utilities/fsl_assert.c. Ein "Start" ist restartInit() und
// assertReport(). Ob das RAM den Reset auf dem Board übersteht und ob SafeStop dort alles anhält, zeigt nur die Hardware.
#include "check.h"
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>

#include "MIMXRT1052.h"
#include "fsl_common.h"
#include "fsl_debug_console.h"
#include "fakes/dma_player.h"
#include "safety/restart.cpp"

static std::string uart;								// Ausgabe von assertStop.cpp und fsl_assert.c
static int uartPrint(const char* format, ...)
{
	char line[512];
	va_list args;
	va_start(args, format);
	const int n = vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	uart += line;
	return n;
}

#define abort		firmwareAbort					// abort() des PCs bleibt, wie es ist
#define printf		uartPrint
extern "C" void firmwareAbort(void) __attribute__((noreturn));
#include "safety/assertStop.cpp"
#undef PRINTF
#define PRINTF		uartPrint
#define _FSL_DEBUGCONSOLE_H_							// die Datei nimmt sonst das Original neben sich
extern "C"
{
#include "utilities/fsl_assert.c"
}
#undef printf
#undef abort

#include "lwip/debug.h"

#define POWER_ON	SRC_SRSR_IPP_RESET_B_MASK
#define SOFTWARE	SRC_SRSR_LOCKUP_SYSRESETREQ_MASK
#define WATCHDOG	SRC_SRSR_WDOG3_RST_B_MASK

static std::string start(uint32_t srsr)
{
	uart.clear();
	restartInit(srsr);
	assertReport(srsr);
	return uart;
}

template <typename F> static void crash(const char* name, F f)
{
	const int before = dmaPlayer::safeStops;
	bool reset = false;
	uart.clear();
	fakeIrqLocked = false;
	fakeDma0.ERQ = 1U;
	try { f(); } catch (FakeReset&) { reset = true; }
	CHECK(reset && (dmaPlayer::safeStops == before + 1), "%s: %d Aufrufe von SafeStop", name, dmaPlayer::safeStops - before);
	CHECK(fakeDma0.ERQ == 0U, "%s: Schritt-DMA läuft weiter", name);
	CHECK(fakeIrqLocked, "%s: Interrupts laufen beim Ablegen weiter", name);
	CHECK(uart.empty(), "%s: beim Absturz auf der UART: %s", name, uart.c_str());
	fakeIrqLocked = false;
}

static void expectReport(uint32_t srsr, const std::string& expected, const char* name)
{
	const std::string got = start(srsr);
	CHECK(got == expected, "%s: \"%s\" statt \"%s\"", name, got.c_str(), expected.c_str());
	CHECK(start(SOFTWARE).empty(), "%s: zweite Meldung \"%s\"", name, uart.c_str());
}

static std::string assertLine(const std::string& file, int line)
{
	return "!! The previous run was stopped by an assert: " + file + ", line " + std::to_string(line) + "\n";
}

static void places()
{
	CHECK(start(POWER_ON).empty(), "Kaltstart: %s", uart.c_str());

	// mit POWER_ON: Assert im ersten Start, bevor printResetCause() das Einschaltbit gelöscht hat
	for (uint32_t srsr : {SOFTWARE, WATCHDOG, SOFTWARE | WATCHDOG, POWER_ON | SOFTWARE, POWER_ON | WATCHDOG, SRC_SRSR_IPP_USER_RESET_B_MASK | SOFTWARE})
	{
		crash("assert", [] { __assert_func("../drivers/fsl_enet.c", 1234, "ENET_Init", "handle != NULL"); });
		expectReport(srsr, assertLine("../drivers/fsl_enet.c", 1234), "assert");
	}
	crash("assert ohne Datei", [] { __assert_func(nullptr, 7, nullptr, nullptr); });
	expectReport(SOFTWARE, assertLine("", 7), "assert ohne Datei");

	// langer Pfad: das Ende bleibt; genau 95 Zeichen passen noch ganz
	const std::string fits(95, 'a'), tooLong = std::string(300, 'x') + "/" + std::string(94, 'b');
	crash("Pfad passt", [&] { assertStop(fits.c_str(), 1); });
	expectReport(SOFTWARE, assertLine(fits, 1), "Pfad passt genau");
	crash("Pfad zu lang", [&] { assertStop(tooLong.c_str(), 2); });
	expectReport(SOFTWARE, assertLine(tooLong.substr(tooLong.size() - 95), 2), "Pfad zu lang");

	// lwIP: Anfang der Meldung, Zeilenumbrüche und % dürfen nichts ausrichten
	auto lwip = [](const char* name, const std::string& expected)
	{
		const std::string got = start(SOFTWARE), head = "!! The previous run was stopped by an lwIP assert: \"" + expected + "\", called at 0x";
		CHECK(got.compare(0, head.size(), head) == 0, "%s: %s", name, got.c_str());
		CHECK((got.size() == head.size() + 9U) && (got.compare(head.size(), 8, "00000000") != 0), "%s: ohne Adresse: %s", name, got.c_str());
	};
	crash("lwIP", [] { LWIP_ASSERT("\r\nCannot initialize PHY.\r\n", 0); });
	lwip("lwIP", "  Cannot initialize PHY.  ");
	crash("lwIP mit %", [] { LWIP_ASSERT("%s%n\x80", 0); });
	lwip("lwIP mit %", "%s%n ");
	const std::string longMessage(200, 'm');
	crash("lwIP lang", [&] { LWIP_ASSERT(longMessage.c_str(), 0); });
	lwip("lwIP lang", std::string(95, 'm'));
	LWIP_ASSERT("stimmt", 1);							// löst nichts aus

	crash("abort", [] { firmwareAbort(); });
	const std::string got = start(SOFTWARE), head = "!! The previous run was stopped by abort(), called at 0x";
	CHECK((got.compare(0, head.size(), head) == 0) && (got.size() == head.size() + 9U), "abort: %s", got.c_str());

	// ein zweiter Absturz überschreibt den ersten ganz, auch wenn er kürzer ist
	crash("erster", [&] { assertStop(fits.c_str(), 1); });
	crash("zweiter", [] { assertStop("b.c", 2); });
	expectReport(SOFTWARE, assertLine("b.c", 2), "zweiter Absturz");

	// Neustart-Ursache und Zähler bleiben, wie sie ohne die Meldung wären
	crash("Ursache", [] { assertStop("a.c", 1); });
	start(SOFTWARE);
	CHECK((restartCause() == RESET_SOFTWARE) && (restartLateFills() == 0U), "Ursache %d, Zähler %d", restartCause(), restartLateFills());
}

static void notValid()
{
	// Kaltstart: Daten gelten nie, auch wenn sie den Reset-Pin überstanden haben, und sind danach weg
	for (uint32_t srsr : {POWER_ON, (uint32_t)SRC_SRSR_IPP_USER_RESET_B_MASK, 0U})
	{
		crash("Kaltstart", [] { assertStop("a.c", 1); });
		expectReport(srsr, "", "Kaltstart");
	}

	// jedes einzelne Bit
	for (size_t bit = 0; bit < 8U * sizeof(stopData_t); bit++)
	{
		crash("Bit", [] { assertStop("a.c", 1); });
		((volatile uint8_t*)&s_stop)[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
		expectReport(SOFTWARE, "", "Bit gekippt");
	}

	// Einschalten, das der Chip nicht als Kaltstart meldet: Zufall, alles 0, alles 1, auch mit richtigem Kennwort
	std::mt19937 random(1);
	for (int i = 0; i < 10000; i++)
	{
		uint32_t words[sizeof(stopData_t) / 4U];
		for (uint32_t& w : words) w = (i == 0) ? 0U : (i == 1) ? 0xFFFFFFFFU : (uint32_t)random();
		if (i > 1 && i % 2 != 0) words[0] = ASSERT_MAGIC;
		memcpy((void*)&s_stop, words, sizeof(words));
		expectReport(SOFTWARE, "", "Zufallsinhalt");
	}
	CHECK(offsetof(stopData_t, check) + 4U == sizeof(stopData_t), "Lücke im Aufbau");
}

int main()
{
	places();
	notValid();
	return result();
}
