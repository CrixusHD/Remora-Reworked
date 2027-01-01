// Neustart-Daten in .noinit, Ursache des letzten Neustarts, Zähler des DMA-Schutzes und Boot-Kennung (safety/restart.cpp).
// Ein "Start" ist hier restartInit() mit dem Wert von SRC_SRSR. s_data und dmaOverrunCount bleiben dazwischen stehen wie das
// RAM beim Reset. Ob sie auf dem Board wirklich stehen bleiben, zeigt nur die Hardware.
#include "safety/restart.cpp"
#include "check.h"
#include <cstring>
#include <random>

#define POWER_ON	SRC_SRSR_IPP_RESET_B_MASK
#define SOFTWARE	SRC_SRSR_LOCKUP_SYSRESETREQ_MASK
#define WATCHDOG	SRC_SRSR_WDOG3_RST_B_MASK

static void lateFill() { dmaOverrunCount.fetch_add(1U, std::memory_order_relaxed); }			// dma.cpp vor HardFault_SafeStop()

static void expectStart(uint32_t srsr, int cause, int lateFills, const char* name)
{
	restartInit(srsr);
	CHECK((restartCause() == cause) && (restartLateFills() == lateFills), "%s: Ursache %d, Zähler %d statt %d, %d", name,
		  restartCause(), restartLateFills(), cause, lateFills);
	CHECK(dmaOverrunCount.load() == (uint32_t)lateFills, "%s: Zähler in dma.cpp %u", name, (unsigned)dmaOverrunCount.load());
}

static void causes()
{
	expectStart(POWER_ON, RESET_POWER_ON, 0, "Kaltstart");
	expectStart(WATCHDOG, RESET_WATCHDOG, 0, "Watchdog");
	expectStart(SOFTWARE, RESET_SOFTWARE, 0, "SafeStop");
	expectStart(SOFTWARE | WATCHDOG, RESET_WATCHDOG, 0, "Watchdog und Software");
	expectStart(0U, RESET_UNKNOWN, 0, "kein Bit");
	for (uint32_t bit : {SRC_SRSR_TEMPSENSE_RST_B_MASK, SRC_SRSR_JTAG_RST_B_MASK, SRC_SRSR_JTAG_SW_RST_MASK, SRC_SRSR_WDOG_RST_B_MASK,
						 SRC_SRSR_CSU_RESET_B_MASK}) expectStart(bit, RESET_OTHER, 0, "sonstige");

	lateFill();
	expectStart(SOFTWARE, RESET_DMA, 1, "DMA-Schutz");
	expectStart(SOFTWARE, RESET_SOFTWARE, 1, "danach SafeStop");
	lateFill();
	expectStart(WATCHDOG, RESET_DMA, 2, "DMA-Schutz, der Watchdog war schneller");
	lateFill();
	expectStart(SRC_SRSR_TEMPSENSE_RST_B_MASK, RESET_OTHER, 3, "gezählt, aber andere Ursache");
	expectStart(WATCHDOG, RESET_WATCHDOG, 3, "Watchdog ohne neuen Schutz");

	for (int cause : {RESET_UPLOAD_STORED, RESET_UPLOAD_ABORTED, RESET_UPLOAD_TIMEOUT})
	{
		restartSetUploadCause((resetCause_t)cause);
		expectStart(SOFTWARE, cause, 3, "Upload");
		expectStart(SOFTWARE, RESET_SOFTWARE, 3, "Upload-Grund nur einmal");
	}
	restartSetUploadCause(RESET_UPLOAD_STORED);
	expectStart(WATCHDOG, RESET_WATCHDOG, 3, "Watchdog im Upload");
	expectStart(SOFTWARE, RESET_SOFTWARE, 3, "Upload-Grund danach gelöscht");

	restartSetUploadCause(RESET_UPLOAD_STORED);
	lateFill();
	expectStart(POWER_ON | SOFTWARE | WATCHDOG, RESET_POWER_ON, 0, "Kaltstart löscht alles");
	expectStart(SOFTWARE, RESET_SOFTWARE, 0, "nach dem Kaltstart");

	// ipp_user_reset_b: laut Geräte-Header ein Kaltstart, also auch keine alte Kennung und keine alten Zähler
	for (uint32_t also : {0U, SOFTWARE, WATCHDOG})
	{
		fakeTrng = {};
		fakeTrng.tries = {{FakeTrng::VALUE, 0x12345678U}};
		CHECK(restartDrawBootId() == 0x12345678U, "Vorbereitung");
		lateFill();
		expectStart(SOFTWARE, RESET_DMA, 1, "Vorbereitung");
		restartSetUploadCause(RESET_UPLOAD_STORED);
		lateFill();
		expectStart(SRC_SRSR_IPP_USER_RESET_B_MASK | also, RESET_POWER_ON, 0, "Reset über ipp_user_reset_b");
		CHECK((s_data.bootId == 0U) && (s_data.uploadCause == 0U), "ipp_user_reset_b: Daten nicht gelöscht");
	}
}

static void counterLimit()
{
	expectStart(POWER_ON, RESET_POWER_ON, 0, "Kaltstart");
	for (int i = 1; i <= 300; i++)
	{
		lateFill();
		expectStart(SOFTWARE, RESET_DMA, (i < 255) ? i : 255, "Zähler");
	}
	expectStart(SOFTWARE, RESET_SOFTWARE, 255, "Zähler bleibt bei 255");
}

