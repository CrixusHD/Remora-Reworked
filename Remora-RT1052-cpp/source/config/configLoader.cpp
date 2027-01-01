#include "configLoader.h"

#include <cstdio>
#include <cstring>

#include "configuration.h"
#include "extern.h"
#include "moduleConfig.h"

#include "modules/DMAstepgen/DMAstepgen.h"
#include "modules/digitalPin/digitalPin.h"
#include "modules/encoder/encoder.h"
#include "modules/nvmpg/nvmpg.h"
#include "modules/pwm/spindlePwm.h"
#include "modules/qdc/qdc.h"
#include "modules/stepgen/stepgen.h"


// everything a configuration can contain
static const struct
{
	const char*		thread;
	const char*		type;
	lockReason_t	(*create)(void);
	bool*			used;					// for the thread start and the config upload
} moduleTypes[] =
{
	{"DMA",		"DMAstepgen",	createDMAstepgen,	&hasDMAthread},
	{"Base",	"Stepgen",		createStepgen,		&hasBaseThread},
	{"Base",	"Encoder",		createEncoder,		&hasBaseThread},
	{"Base",	"QDC",			createQdc,			&hasBaseThread},
	{"Servo",	"Digital Pin",	createDigitalPin,	&hasServoThread},
	{"Servo",	"Spindle PWM",	createSpindlePWM,	&hasServoThread},
	{"Servo",	"NVMPG",		createNVMPG,		&hasServoThread},
};


// Input for the parser that remembers how far it has read: ArduinoJson ignores everything behind the closing bracket, so a
// "}" too many in the middle of the file would silently drop all modules behind it.
struct JsonText
{
	struct const_iterator
	{
		const char** position;
		const char* last;
		const char* operator++(int) { return (*this->position)++; }
		bool operator==(const const_iterator&) const { return *this->position == this->last; }
	};

	const char** position;
	const char* last;									// behind the last character
	const_iterator begin() const { return {this->position, this->last}; }
	const_iterator end() const { return {this->position, this->last}; }
};


void ConfigLoader::fail(lockReason_t reason, uint32_t moduleNumber)
{
	if (moduleNumber != 0U)
	{
		printf("!! Configuration error in module %lu of \"Modules\": reason %u\n", (unsigned long)moduleNumber, reason);
	}
	else
	{
		printf("!! Configuration error: reason %u\n", reason);
	}

	if (this->ok())
	{
		this->lockReason = reason;
		this->lockModule = (uint8_t)((moduleNumber > 255U) ? 255U : moduleNumber);
	}
}


bool ConfigLoader::parse(JsonDocument& doc, const char* json, size_t length)
{
	// Only NULs at the end are padding (the upload fills up to 4 bytes). In front of other text a NUL is an error like any
	// other wrong character: what follows it must not be ignored.
	while ((length > 0U) && (json[length - 1U] == '\0'))
	{
		length--;
	}

	const char* position = json;
	const char* const last = json + length;
	const JsonText text = {&position, last};
	const DeserializationError error = deserializeJson(doc, text);

	printf("Config deserialisation - ");

	if (error == DeserializationError::NoMemory)
	{
		printf("Not enough memory\n");
		this->fail(LOCK_JSON_TOO_LARGE);
		return false;
	}
	if (error)
	{
		printf("%s, near character %ld\n", error.c_str(), (long)(position - json));
		this->fail(LOCK_JSON_INVALID);
		return false;
	}
	while ((position != last) && ((*position == ' ') || (*position == '\t') || (*position == '\r') || (*position == '\n')))
	{
		position++;
	}
	if (position != last)
	{
		printf("there is more text behind the end, character %ld (a bracket too many?)\n", (long)(position - json));
		this->fail(LOCK_JSON_INVALID);
		return false;
	}

	printf("Deserialization succeeded\n");
	return true;
}


bool ConfigLoader::checkUpload(JsonDocument& doc, const char* json, size_t length)
{
	const uint32_t baseInUse = base_freq;
	const uint32_t servoInUse = servo_freq;

	if (this->parse(doc, json, length))
	{
		this->checkTopLevel(doc);
		this->loadThreads(doc);
	}
	base_freq = baseInUse;
	servo_freq = servoInUse;
	return this->ok();
}


void ConfigLoader::checkTopLevel(JsonDocument& doc)
{
	const JsonObject root = doc.as<JsonObject>();
	const char* repeated = ModuleConfig::repeatedKey(root);

	if (repeated != nullptr)
	{
		printf("Error - \"%s\" occurs twice\n", repeated);
		this->fail(LOCK_NO_CONFIG);
	}
	for (JsonPair pair : root)
	{
		const char* key = pair.key().c_str();
		if (strcmp(key, "Board") && strcmp(key, "Threads") && strcmp(key, "Modules") && strcmp(key, "Comment"))
		{
			printf("Error - \"%s\" is an unknown key (check the spelling)\n", key);
			this->fail(LOCK_NO_CONFIG);
		}
	}
	if (root.containsKey("Board") && !root["Board"].is<const char*>())
	{
		printf("Error - \"Board\" is not a text in quotation marks\n");
		this->fail(LOCK_NO_CONFIG);
	}
	if (root["Modules"].as<JsonArray>().size() == 0U)
	{
		printf("Error - the list \"Modules\" is missing or empty\n");
		this->fail(LOCK_NO_CONFIG);
	}
}


