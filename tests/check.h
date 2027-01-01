// Prüfmakro und Exit-Codes der PC-Tests. Ergebnisse gehen nach stderr, die Ausgaben der Firmware nach stdout.
#pragma once
#include <stdio.h>

#define EXIT_ERWARTETER_FEHLER 42		// nicht 3: das liefert abort() unter Windows

static int checksFailed = 0;

#define CHECK(cond, ...)														\
	do {																		\
		if (!(cond) && (checksFailed++ < 15)) {									\
			fprintf(stderr, "  FEHLER %s:%d (%s) ", __FILE__, __LINE__, #cond);	\
			fprintf(stderr, __VA_ARGS__);										\
			fputc('\n', stderr);												\
		}																		\
	} while (0)

#define INFO(...) (fprintf(stderr, "  "), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))

static inline int result(void)
{
	if (checksFailed) INFO("%d Prüfungen fehlgeschlagen", checksFailed);
	return checksFailed ? 1 : 0;
}

// Für Tests, die einen bekannten Befund zeigen. Ein fehlgeschlagenes CHECK bleibt ein echter Fehler: es sichert die
// Voraussetzungen ab, der Befund selbst steht in "shown".
static inline int resultKnownBug(const char* id, bool shown)
{
	if (checksFailed) return result();
	if (!shown) return 0;
	fprintf(stderr, "BEFUND %s\n", id);
	return EXIT_ERWARTETER_FEHLER;
}
