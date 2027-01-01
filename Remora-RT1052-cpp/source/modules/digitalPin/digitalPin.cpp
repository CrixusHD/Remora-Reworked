#include "digitalPin.h"
#include "../../config/moduleConfig.h"

/***********************************************************************
                MODULE CONFIGURATION AND CREATION FROM JSON     
************************************************************************/

lockReason_t createDigitalPin()
{
    const char* comment = module["Comment"];
    if (comment != nullptr)
    {
        printf("\n%s\n", comment);
    }

    ModuleConfig config(module);
    const char* pin = config.pin("Pin");
    const bool output = (config.choice("Mode", {"Input", "Output"}) == 1);
    const int dataBit = config.integer("Data Bit", 0, 31);
    const bool inv = (config.choiceOr("Invert", 0, {"False", "True"}) == 1);

    static const int modifiers[] = {OPENDRAIN, PULLUP, PULLDOWN, PULLNONE, NONE};
    const int mod = modifiers[config.choiceOr("Modifier", 4, {"Open Drain", "Pull Up", "Pull Down", "Pull None"})];

    config.claimPin(pin);
    if (output)
    {
        config.claimOutputBit(dataBit);
    }
    else
    {
        config.claimInputBit(dataBit);
    }
    if (!config.accept())
    {
        return config.reason();
    }

    ptrOutputs = &rxData.outputs;
    ptrInputs = &txData.inputs;

    printf("Make Digital %s at pin %s\n", output ? "Output" : "Input", pin);

    if (output)
    {
        Module* digitalPin = new DigitalPin(*ptrOutputs, 1, pin, dataBit, inv, mod);
        servoThread->registerModule(digitalPin);
    }
    else
    {
        Module* digitalPin = new DigitalPin(*ptrInputs, 0, pin, dataBit, inv, mod);
        servoThread->registerModule(digitalPin);
    }
    return LOCK_NONE;
}


/***********************************************************************
                METHOD DEFINITIONS
************************************************************************/

DigitalPin::DigitalPin(volatile uint32_t &ptrData, int mode, std::string portAndPin, int bitNumber, bool invert, int modifier) :
	ptrData(&ptrData),
	mode(mode),
	portAndPin(portAndPin),
	bitNumber(bitNumber),
    invert(invert),
	modifier(modifier)
{
	// Input 0x0, Output 0x1. An output starts with the level of bit 0, inverted = high, and not only in the servo thread (C-11)
	this->pin = new Pin(this->portAndPin, this->mode, this->invert);
	this->mask = 1U << this->bitNumber;
}

DigitalPin::~DigitalPin()
{
	if (this->pin)
	{
		delete this->pin;
		this->pin = nullptr;
	}
}


void DigitalPin::update()
{
	bool pinState;

	if (this->mode == 0)									// the pin is configured as an input
	{
		pinState = this->pin->get();
		if (this->invert)
		{
			pinState = !pinState;
		}

		// txData.inputs is shared with the base thread (encoder / QDC index bit): atomic bit update
		sharedBitsWrite(this->ptrData, (uint32_t)this->mask, pinState);
	}
	else												// the pin is configured as an output
	{
		// Safe state without the main loop (review H1): no valid command from LinuxCNC -> output bit 0
		// (the same level a zeroed rxData gives)
		const bool commsOk = (comms != nullptr) && comms->getStatus();
		pinState = commsOk && ((*(this->ptrData) & this->mask) != 0);		// get the value of the bit in the data source
		if (this->invert)
		{
			pinState = !pinState;
		}
		this->pin->set(pinState);			// simple conversion to boolean
	}
}

void DigitalPin::slowUpdate()
{
	return;
}
