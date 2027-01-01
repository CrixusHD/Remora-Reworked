#ifndef CONFIGLOADER_H
#define CONFIGLOADER_H

#include <cstddef>
#include <cstdint>

#include "remora.h"
#include "lib/ArduinoJson6/ArduinoJson.h"

// valid thread frequencies (review K3: 0 gave a division by zero -> GPT interrupt storm at boot, far too high
// values starve everything else)
#define BASE_FREQ_MIN		1000U
#define BASE_FREQ_MAX		100000U
#define SERVO_FREQ_MIN		250U
#define SERVO_FREQ_MAX		4000U

/*
 * Loads the JSON configuration and checks it strictly (D-12). Every error is printed, the first one is kept: main()
 * locks the board with it until the next reset. What is wrong is skipped, the rest is loaded all the same: the outputs
 * of these modules are held in the safe state then, and a corrected configuration can be uploaded.
 * The values of a module are checked where they are used, in its create...() function (moduleConfig.h).
 */
class ConfigLoader
{
  public:

	void fail(lockReason_t reason, uint32_t moduleNumber = 0);

	// "length" counts, not the first NUL. NULs at the very end are padding. false: nothing of "doc" may be used
	bool parse(JsonDocument& doc, const char* json, size_t length);
	void checkTopLevel(JsonDocument& doc);
	void loadThreads(JsonDocument& doc);				// sets base_freq and servo_freq, before createThreads()
	void loadModules(JsonDocument& doc);				// creates the modules and registers them in the threads

	// Everything above that works without creating modules, for a config upload while the old configuration is loaded.
	// "doc" is overwritten, the frequencies in use stay. The entries of "Modules" are checked at the next start only.
	bool checkUpload(JsonDocument& doc, const char* json, size_t length);

	bool ok() const { return this->lockReason == LOCK_NONE; }
	lockReason_t reason() const { return this->lockReason; }
	uint8_t moduleNumber() const { return this->lockModule; }	// position in "Modules", from 1, 0 = no module

  private:

	lockReason_t	lockReason = LOCK_NONE;
	uint8_t			lockModule = 0;

	bool loadThread(JsonObject entry, bool (&seen)[3]);
	lockReason_t loadModule();							// the global "module"
};

#endif
