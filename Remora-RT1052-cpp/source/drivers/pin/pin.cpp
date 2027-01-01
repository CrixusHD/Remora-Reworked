#include "pin.h"
#include <cstdio>
#include <cerrno>
#include <string>


Pin::Pin(std::string portAndPin, int dir, bool level) :
    portAndPin(portAndPin),
    dir(dir)
{
    // Set direction
    if (this->dir == INPUT)
    {
    	this->config.direction = kGPIO_DigitalInput;
    	this->config.outputLogic = 1U;
    	this->config.interruptMode = kGPIO_NoIntmode;
    }
    else if (this->dir == OUTPUT)
    {
    	this->config.direction = kGPIO_DigitalOutput;
    	this->config.outputLogic = level ? 1U : 0U;
    	this->config.interruptMode = kGPIO_NoIntmode;
    }

    printf("Creating Pin @\n");

    uint8_t port = 0, pin = 0;
    if (!parse(this->portAndPin, port, pin))
    {
        // GPIOx stays nullptr: the pin is never touched (was: uninitialised GPIOx -> HardFault at boot)
        printf("  Invalid port and pin definition '%s'\n", this->portAndPin.c_str());
        this->port = 0;
        this->pin = 0;
        return;
    }
    this->port = port;
    this->pin = pin;

    printf("  port = GPIO%d\n", this->port);
    printf("  pin = %d\n", this->pin);

    static GPIO_Type* const gpio[] = {nullptr, GPIO1, GPIO2, GPIO3, GPIO4};
    this->GPIOx = gpio[this->port];

    GPIO_PinInit(this->GPIOx, this->pin, &this->config);
}


bool Pin::parse(const std::string& portAndPin, uint8_t& port, uint8_t& pin)
{
    const size_t len = portAndPin.length();

    // P<port>_<pin>, pin with 1 or 2 digits
    if ((len < 4) || (len > 5) || (portAndPin[0] != 'P') || (portAndPin[2] != '_') ||
        (portAndPin[1] < '1') || (portAndPin[1] > '4'))
    {
        return false;
    }

    uint32_t value = 0;
    for (size_t i = 3; i < len; i++)
    {
        if ((portAndPin[i] < '0') || (portAndPin[i] > '9'))
        {
            return false;
        }
        value = value * 10U + (uint32_t)(portAndPin[i] - '0');
    }

    // GPIO3 ends at pin 27 on this chip (GPIO_EMC_41): a missing input pin would look like "not triggered"
    if (value > ((portAndPin[1] == '3') ? 27U : 31U))
    {
        return false;
    }

    port = (uint8_t)(portAndPin[1] - '0');
    pin = (uint8_t)value;
    return true;
}


bool Pin::isValid(const char* portAndPin)
{
    uint8_t port, pin;
    return (portAndPin != nullptr) && parse(std::string(portAndPin), port, pin);
}

