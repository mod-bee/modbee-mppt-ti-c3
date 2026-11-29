# Software

Firmware architecture, start-up behaviour, configuration and the web interface protocol. For the method-by-method API see [API_REFERENCE.md](./API_REFERENCE.md).

## Layout

```
src/main.cpp                    Application: setup() and loop()
lib/ModbeeMPPT/src/
  ModbeeMPPT.h/.cpp             Top-level controller: start-up, periodic tasks, status LED
  ModbeeMpptAPI.h/.cpp          Validated, unit-based interface to the BQ25798
  ModbeeMpptConfig.h/.cpp       Settings: defaults, validation, JSON persistence on LittleFS
  ModbeeMpptWebServer.h/.cpp    Wi-Fi access point, captive DNS, HTTP and WebSocket server
  ModbeeMpptPowerSave.h/.cpp    Access point timeout, WIFI button, light and deep sleep cycle
  ModbeeMpptLog.h/.cpp          Energy and peak-power statistics persisted to LittleFS
  ModbeeMpptDebug.h/.cpp        Serial status and register dumps
  ModbeeMpptGlobal.h            Common includes
lib/bq25798/                    BQ25798 register driver (derived from the Adafruit library)
data/                           Web interface (LittleFS image)
```

Third-party libraries (vendored in `lib/`):

