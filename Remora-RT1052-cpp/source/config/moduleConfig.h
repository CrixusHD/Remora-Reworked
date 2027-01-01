#ifndef MODULECONFIG_H
#define MODULECONFIG_H

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "configuration.h"
#include "remora.h"
#include "drivers/pin/pin.h"
#include "lib/ArduinoJson6/ArduinoJson.h"

/*
 * Strict reading of one entry of the JSON list "Modules" (D-12). The create...() functions read ALL their values with
 * this class, so there is one set of rules only: what is not read here is an unknown key and rejects the module.
 *
 *   ModuleConfig config(module);
 *   const int bit = config.integer("Data Bit", 0, 31);
 *   config.claimInputBit(bit);
 *   if (!config.accept()) return config.reason();		// nothing may be created before this line
 *
 * After an error the returned values are placeholders. Header only: the PC tests link the modules without the loader.
 */

// What the firmware and the accepted modules occupy (A-7)
struct ConfigClaims
{
	uint32_t pins[5] = {};			// GPIO1 ... GPIO4, bit = pin
	uint32_t joints = 0, processVariables = 0, setPoints = 0, encoders = 0;
	uint32_t inputBits = 0, outputBits = 0;
	uint32_t single = 0;			// bit 0: NVMPG

	ConfigClaims()
	{
		// Pins with a fixed function (BOARD_InitPins() in pin_mux.c), they never work as GPIO: GPIO_B1_00 / 01 debug console,
		// GPIO_B1_04 ... 15 ethernet and LPUART5 (NVMPG)
		this->pins[2] = (0x3U << 16) | (0xFFFU << 20);
		// Pads that are not switched to GPIO: an input there would always look like "not triggered". Pin does not set the
		// multiplexer. GPIO_AD_B0_04 ... 09 and 11 are boot mode and JTAG / SWD after a reset (ALT0, all other pads ALT5 = GPIO),
		// BOARD_InitPins() only switches GPIO_AD_B0_10. GPIO_SD_B1_05 ... 11 are the flash the firmware runs from: the boot ROM
		// switches them to FlexSPI A for qspiflash_config (4 pads, clock looped back from the DQS pad).
		this->pins[1] = (0x3FU << 4) | (1U << 11);
		this->pins[3] = 0x7FU << 5;

		uint8_t port = 0, pin = 0;
		if (Pin::parse(LED, port, pin))				// RemoraComms
		{
			this->pins[port] |= 1U << pin;
		}
	}
};

class ModuleConfig
{
  public:

	inline static ConfigClaims claimed;				// the loader starts with a new one

	explicit ModuleConfig(JsonObject module) : module(module), next(claimed)
	{
		this->ignore("Thread");						// checked by the loader
		this->ignore("Type");
		this->ignore("Comment");
	}

	// ---------------------------------------------------------------- values
	int32_t integer(const char* key, int32_t min, int32_t max)
	{
		const JsonVariant value = this->read(key);
		if (value.isNull())
		{
			this->fail(LOCK_MODULE_VALUE, key, "is missing");
		}
		else if (!value.is<int32_t>())
		{
			this->fail(LOCK_MODULE_VALUE, key, "is not a whole number");
		}
		else if ((value.as<int32_t>() < min) || (value.as<int32_t>() > max))
		{
			printf("Error - \"%s\": %ld is not in %ld ... %ld\n", key, (long)value.as<int32_t>(), (long)min, (long)max);
			this->fail(LOCK_MODULE_VALUE, key, "is out of range");
		}
		else
		{
			return value.as<int32_t>();
		}
		return min;
	}
	int32_t integerOr(const char* key, int32_t fallback, int32_t min, int32_t max)
	{
		return this->has(key) ? this->integer(key, min, max) : fallback;
	}

	// "Px_y" on one of the ports (bit 1 = GPIO1 ... bit 4 = GPIO4)
	const char* pin(const char* key, uint32_t ports = 0x1EU)
	{
		const char* value = this->text(key);
		uint8_t port = 0, number = 0;
		if (value == nullptr)
		{
			return "";
		}
		if (!Pin::parse(value, port, number))
		{
			this->fail(LOCK_MODULE_VALUE, key, "is not a pin (P1_0 ... P4_31)");
		}
		else if (((ports >> port) & 1U) == 0U)
		{
			this->fail(LOCK_MODULE_VALUE, key, "is on a port this module cannot use");
		}
		return value;
	}
	const char* pinOrNull(const char* key, uint32_t ports = 0x1EU)
	{
		return this->has(key) ? this->pin(key, ports) : nullptr;
	}

