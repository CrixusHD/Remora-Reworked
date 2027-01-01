// Attrappen für HAL, RTAPI und das Anlegen der Sockets, benutzt von test_hal.c und test_nvmpg.c. Vor der Komponente einbinden,
// danach dort send und recv ersetzen.
#pragma once
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "rtapi.h"
#include "rtapi_app.h"
#include "hal.h"
#include "../check.h"

// ---------------------------------------------------------------- HAL und RTAPI
static long long now;
static int prints;
static char lastText[1024];				// letzte Meldung
static char textBefore[1024];			// die davor
static struct { char name[48]; hal_pin_dir_t dir; volatile void* value; } pins[256];
static int pinCount;
long long rtapi_get_time(void) { return now; }
void rtapi_delay(long ns) { now += ns; }
void rtapi_print(const char* f, ...) { prints++; }
void rtapi_print_msg(msg_level_t l, const char* f, ...)
{
	va_list a;
	va_start(a, f);
	strcpy(textBefore, lastText);
	vsnprintf(lastText, sizeof(lastText), f, a);
	va_end(a);
	prints++;
}
int rtapi_snprintf(char* b, unsigned long n, const char* f, ...)
{
	va_list a;
	va_start(a, f);
	int r = vsnprintf(b, n, f, a);
	va_end(a);
	return r;
}

// Laden und Entladen: Aufruf Nr. failAt schlägt fehl (0 = der erste, -1 = keiner), dazu wird gezählt, was offen bleibt
static int failAt = -1, loadSteps, halUsers, halReady, openSockets, wrongCloses;
static int fails(void) { return loadSteps++ == failAt; }

int hal_init(const char* n) { if (fails()) return -1; halUsers++; return 1; }
int hal_exit(int i) { halUsers--; return 0; }
int hal_ready(int i) { if (fails()) return -1; halReady++; return 0; }
void* hal_malloc(long n) { return fails() ? NULL : calloc(1, n); }
static void* newPin(hal_pin_dir_t dir, const char* f, va_list a)
{
	CHECK(pinCount < 256, "zu viele Pins");
	vsnprintf(pins[pinCount].name, sizeof(pins[0].name), f, a);
	pins[pinCount].dir = dir;
	return (void*)(pins[pinCount++].value = calloc(1, sizeof(double)));
}
#define NEW_PIN(fn, T) int fn(hal_pin_dir_t d, T** p, int c, const char* f, ...) { if (fails()) return -1; va_list a; va_start(a, f); *p = newPin(d, f, a); va_end(a); return 0; }
NEW_PIN(hal_pin_bit_newf, hal_bit_t)
NEW_PIN(hal_pin_float_newf, hal_float_t)
NEW_PIN(hal_pin_s32_newf, hal_s32_t)
NEW_PIN(hal_pin_u32_newf, hal_u32_t)
int hal_param_float_newf(hal_param_dir_t d, hal_float_t* p, int c, const char* f, ...) { return fails() ? -1 : 0; }
int hal_export_funct(const char* n, void (*f)(void*, long), void* a, int fp, int r, int c) { return fails() ? -1 : 0; }

// ---------------------------------------------------------------- Sockets
static int newSocket(void) { if (fails()) { errno = EMFILE; return -1; } openSockets++; return 3; }
static int socketCall(void) { if (fails()) { errno = EADDRINUSE; return -1; } return 0; }
static int closeSocket(int s)
{
	if ((s != 3) || (openSockets != 1)) wrongCloses++;
	openSockets--;
	return 0;
}
#define socket(a, b, c) newSocket()
#define bind(a, b, c) socketCall()
#define connect(a, b, c) socketCall()
#define setsockopt(a, b, c, d, e) socketCall()
#define shutdown(a, b) 0
#define close(a) closeSocket(a)

// ---------------------------------------------------------------- Laden und Entladen, einmal je Fehlerstelle
// Jede Gruppe läuft in eigenen Prozessen, die Komponenten halten ihren Zustand in globalen Variablen.
static void isolated(const char* name, void (*run)(int), int value)
{
	int status = 0;
	fflush(NULL);
	const pid_t pid = fork();
	if (pid == 0) { checksFailed = 0; run(value); _exit(result()); }
	CHECK((pid > 0) && (waitpid(pid, &status, 0) == pid) && WIFEXITED(status) && (WEXITSTATUS(status) == 0),
		  "Fall %s(%d): Status 0x%x", name, value, status);
}

static void loadFailing(int step)		// LinuxCNC ruft nach einem Fehler beim Laden rtapi_app_exit() nicht auf
{
	failAt = step;
	loadSteps = pinCount = 0;
	CHECK(rtapi_app_main() < 0, "Fehler in Schritt %d wird nicht gemeldet", step);
	CHECK(prints > 0, "Schritt %d: keine Meldung", step);
	CHECK((openSockets == 0) && (halUsers == 0) && (wrongCloses == 0), "Schritt %d: %d Sockets offen, %d-mal bei HAL angemeldet, %d-mal falsch geschlossen",
		  step, openSockets, halUsers, wrongCloses);
}

static void loadAndUnload(void)
{
	CHECK(rtapi_app_main() == 0, "Laden schlägt fehl");
	CHECK((openSockets == 1) && (halUsers == 1), "geladen: %d Sockets, %d-mal bei HAL angemeldet", openSockets, halUsers);
	CHECK(halReady == 1, "geladen: %d-mal hal_ready()", halReady);
	const int steps = loadSteps;
	rtapi_app_exit();
	CHECK((openSockets == 0) && (halUsers == 0) && (wrongCloses == 0), "entladen: %d Sockets offen, %d-mal bei HAL angemeldet, %d-mal falsch geschlossen",
		  openSockets, halUsers, wrongCloses);
	CHECK(steps > 20, "nur %d Schritte beim Laden", steps);
	for (int i = 0; i < steps; i++)
	{
		prints = 0;
		isolated("loadFailing", loadFailing, i);
	}
}