| Library | Version | License | Used for |
|---------|---------|---------|----------|
| [ESP32_SoftWire](https://github.com/qqqlab/ESP32_SoftWire) | 1.0.2 | MIT | Software I2C to the BQ25798 |
| [ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer) | 3.9.4 | LGPL-3.0 | HTTP and WebSocket server |
| [AsyncTCP](https://github.com/ESP32Async/AsyncTCP) | 3.4.5 | LGPL-3.0 | TCP for ESPAsyncWebServer |
| [ArduinoJson](https://arduinojson.org/) | 7.4.1 | MIT | Settings file and WebSocket messages |
| [FastLED](https://github.com/FastLED/FastLED) | 3.9.16 | MIT | WS2812B status LED |

## Application

```cpp
#include "ModbeeMpptGlobal.h"
#include "ModbeeMPPT.h"

ModbeeMPPT modbeeMPPT;

void setup() {
  Serial.begin(115200);
  modbeeMPPT.powerSave.earlyInit(); // why did we start: power-on, deep-sleep timer or WIFI button
  modbeeMPPT.initializeLEDs();
  modbeeMPPT.begin();          // I2C, charger, settings
  modbeeMPPT.initWebServer();  // HTTP/WebSocket server; starts the AP unless this is a deep-sleep check
}

void loop() {
  modbeeMPPT.loop();           // periodic tasks, LED, web server, power save
}
```

`src/main.cpp` also prints `printQuickStatus()` every 2 seconds. Swap in one of the other `print*()` functions listed there for more detail.

## Start-up sequence

`setup()` first reads the ESP32-C3 wake cause. A **power-on** (or reset) and a **WIFI button** wake from deep sleep both boot normally. A **deep-sleep timer wake** is a short battery check: it skips the 500 ms serial delay, leaves the access point off and keeps the status LED dark.

`ModbeeMPPT::begin()` then does the following, in order:

1. **Radios and CPU.** Turns Wi-Fi and Bluetooth off and runs the CPU at 80 MHz.
2. **Charger bus.** Starts software I2C on GPIO3 (SDA) and GPIO2 (SCL) to the BQ25798 at address 0x6B, and checks the part number in REG48 (PN = 011b). It retries five times, 20 ms apart, because the registers become accessible about 20 ms after the charger's own power-on reset. If the charger still does not answer, start-up continues so the web interface works. The status LED blinks red, and the firmware retries every minute.
3. **Settings.** Mounts LittleFS and loads `/config/mppt_config.json` (see [Settings file](#settings-file)).
4. **Fixed charger settings** (`applyCriticalSettings()`):
   - ADC on: continuous, 15-bit
   - **BQ25798 I2C watchdog disabled**, so the charger keeps the host settings if the ESP32-C3 resets, stalls or sleeps
   - HIZ off, backup mode off
   - 1.5 MHz switching
   - input current optimiser (ICO) off, so it does not interfere with MPPT
   - battery discharge current sensing on
5. **Saved settings.** Writes them to the charger: cell count, charge voltage and current, minimum system voltage, termination, recharge and pre-charge, input limits, VAC OVP, safety timers, MPPT and PFM/OOA. Cell count is written first: changing CELL makes the charger reload its VREG, ICHG and VSYSMIN defaults (datasheet 7.3.2).
6. **Battery check.** Reads the battery voltage and estimates state of charge.
7. **Charging enabled.** This happens in all cases, including every deep-sleep wake, so the board recovers and charges unattended after any power loss. If the battery reads missing or below 5 %, the board starts in *low-power boot* mode with the access point off. The WIFI button still turns it on.
8. **Statistics and power saving.** Loads the saved energy statistics and starts the power-save manager.

Note that until step 5 runs, the BQ25798 operates on its own power-on defaults, which the PROG resistor selects. See [HARDWARE.md](./HARDWARE.md#connection-and-disconnection-order) for why the battery should be connected first.

The BQ25798 stays powered while the ESP32-C3 sleeps, so its registers (including the disabled watchdog) are kept through light and deep sleep. They only return to the PROG defaults on a charger power-on reset, and that also restarts the ESP32-C3, which then applies the settings again.

## Runtime

| Task | Interval |
|------|----------|
| Read the charger (one snapshot of every ADC and status register), update statistics, check the cut-off | 1 s |
| Status LED update | 1 s |
| WebSocket data push (when a client is connected) | 1 s |
| Battery presence check | 30 s (`intervals.battery_check`) |
| State-of-charge check | 60 s (`intervals.soc_check`) |
| Re-apply fixed charger settings | 60 s |
| Re-apply all saved settings | 5 min (`intervals.config_apply`) |
| Save energy statistics | 5 min, and before every deep sleep |

Interval changes made in the web interface take effect immediately.

Re-applying settings only writes registers whose value differs: the driver reads each register and skips the write when nothing would change.

### Measurements

- **One snapshot per second.** Every value on the overview page, the statistics and the power-save and cut-off decisions come from the same set of readings.
- **Input current per input.** VAC1 (DC input, J2) and VAC2 (PV input, J3) each reach VBUS through their own ACFET-RBFET pair, and only one pair can be on at a time. The active input is the one whose `EN_ACDRV1`/`EN_ACDRV2` bit (REG13) is set, and it is shown with the IBUS current. The other input shows 0 A.
- **System (load) current is an estimate.** The BQ25798 has no ISYS ADC. The firmware uses `(VBUS x IBUS - VBAT x IBAT) / VSYS`, so converter losses are counted as load. The web interface marks it as estimated.
- **Battery temperature.** TS sits on a divider: R27 5.1 kΩ from REGN, R28 30 kΩ to GND, and the NTC on J11 to GND. JP2 bridges R29 (10 kΩ) in place of the NTC. With `temperature.ntc_bypass` set (JP2 bridged, the shipping default) no temperature is reported. Otherwise the NTC resistance is solved from TS % of REGN (0.0977 % per LSB, REG3F) and converted with a 10 kΩ, B = 3435 K thermistor model (assumed 103AT type; change `MODBEE_NTC_R25`/`MODBEE_NTC_BETA` in `ModbeeMpptAPI.h` for another part).
- **Energy and charge totals** integrate the 1 s snapshot (power x time) in 64-bit doubles. Earlier firmware used 32-bit floats, which lose precision as the total grows: at a steady 2 W, a float total stops increasing at 16 384 Wh. Earlier firmware also counted IBUS on both inputs at once. After a light sleep, the first sample is integrated over the sleep time (capped at 120 s). Nothing is counted during deep sleep. Totals are saved every 5 minutes and before deep sleep.
- **Peaks** only rise when two consecutive 1 s samples both exceed the old peak, so a single ADC glitch cannot set a permanent peak.
- **Conversion efficiency** cannot be measured on this board (no load-current sensor), so it is reported as n/a.
- **State of charge** is estimated from battery voltage over the chemistry's per-cell range. It is a rough guide, especially while charging, because the terminal voltage is raised by the charge current.

### Power saving

The BQ25798 charges and powers the load on its own, so the ESP32-C3 only needs to wake to read the charger, re-check the settings and update the statistics. Settings are in the `power_save` section and on the settings page.

- **Access point.** Starts at power-on (except in low-power boot and on deep-sleep check wakes). It turns off 5 minutes after it starts or after the last activity from a connected client. There is no sleep while it is on. The WIFI button (SW3 on GPIO0, active high) turns it on again for 5 minutes from any state, including light and deep sleep.
- **Battery at or above the threshold** (`soc_threshold`, default 20 %): awake for `awake_s` (10 s), then light sleep for `light_sleep_s` (50 s), repeated. RAM and timers survive light sleep.
- **Battery below the threshold:** deep sleep for `deep_sleep_min` (10 min), then wake for `deep_wake_s` (10 s) to check. Deep sleep restarts the ESP32-C3; the statistics are saved first. If the battery has recovered at the end of the check, the board moves to the light-sleep cycle.
- **Charger ADC.** Switched off (`ADC_EN = 0`, discharge current sensing off) for every sleep. On wake the firmware runs one one-shot conversion and waits for `ADC_DONE_STAT` before using any reading, then returns to continuous mode. The datasheet gives 17 µA battery quiescent current with the ADC off and 540 µA with it on (VBAT = 8 V, battery only).
- **Status LED.** Turned off before sleeping and held low through deep sleep. It stays dark during deep-sleep checks.
- **CPU.** 80 MHz, 160 MHz while the access point is on.
- **USB serial** disconnects while the chip sleeps. Turn power save off while debugging over USB.
- With power save off, the board stays awake with the ADC running, and only the access point timeout applies.

The standby current figures still need measuring on hardware. The RS485 transceiver and the WS2812B LED have no firmware-controlled power switch, so they draw current in every mode.

### Low-voltage cut-off (optional, off by default)

With `cutoff.enable` set, the firmware watches for no input (VBUS, VAC1 and VAC2 present bits all clear) and a battery below `cell_voltage x cell_count`. After 5 consecutive one-second readings it:

1. saves the statistics,
2. sets `SFET_PRESENT` (REG14 bit 7; without it `SDRV_CTRL` stays locked at 00),
3. keeps the 10 s `SDRV_DLY` delay, and
4. writes `SDRV_CTRL = 10` (ship mode).

The ship FET Q5 then disconnects the battery and **the whole board turns off, including the load and the ESP32-C3**. This is not a load-only disconnect. The charger leaves ship mode when an adapter is plugged in, when QON (SW4) is held low for `tSM_EXIT` (1 s by default), or on a register reset (datasheet 7.3.12.2). If an input appears during the 10 s delay, the charger clears the request and the firmware carries on.

To confirm on hardware: that a solar panel on VAC2 (through the ACFETs) wakes the charger from ship mode, and the battery current in ship mode.

### Status LED (WS2812B)

| Colour | Meaning |
|--------|---------|
| Orange | Starting up |
| Red | A BQ25798 fault or regulation flag is set |
| Red, blinking | The BQ25798 is not responding on I2C |
| Yellow | Charging |
| Green | Charge complete (termination done) |
| Blue | Not charging |
| Off | Sleeping, or a deep-sleep battery check |

## Settings file

Settings are stored as JSON in `/config/mppt_config.json` on LittleFS. The file is written to a temporary file first and then renamed, so a reset during a save cannot leave a half-written file. Default contents:

```json
{
  "version": 2,
  "battery":     { "type": 1, "cell_count": 4, "charge_voltage": 16.8, "charge_current": 1.0, "min_system_voltage": 12.0 },
  "charging":    { "termination_current": 0.12, "recharge_threshold": 0.4, "precharge_current": 0.2, "precharge_voltage_threshold": 3 },
  "input":       { "voltage_limit": 22.0, "current_limit": 3.0, "vac_ovp_threshold": 26.0 },
  "timers":      { "fast_charge_enable": true, "fast_charge_timer": 2, "precharge_enable": true, "precharge_timer": 0, "topoff_timer": 1 },
  "mppt":        { "voc_percent": 5, "voc_delay": 1, "voc_rate": 0, "enable": true },
  "power":       { "pfm_forward_enable": false, "ooa_forward_enable": true },
  "temperature": { "ntc_bypass": true },
  "power_save":  { "enable": true, "soc_threshold": 20, "awake_s": 10, "light_sleep_s": 50, "deep_sleep_min": 10, "deep_wake_s": 10 },
  "cutoff":      { "enable": false, "cell_voltage": 3.0 },
  "intervals":   { "battery_check": 30000, "soc_check": 60000, "config_apply": 300000 }
}
```

Missing keys take their default, so a file written by older firmware still loads, and the new sections take their defaults.

Enumerated fields:

| Field | Values |
|-------|--------|
| `battery.type` | 0 LiFePO4, 1 Li-Po / Li-ion, 2 lead-acid, 3 custom |
| `charging.precharge_voltage_threshold` | 0 = 15 %, 1 = 62.2 %, 2 = 66.7 %, 3 = 71.4 % of VREG |
| `input.vac_ovp_threshold` | 7, 12, 18 or 26 (V) |
| `timers.fast_charge_timer` | 0 = 5 h, 1 = 8 h, 2 = 12 h, 3 = 24 h |
| `timers.precharge_timer` | 0 = 2 h, 1 = 0.5 h |
| `timers.topoff_timer` | 0 = off, 1 = 15 min, 2 = 30 min, 3 = 45 min |
| `mppt.voc_percent` | 0-7 = 56.25, 62.5, 68.75, 75, 81.25, 87.5, 93.75, 100 % of VOC |
| `mppt.voc_delay` | 0 = 50 ms, 1 = 300 ms, 2 = 2 s, 3 = 5 s |
| `mppt.voc_rate` | 0 = 30 s, 1 = 2 min, 2 = 10 min, 3 = 30 min |

`input.voltage_limit` is the VINDPM setting. While MPPT is enabled, the BQ25798 overwrites VINDPM after each VOC measurement.

`power.pfm_forward_enable` and `power.ooa_forward_enable` map to the inverted `PFM_FWD_DIS` and `DIS_FWD_OOA` bits. Earlier firmware wrote them without inverting, so boards with the default settings actually ran with PFM on and OOA off. From this version the charger does what the settings say.

### Rounding to register steps

Before validation, values are rounded to the nearest charger register step, so the saved value is exactly what the charger is programmed with and what the settings page reads back:

| Setting | Step |
|---------|------|
| Charge voltage (VREG) | 10 mV |
| Charge current (ICHG), input current (IINDPM) | 10 mA |
| Minimum system voltage (VSYSMIN) | 250 mV from 2.5 V |
| Termination (ITERM), precharge (IPRECHG) current | 40 mA |
| Recharge offset (VRECHG) | 50 mV from 50 mV |
| Input voltage limit (VINDPM) | 100 mV |

The driver rounds to the nearest step as well. Earlier versions truncated, so float error could program one step low, for example 16.79 V instead of 16.80 V.

### Validation

`ModbeeMpptConfig::validateConfig()` checks every value before it is saved or applied. On failure, `lastError()` names the field and the allowed range, and the web interface shows that message. Ranges follow the BQ25798 register tables. For the battery, the charge voltage must:

- fall within the BQ25798 window for the cell count: 1S 3.0-4.99 V, 2S 5.0-9.99 V, 3S 10.0-13.99 V, 4S 14.0-18.8 V (the charger ignores VREG writes outside it);
- not exceed 3.65 V/cell for LiFePO4 or 4.35 V/cell for Li-Po.

New values from the web interface must also have the minimum system voltage below the charge voltage, and (with the cut-off on) the cut-off pack voltage below the charge voltage.

A save that fails validation is rejected, and the previous settings stay in force. A file already on the device is first brought into range the way older firmware clamped values on write (VAC OVP rounded up to the next threshold, VSYSMIN limited to 2.5-16 V), so a firmware update does not throw away a working configuration. A file that still fails is replaced by the defaults.

Settings can also be changed in code:

```cpp
modbeeMPPT.config.data.charge_current = 2.0f;   // A
modbeeMPPT.config.normalize();
if (modbeeMPPT.config.validateConfig() && modbeeMPPT.config.saveConfig()) {
  modbeeMPPT.config.applyToMPPT(modbeeMPPT.api);
  modbeeMPPT.applyRuntimeConfig();
}
```

## Web server

| Item | Value |
|------|-------|
| Wi-Fi mode | Access point only |
| SSID / password | `ModbeeMPPT` / none (open) |
| Address | 192.168.4.1, with captive DNS for all names |
| HTTP | `GET /` → `index.html`, `GET /settings` → `settings.html`, `GET /debug` → `debug.html`; other LittleFS files served statically; unknown paths redirect to `/` |
| WebSocket | `ws://192.168.4.1/ws`, JSON text messages |

To change the SSID or add a password, edit `WIFI_SSID` and `WIFI_PASSWORD` in `lib/ModbeeMPPT/src/ModbeeMpptWebServer.h`. A WPA2 password must be at least 8 characters.

### WebSocket protocol

WebSocket messages arrive on the AsyncTCP task. They are queued (up to 8) and handled from the main loop, so charger I2C and flash writes never run on two tasks at once. On connect, the device sends a `data` message and a `settings` message.

Client to device, `{"command": "<name>", ...}`:

| Command | Extra fields | Reply `type` |
|---------|-------------|--------------|
| `getSystemData` | | `data` |
| `getSettings` | | `settings` |
| `getDebugData` | | `debug` |
| `saveSettings` | `settings`: object with any of the keys below | `status`, then `settings` to every client |
| `resetDefaults` (alias `resetSettings`) | | `status`, then `settings` to every client |
| `resetStat` | `domain`: `vin1`, `vin2`, `vbus`, `vbat` or `vsys` | `data` |
| `resetBatteryAmpStats` | | `data` |
| `resetBatteryDischargePowerStats` | | `data` |

`saveSettings` keys. A key that is left out keeps its saved value:

- **Battery:** `batteryType`, `cellCount`, `chargeVoltage` (V), `chargeCurrent` (A), `systemVoltage` (V)
- **Charging:** `termCurrent` (A), `rechargeThreshold` (V), `prechargeCurrent` (A), `prechargeVoltageThreshold`
- **Input:** `inputVoltage` (V), `inputCurrent` (A), `vacOvp` (V)
- **Timers:** `chargeTimerEnable`, `chargeTimer`, `prechargeTimerEnable`, `prechargeTimer`, `topoffTimer`
- **MPPT:** `mpptEnable`, `vocPercent`, `vocDelay`, `vocRate`
- **Power:** `pfmForwardEnable`, `ooaForwardEnable`
- **Temperature:** `ntcBypass`
- **Power save:** `psEnable`, `psSocThreshold` (%), `psAwakeS` (s), `psLightSleepS` (s), `psDeepSleepMin` (min), `psDeepWakeS` (s)
- **Cut-off:** `cutoffEnable`, `cutoffCellVoltage` (V per cell)
- **Intervals:** `batteryCheckInterval`, `socCheckInterval`, `configApplyInterval` (ms)

A save goes through these steps:

1. Parse. A wrong type or out-of-range value rejects the whole save.
2. Round to register steps.
3. Validate.
4. Write the file.
5. Apply to the charger and the running modules.
6. Reply with `{"type": "status", "success": true|false, "message": "..."}`. When `success` is false, nothing was saved and the message says why. When the file was saved but the charger did not answer on I2C, `success` is true and the message says so. The settings are then applied once the charger responds.

`settings` messages carry two objects:

- `settings`: the saved values.
- `live`: the same keys read back from the charger registers (where a register exists), with `liveOk` false if that read failed.

The settings page shows both and highlights any difference. `inputVoltage` is expected to differ while MPPT is on.

`data` messages are pushed to all clients every second. They contain voltage, current and power for VAC1, VAC2, VBUS, the battery and the system rail. They also carry:

- **Charge:** state of charge, charge state, `isCharging`, `inputPresent`
- **Status:** fault flag, battery temperature (`null` when unavailable), `ntcBypass`, `tsPercent` and die temperature
- **Statistics:** energy totals and peak values
- **Estimates:** `vsysIsEstimate: true`
- **`device`:** `chargerOnline`, `i2cErrors`, `powerSave` (state text), `deepSleeps`, `cutoffPending`, `uptimeS`, `dataAgeMs`

The exact key list is in `ModbeeMpptWebServer::getSystemData()`.

### Web pages

The overview labels the power-flow nodes UPS Power (VIN1/VAC1), PV Power (VIN2/VAC2), Power Rail (VBUS), Load (VSYS) and Battery (VBAT). On screens narrower than 600 px the diagram switches to a portrait layout. Energy totals of 1000 Wh or more are shown in kWh.

The pages are plain HTML served from LittleFS, with no CDNs or external fonts. All three pages share `style.css` (look and layout) and `common.js` (the **?** help buttons). Page-specific styles and scripts stay inline. The pages reconnect on their own after the access point turns off and on. Every overview and debug section and every setting has a **?** explanation.

The settings page has a **Basic** view: battery type, cell count, charge voltage and current, temperature sensor, input current limit, power save and cut-off. A **Show advanced settings** switch shows the rest. Every field has a **?** button with a plain-language explanation. Fields with unsaved changes or errors stay visible in the Basic view.

![Debug page](../images/ui-debug.webp)

## Serial diagnostics

| Function | Output |
|----------|--------|
| `printQuickStatus()` | Essential status |
| `printStatus()` | Full status |
| `printPowerMeasurements()` | Input, battery and system power |
| `printConfiguration()` | Current charger settings |
| `printFaults()` | Fault status |
| `printRegisterDebug()` | Decoded BQ25798 status registers |
| `printComprehensiveBatteryStatus()` | Battery voltage and SOC detail |

## Build

```bash
pio run                  # build
pio run -t upload        # flash firmware
pio run -t uploadfs      # flash web interface
pio device monitor       # serial console, 115200 baud
```

The `lolin_c3_mini` board definition matches the ESP32-C3FH4 on this board (4 MB flash, native USB). The firmware uses about 93 % of the default 1.25 MB application partition.

## Firmware status

| Feature | Status |
|---------|--------|
| BQ25798 charging, MPPT, dual input, telemetry | Implemented |
| Web dashboard, settings, debug pages | Implemented |
| Settings persistence, energy statistics | Implemented |
| WIFI button, access point timeout, light and deep sleep cycle | Implemented (current draw not yet measured) |
| Low-voltage cut-off via the ship FET | Implemented, off by default (not yet tested on hardware) |
| Modbus RTU over RS485 | Planned (hardware fitted) |
| I2C target (slave) telemetry on the Grove port | Planned (hardware fitted) |
| Long-press WIFI button factory reset | Planned |
| Bluetooth LE | Not implemented (radio is turned off) |
