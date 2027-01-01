// Bindet remora-eth-3.0.c unverändert mit den echten LinuxCNC-Headern ein. HAL-Funktionen und Sockets sind Attrappen.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <unistd.h>
#include "rtapi.h"
#include "rtapi_app.h"
#include "hal.h"
#include "hal_seite.h"

// ---------------------------------------------------------------- HAL und RTAPI
static struct { char name[48]; volatile void* value; } values[320];
static struct { char name[48]; void (*run)(void*, long); void* arg; } functions[8];
static int valueCount, functionCount;

static void die(const char* what, const char* name)
{
	fprintf(stderr, "  HAL-Attrappe: %s %s\n", what, name);
	exit(3);
}

long long rtapi_get_time(void) { return simNow(); }
void rtapi_delay(long ns) { simDelay(ns); }
static void message(int level, const char* f, va_list a)
{
	char text[1024];
	vsnprintf(text, sizeof(text), f, a);
	simMessage(level, text);
}
void rtapi_print(const char* f, ...) { va_list a; va_start(a, f); message(RTAPI_MSG_ALL, f, a); va_end(a); }
void rtapi_print_msg(msg_level_t l, const char* f, ...) { va_list a; va_start(a, f); message(l, f, a); va_end(a); }
int rtapi_snprintf(char* b, unsigned long n, const char* f, ...)
{
	va_list a;
	va_start(a, f);
	const int r = vsnprintf(b, n, f, a);
	va_end(a);
	return r;
}
int hal_init(const char* n) { return 1; }
int hal_exit(int i) { return 0; }
int hal_ready(int i) { return 0; }
void* hal_malloc(long n) { return calloc(1, n); }

static volatile void* add(volatile void* value, const char* f, va_list a)
{
	char name[sizeof(values[0].name)];
	vsnprintf(name, sizeof(name), f, a);
	for (int i = 0; i < valueCount; i++) if (!strcmp(values[i].name, name)) die("doppelt angelegt:", name);
	if (valueCount == (int)(sizeof(values) / sizeof(values[0]))) die("zu viele Pins bei", name);
	strcpy(values[valueCount].name, name);
	return values[valueCount++].value = value;
}
#define NEW_PIN(fn, T) int fn(hal_pin_dir_t d, T** p, int c, const char* f, ...) \
	{ va_list a; va_start(a, f); *p = (T*)add(calloc(1, sizeof(double)), f, a); va_end(a); return 0; }
NEW_PIN(hal_pin_bit_newf, hal_bit_t)
NEW_PIN(hal_pin_float_newf, hal_float_t)
NEW_PIN(hal_pin_s32_newf, hal_s32_t)
NEW_PIN(hal_pin_u32_newf, hal_u32_t)
int hal_param_float_newf(hal_param_dir_t d, hal_float_t* p, int c, const char* f, ...)
{
	va_list a;
	va_start(a, f);
	add(p, f, a);
	va_end(a);
	return 0;
}
int hal_export_funct(const char* n, void (*f)(void*, long), void* a, int fp, int r, int c)
{
	if (functionCount == (int)(sizeof(functions) / sizeof(functions[0]))) die("zu viele Funktionen bei", n);
	snprintf(functions[functionCount].name, sizeof(functions[0].name), "%s", n);
	functions[functionCount].run = f;
	functions[functionCount++].arg = a;
	return 0;
}

// ---------------------------------------------------------------- Socket
static ssize_t netSend(int s, const void* data, size_t n, int flags) { simSend(data, n); return (ssize_t)n; }
static ssize_t netReceive(int s, void* data, size_t n, int flags) { return simReceive(data, n); }
#define send netSend
#define recv netReceive
#define socket(a, b, c) 3
#define bind(a, b, c) 0
#define connect(a, b, c) 0
#define setsockopt(a, b, c, d, e) 0
#include "remora-eth-3.0.c"

// ----------------------------------------------------------------
int halLoad(void) { return rtapi_app_main(); }
void* halFind(const char* name)
{
	for (int i = 0; i < valueCount; i++) if (!strcmp(values[i].name, name)) return (void*)values[i].value;
	die("kein Pin", name);
	return NULL;
}
void halCall(const char* function, long period)
{
	for (int i = 0; i < functionCount; i++)
	{
		if (!strcmp(functions[i].name, function)) { functions[i].run(functions[i].arg, period); return; }
	}
	die("keine Funktion", function);
}
void halSetWriteNo(uint32_t last) { writeNo = last; }