	// position in the list, exactly this spelling
	int choice(const char* key, std::initializer_list<const char*> names)
	{
		const char* value = this->text(key);
		int i = 0;
		for (const char* name : names)
		{
			if ((value != nullptr) && !strcmp(value, name))
			{
				return i;
			}
			i++;
		}
		if (value != nullptr)
		{
			this->fail(LOCK_MODULE_VALUE, key, "is none of the possible values (check the spelling)");
		}
		return 0;
	}
	int choiceOr(const char* key, int fallback, std::initializer_list<const char*> names)
	{
		return this->has(key) ? this->choice(key, names) : fallback;
	}

	void ignore(const char* key)					// a known key that has no effect
	{
		if (this->keyCount < MAX_KEYS)
		{
			this->keys[this->keyCount++] = key;
		}
		else
		{
			this->fail(LOCK_MODULE_VALUE, key, "- too many keys, increase MAX_KEYS");
		}
	}

	// ---------------------------------------------------------------- resources, each only once
	void claimPin(const char* pin)
	{
		uint8_t port = 0, number = 0;
		if (this->ok() && Pin::parse(pin, port, number))
		{
			this->claim(this->next.pins[port], number, pin);
		}
	}
	void claimJoint(int joint)				{ this->claim(this->next.joints, joint, "Joint Number"); }
	void claimProcessVariable(int index)	{ this->claim(this->next.processVariables, index, "PV[i]"); }
	void claimSetPoint(int index)			{ this->claim(this->next.setPoints, index, "SP[i]"); }
	void claimEncoder(int number)			{ this->claim(this->next.encoders, number, "ENC No"); }
	void claimInputBit(int bit)				{ this->claim(this->next.inputBits, bit, "Data Bit (input)"); }
	void claimOutputBit(int bit)			{ this->claim(this->next.outputBits, bit, "Data Bit (output)"); }
	void claimNvmpg()						{ this->claim(this->next.single, 0, "NVMPG"); }

	// ---------------------------------------------------------------- result
	// The first error is kept.
	void fail(lockReason_t reason, const char* what, const char* message)
	{
		printf("Error - \"%s\" %s\n", what, message);
		if (this->ok())
		{
			this->lockReason = reason;
		}
	}
	bool ok() const { return this->lockReason == LOCK_NONE; }
	lockReason_t reason() const { return this->lockReason; }

	// The parser keeps both entries of a repeated key, the second one would have no effect. Typical cause: the "}, {"
	// between two entries is missing. nullptr = none.
	static const char* repeatedKey(JsonObject object)
	{
		for (JsonPair pair : object)
		{
			int count = 0;
			for (JsonPair other : object)
			{
				count += !strcmp(pair.key().c_str(), other.key().c_str()) ? 1 : 0;
			}
			if (count > 1)
			{
				return pair.key().c_str();
			}
		}
		return nullptr;
	}

	// All values read: rejects unknown and repeated keys. Only an accepted module occupies its resources.
	bool accept()
	{
		const char* repeated = repeatedKey(this->module);
		if (repeated != nullptr)
		{
			this->fail(LOCK_MODULE_VALUE, repeated, "occurs twice in this module (\"}, {\" missing?)");
		}
		for (JsonPair pair : this->module)
		{
			bool known = false;
			for (uint32_t i = 0; i < this->keyCount; i++)
			{
				known = known || !strcmp(this->keys[i], pair.key().c_str());
			}
			if (!known)
			{
				this->fail(LOCK_MODULE_VALUE, pair.key().c_str(), "is an unknown key for this module (check the spelling)");
			}
		}
		if (this->ok())
		{
			claimed = this->next;
		}
		return this->ok();
	}

  private:

	static constexpr uint32_t MAX_KEYS = 16;

	JsonObject		module;
	ConfigClaims	next;
	const char*		keys[MAX_KEYS] = {};
	uint32_t		keyCount = 0;
	lockReason_t	lockReason = LOCK_NONE;

	JsonVariant read(const char* key)
	{
		this->ignore(key);
		return this->module[key];
	}
	bool has(const char* key)						// "key": null counts as a (wrong) value
	{
		if (this->module.containsKey(key))
		{
			return true;
		}
		this->ignore(key);
		return false;
	}
	const char* text(const char* key)
	{
		const JsonVariant value = this->read(key);
		if (!value.is<const char*>())
		{
			this->fail(LOCK_MODULE_VALUE, key, value.isNull() ? "is missing" : "is not a text in quotation marks");
			return nullptr;
		}
		return value.as<const char*>();
	}
	void claim(uint32_t& used, uint32_t bit, const char* what)
	{
		if (!this->ok())
		{
			return;									// the value may be a placeholder
		}
		if (((used >> bit) & 1U) != 0U)
		{
			this->fail(LOCK_DUPLICATE, what, "is used twice, or reserved by the board");
		}
		used |= 1U << bit;
	}
};

#endif
