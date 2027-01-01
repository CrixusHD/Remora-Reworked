// LinuxCNC-Seite des gemeinsamen Tests: die unveränderte Komponente remora-eth-3.0.c, angesprochen wie in einer HAL-Datei
// nur über die Namen ihrer Pins und Funktionen. Zeit und Netz kommen aus netz.h.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

int	 halLoad(void);								// loadrt, 0 = geladen
void* halFind(const char* name);				// Wert eines Pins oder Parameters
void halCall(const char* function, long period);
void halSetWriteNo(uint32_t last);				// als hätte die Komponente schon so viele WRITEs gesendet

// legt netz.h an
long long simNow(void);
void	simDelay(long ns);
void	simMessage(int level, const char* text);
void	simSend(const void* data, size_t n);
ssize_t simReceive(void* data, size_t n);		// -1 = nichts da

// Dieselbe Übersetzung ein zweites Mal (tests/run.py), mit eigenen Variablen: Komponente nach einem Neustart von LinuxCNC
int	 halLoadNeu(void);
void* halFindNeu(const char* name);
void halCallNeu(const char* function, long period);
void halSetWriteNoNeu(uint32_t last);

#ifdef __cplusplus
}
#endif
