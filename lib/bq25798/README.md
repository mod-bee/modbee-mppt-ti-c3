# BQ25798 Driver

Driver for the Texas Instruments [BQ25798](https://www.ti.com/product/BQ25798) I2C-controlled buck-boost battery charger, used by the ModBee MPPT charger firmware.

## Origin

This driver is derived from the [Adafruit BQ25798 Library](https://github.com/adafruit/Adafruit_bq25798), written by Limor Fried/Ladyada for Adafruit Industries and released under the BSD license (see the header of `BQ25798.cpp` / `BQ25798.h`).

Changes for this project:

- Class renamed from `Adafruit_BQ25798` to `BQ25798`.
- The Adafruit BusIO dependency is replaced with direct `TwoWire` or `ESP32_SoftWire` access, so the charger can sit on a software I2C bus (GPIO2/GPIO3 on the ModBee board).

## Usage

```cpp
#include <ESP32_SoftWire.h>
#include <BQ25798.h>

SoftWire i2c;
BQ25798 charger(&i2c);
```

In this project the driver is wrapped by `ModbeeMpptAPI` (`lib/ModbeeMPPT`), which is the interface application code should use.

The BQ25798 default 7-bit I2C address is `0x6B`.

## License

BSD license, as stated in the source file headers. The original copyright and license text must be kept in any redistribution.
