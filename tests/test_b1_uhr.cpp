// Befund B-1: Millisekunden-Uhr (lwip/port/sys_arch.c) und die lwIP-Timer (timeouts.c, mit unserer lwipopts.h), die ohne
// sie nie liefen. Dass main() die Uhr startet, prüft tests/run.py am Quelltext: remora-rt1052.cpp läuft am PC nicht.
// Beide Quellen stehen hier in einer Übersetzungseinheit, damit der Test time_now kurz vor den Überlauf stellen kann.
#include "../Remora-RT1052-cpp/lwip/port/sys_arch.c"
#include "../Remora-RT1052-cpp/lwip/src/core/timeouts.c"
#include "check.h"
#include <cstdlib>

FakeSysTick fakeSysTick = {0U, 0};

// ---------------------------------------------------------------- was timeouts.c vom Rest von lwIP braucht
static int arpRuns, reassRuns;
void etharp_tmr(void) { arpRuns++; }
void ip_reass_tmr(void) { reassRuns++; }
void tcp_tmr(void) {}
void dhcp_coarse_tmr(void) {}
void dhcp_fine_tmr(void) {}
void acd_tmr(void) {}
struct tcp_pcb *tcp_active_pcbs, *tcp_tw_pcbs;
static int timersInUse;
void* memp_malloc(memp_t) { timersInUse++; return malloc(sizeof(struct sys_timeo)); }
void memp_free(memp_t, void* mem) { timersInUse--; free(mem); }

static void runMs(uint32_t ms, bool mainLoop)
{
	for (uint32_t i = 0; i < ms; i++)
	{
		time_isr();								// ruft SysTick_Handler() in remora-rt1052.cpp auf
		if (mainLoop) sys_check_timeouts();
	}
}

static void timers(uint32_t start)
{
	time_now = start;
	next_timeout = nullptr;						// neuer Start, die alten Einträge bleiben liegen
	timersInUse = 0;
	arpRuns = reassRuns = 0;
	sys_timeouts_init();
	const int perPass = timersInUse;
	CHECK((perPass > 0) && (perPass <= MEMP_NUM_SYS_TIMEOUT), "%d Timer, Platz für %d", perPass, MEMP_NUM_SYS_TIMEOUT);

	runMs(10000U, true);
	CHECK((uint32_t)(sys_now() - start) == 10000U, "Start %u: Uhr geht falsch", (unsigned)start);
	CHECK((arpRuns == 10) && (reassRuns == 10), "Start %u: ARP %d, Fragmente %d statt 10 Läufe in 10 s", (unsigned)start,
		  arpRuns, reassRuns);

	// Hauptschleife steht 3 s (Flash löschen, Konsole): danach kein Nachholen, die Timer laufen normal weiter
	arpRuns = 0;
	runMs(3000U, false);
	sys_check_timeouts();
	CHECK(arpRuns == 1, "Start %u: nach 3 s Pause %d ARP-Läufe auf einmal", (unsigned)start, arpRuns);
	runMs(5000U, true);
	CHECK(arpRuns == 6, "Start %u: %d statt 6 ARP-Läufe nach der Pause", (unsigned)start, arpRuns);
	CHECK(timersInUse == perPass, "Start %u: %d statt %d Timer belegt", (unsigned)start, timersInUse, perPass);
}

int main()
{
	CHECK(sys_now() == 0U, "Uhr beginnt nicht bei 0");
	time_init();
	CHECK(fakeSysTick.configs == 1, "SysTick nicht eingerichtet");
	CHECK(fakeSysTick.ticks == FAKE_CPU_HZ / 1000U, "%u Takte je ms statt %u", (unsigned)fakeSysTick.ticks, FAKE_CPU_HZ / 1000U);

	timers(0U);
	timers(0xFFFFFFFFU - 4500U);				// Überlauf nach 4,5 s (sonst nach 49,7 Tagen)
	timers(0xFFFFFFFFU - 11000U);				// Überlauf in der Pause
	return result();
}