static void damagedData()
{
	restartData_t good;
	auto prepare = [&]
	{
		restartInit(POWER_ON);
		fakeTrng = {};
		fakeTrng.tries = {{FakeTrng::VALUE, 0x12345678U}};
		restartDrawBootId();
		lateFill();
		restartInit(SOFTWARE);
		restartSetUploadCause(RESET_UPLOAD_STORED);
		memcpy(&good, (const void*)&s_data, sizeof(good));
	};
	auto check = [](const char* name)
	{
		expectStart(SOFTWARE, RESET_SOFTWARE, 0, name);
		CHECK((s_data.bootId == 0U) && (s_data.uploadCause == 0U), "%s: Daten nicht gelöscht", name);
	};
	prepare();
	CHECK(good.bootId == 0x12345678U, "Vorbereitung");
	expectStart(SOFTWARE, RESET_UPLOAD_STORED, 1, "unbeschädigt");

	// jedes einzelne Bit
	for (size_t bit = 0; bit < 8U * sizeof(restartData_t); bit++)
	{
		prepare();
		((volatile uint8_t*)&s_data)[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
		check("Bit gekippt");
	}
	prepare();										// Aufbau einer anderen Firmware
	s_data.magic = RESTART_MAGIC + 1U;
	s_data.check = checkSum();
	check("anderes Kennwort");

	// der Zähler in dma.cpp hat keine Prüfsumme, passt aber nur gleich oder eins höher
	for (uint32_t wrong : {0U, 3U, 0x80000001U, 0xFFFFFFFFU})
	{
		prepare();
		dmaOverrunCount.store(wrong);
		check("Zähler passt nicht");
	}
	// Einschalten, das der Chip nicht als Kaltstart meldet: Zufall, alles 0, alles 1
	std::mt19937 random(1);
	for (int i = 0; i < 10000; i++)
	{
		uint32_t words[sizeof(restartData_t) / 4U];
		for (uint32_t& w : words) w = (i == 0) ? 0U : (i == 1) ? 0xFFFFFFFFU : (uint32_t)random();
		if (i % 2 != 0 && i > 1) words[0] = RESTART_MAGIC;
		memcpy((void*)&s_data, words, sizeof(words));
		dmaOverrunCount.store((i % 4 == 3) ? words[2] : (uint32_t)random());
		check("Zufallsinhalt");
	}
}

static uint32_t draw(std::vector<FakeTrng::Try> tries)
{
	fakeTrng = {};
	fakeTrng.tries = tries;
	const uint64_t start = fakeCycles;
	const uint32_t id = restartDrawBootId();
	const double ms = (double)(fakeCycles - start) / (FAKE_CPU_HZ / 1000.0);
	CHECK(fakeTrng.hangs == 0, "Treiber ohne fertigen Wert aufgerufen, er wartet ohne Grenze");
	CHECK(ms <= BOOT_ID_TRIES * BOOT_ID_TIMEOUT_MS + 1.0, "Ziehen dauert %.1f ms", ms);
	CHECK(fakeTrng.inits <= (int)BOOT_ID_TRIES, "%d Versuche", fakeTrng.inits);
	return id;
}

static void bootId()
{
	using T = FakeTrng;
	restartInit(POWER_ON);
	CHECK(draw({{T::VALUE, 5U}}) == 5U, "erste Kennung");
	restartInit(SOFTWARE);
	CHECK((draw({{T::VALUE, 5U}, {T::VALUE, 5U}, {T::VALUE, 6U}}) == 6U) && (fakeTrng.inits == 3), "gleiche Kennung wie vorher");
	restartInit(WATCHDOG);
	CHECK((draw({{T::VALUE, 0U}, {T::VALUE, 7U}}) == 7U) && (fakeTrng.inits == 2), "0 gezogen");
	restartInit(SOFTWARE);
	CHECK(draw({{T::ERROR, 0U}, {T::NOTHING, 0U}, {T::VALUE, 8U}}) == 8U, "Fehler, dann Wert");

	// aufgeben: keine Kennung, auch keine Ersatzkennung
	restartInit(SOFTWARE);
	CHECK(draw({{T::NOTHING, 0U}}) == 0U, "Generator hängt");
	CHECK(fakeTrng.inits == (int)BOOT_ID_TRIES, "Zahl der Versuche");
	CHECK(draw({{T::NOTHING_THEN_VALUE, 9U}}) == 0U, "Generator zu langsam");
	CHECK(draw({{T::ERROR, 9U}}) == 0U, "Generator meldet Fehler");
	CHECK(draw({{T::VALUE, 0U}}) == 0U, "Generator liefert immer 0");
	CHECK(draw({{T::VALUE, 8U}}) == 0U, "Generator liefert immer die vorige Kennung");
	fakeTrng.initFails = true;
	CHECK(restartDrawBootId() == 0U, "TRNG_Init() scheitert");

	// auch nach Starts ohne Kennung zählt die letzte
	restartInit(SOFTWARE);
	CHECK(draw({{T::VALUE, 8U}, {T::VALUE, 10U}}) == 10U, "vorige Kennung vergessen");

	// Überlauf des Taktzählers während des Wartens
	fakeAdvance((uint32_t)(0x100000000ULL - (fakeCycles & 0xFFFFFFFFULL)) - 1000U);
	CHECK(draw({{T::NOTHING, 0U}, {T::VALUE, 11U}}) == 11U, "Taktzähler läuft über");

	// die Kennung ändert Zähler und Upload-Grund nicht
	restartInit(POWER_ON);
	lateFill();
	restartInit(SOFTWARE);
	draw({{T::VALUE, 12U}});
	restartSetUploadCause(RESET_UPLOAD_ABORTED);
	expectStart(SOFTWARE, RESET_UPLOAD_ABORTED, 1, "Kennung und Zähler zusammen");
	CHECK(s_data.bootId == 12U, "Kennung nach dem Upload-Grund weg");
}

int main()
{
	causes();
	counterLimit();
	damagedData();
	bootId();
	return result();
}