void ConfigLoader::loadThreads(JsonDocument& doc)
{
	const JsonObject root = doc.as<JsonObject>();
	bool seen[3] = {false, false, false};

	if (!root.containsKey("Threads"))
	{
		return;											// default frequencies
	}
	if (!root["Threads"].is<JsonArray>())
	{
		printf("Error - \"Threads\" is not a list\n");
		this->fail(LOCK_THREAD);
		return;
	}
	for (JsonVariant entry : root["Threads"].as<JsonArray>())
	{
		if (!this->loadThread(entry.as<JsonObject>(), seen))
		{
			this->fail(LOCK_THREAD);
		}
	}
}


bool ConfigLoader::loadThread(JsonObject entry, bool (&seen)[3])
{
	static const struct
	{
		const char* name;
		uint32_t	min, max;
		uint32_t*	frequency;							// nullptr: the frequency is fixed, "Frequency" has no effect
	} threads[3] =
	{
		{"Base",	BASE_FREQ_MIN,	BASE_FREQ_MAX,	&base_freq},
		{"Servo",	SERVO_FREQ_MIN,	SERVO_FREQ_MAX,	&servo_freq},
		{"DMA",		0U,				0U,				nullptr},
	};

	for (JsonPair pair : entry)
	{
		const char* key = pair.key().c_str();
		if (strcmp(key, "Thread") && strcmp(key, "Frequency") && strcmp(key, "Comment"))
		{
			printf("Error - thread entry: \"%s\" is an unknown key (check the spelling)\n", key);
			return false;
		}
	}
	if (ModuleConfig::repeatedKey(entry) != nullptr)
	{
		printf("Error - thread entry: \"%s\" occurs twice\n", ModuleConfig::repeatedKey(entry));
		return false;
	}

	const char* name = entry["Thread"];
	int i = 0;
	while ((i < 3) && ((name == nullptr) || strcmp(name, threads[i].name)))
	{
		i++;
	}
	if (i == 3)
	{
		printf("Error - thread entry: \"Thread\" is missing or unknown: %s\n", (name != nullptr) ? name : "");
		return false;
	}
	if (seen[i])
	{
		printf("Error - two entries for the thread %s\n", name);
		this->fail(LOCK_DUPLICATE);
		return true;									// reported
	}
	seen[i] = true;

	if (threads[i].frequency == nullptr)
	{
		return true;
	}
	const JsonVariant value = entry["Frequency"];
	if (!value.is<uint32_t>() || (value.as<uint32_t>() < threads[i].min) || (value.as<uint32_t>() > threads[i].max))
	{
		printf("Error - %s thread: \"Frequency\" must be a whole number %lu ... %lu - keeping %lu\n", name,
				(unsigned long)threads[i].min, (unsigned long)threads[i].max, (unsigned long)*threads[i].frequency);
		return false;
	}
	*threads[i].frequency = value.as<uint32_t>();
	printf("Setting %s thread frequency to %lu\n", name, (unsigned long)*threads[i].frequency);
	return true;
}


void ConfigLoader::loadModules(JsonDocument& doc)
{
	uint32_t number = 0;
	ModuleConfig::claimed = ConfigClaims();

	for (JsonVariant entry : doc["Modules"].as<JsonArray>())
	{
		number++;
		module = entry.as<JsonObject>();

		const lockReason_t reason = this->loadModule();
		if (reason != LOCK_NONE)
		{
			this->fail(reason, number);
		}
	}
}


lockReason_t ConfigLoader::loadModule()
{
	const char* thread = module["Thread"];
	const char* type = module["Type"];

	// a missing key gave strcmp(nullptr) -> HardFault -> reset -> the same config again: boot loop (review K3)
	if ((thread == nullptr) || (type == nullptr))
	{
		printf("\nError - module entry without \"Thread\" or \"Type\"\n");
		return LOCK_MODULE_TYPE;
	}

	for (const auto& known : moduleTypes)
	{
		if (!strcmp(thread, known.thread) && !strcmp(type, known.type))
		{
			printf("\n%s thread object\n", thread);
			*known.used = true;
			if (known.create == createQdc)
			{
				hasQDC = true;
			}
			return known.create();
		}
	}

	printf("\nError - there is no module type \"%s\" for the thread \"%s\"\n", type, thread);
	return LOCK_MODULE_TYPE;
}
