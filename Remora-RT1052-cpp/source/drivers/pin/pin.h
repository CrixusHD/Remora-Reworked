#ifndef PIN_H
#define PIN_H

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>

#include "MIMXRT1052.h"
#include "fsl_gpio.h"

#define INPUT 0x0
#define OUTPUT 0x1

#define NONE        0b000
#define OPENDRAIN   0b001
#define PULLUP      0b010
#define PULLDOWN    0b011
#define PULLNONE    0b100

class Pin
{
    private:

        std::string         portAndPin;
        uint8_t             dir;
        uint8_t             port;
        uint16_t            pin;
        gpio_pin_config_t   config;
        GPIO_Type *			GPIOx = nullptr;	// nullptr: invalid pin definition, get() / set() do nothing

    public:

        // level: level of an output from the first moment on (GPIO_PinInit() writes it before it switches to output)
        Pin(std::string, int, bool level = false);

        // "Px_y" / "Px_yy" with x = 1..4 (GPIO1..GPIO4) and y = 0..31; nothing else is accepted (review M2)
        static bool parse(const std::string& portAndPin, uint8_t& port, uint8_t& pin);
        static bool isValid(const char* portAndPin);

        bool valid() const { return this->GPIOx != nullptr; }
        uint8_t portNumber() const { return this->port; }
        uint8_t pinNumber() const { return (uint8_t)this->pin; }

        inline bool get()
        {
            if (this->GPIOx == nullptr) return false;
            return GPIO_PinRead(this->GPIOx, this->pin);
        }

        inline void set(bool value)
        {
            if (this->GPIOx == nullptr) return;
        	GPIO_PinWrite(this->GPIOx, this->pin, value);
        }
};

#endif
