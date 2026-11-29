# Getting Started

Build and flash the firmware, wire the board in the right order, and set it up for your battery.

## You will need

- **Board.** A ModBee MPPT Charger.
- **USB-C data cable.** For flashing and the serial console.
- **Battery.** A 2S to 4S Li-ion, Li-Po or LiFePO4 pack, with a fuse close to the battery.
- **Solar panel and/or DC supply.**
  - PV input: a 12 V nominal panel with **Voc of 24 V or less** at the coldest expected temperature.
  - POWER input: 5 V to 24 V.
- **Battery thermistor (optional).** Boards ship with the **NTC BYPASS** jumper (JP2) bridged and no thermistor, so the charger does not check battery temperature. To use one, open JP2 and fit a 10 kΩ NTC (103AT type, B = 3435 K) taped to the battery on the TS terminal. Then untick **Battery temperature sensor: Not fitted** in the settings.
- **Software.** [Visual Studio Code](https://code.visualstudio.com/) with the [PlatformIO IDE](https://platformio.org/install/ide?install=vscode) extension, and Git.

## 1. Build and flash

```bash
git clone https://github.com/mod-bee/modbee-mppt-ti-c3.git
cd modbee-mppt-ti-c3
```

Open the folder in VS Code. PlatformIO picks up `platformio.ini` (environment `lolin_c3_mini`). All libraries are included in `lib/`, so no downloads are needed beyond the PlatformIO ESP32 platform.

With only USB connected, upload both the firmware and the web interface:

```bash
pio run -t upload     # firmware
pio run -t uploadfs   # web interface (LittleFS image from data/)
```

Without the filesystem upload, the charger still works, but the web interface has no pages to serve.

**Uploading the filesystem image erases the saved settings and statistics.** After an update, re-enter your battery settings before connecting a charging source.

If the board does not enter upload mode on its own, hold **BOOT**, press and release **RESET**, then release **BOOT**.

### Serial console

```bash
pio device monitor     # 115200 baud
```

The console uses the ESP32-C3 native USB. It prints a short status summary every 2 seconds. With power save on, the USB connection drops while the ESP32-C3 sleeps (from 5 minutes after start-up). Turn **Power save** off in the settings while debugging over USB. With only USB connected, the charger IC has no power, so the readings are not meaningful. That is expected.

## 2. Connect the hardware

Follow this order every time. The reasons are explained in [HARDWARE.md](./HARDWARE.md#connection-and-disconnection-order).

**Connect:**

1. **Battery** (BATT+ / GND-). Wait for the SYS status LED to light.
2. **PV and/or POWER input.**
3. **Load** (L+ / GND-).

**Disconnect** in reverse:

1. **Load.**
2. **PV and/or POWER input.**
3. **Battery** last.

**The firmware ships set for a 4S Li-Po pack (16.8 V, 1.0 A), the same as the charger's hardware power-on default.** For any other pack, configure it before connecting a charging source: connect the battery only, set it up in the web interface (step 4), and then connect the input.

## 3. Open the web interface

1. **Join the access point.** The board starts a Wi-Fi access point called **`ModbeeMPPT`**. It is an open network with no password.
2. **Open the dashboard.** Browse to **http://192.168.4.1/**. A captive DNS redirects other addresses there too.
3. **If the network does not appear, press the WIFI button.** The access point is not started at boot when the battery reads below 5 % or is not detected.
4. **The access point turns off 5 minutes after it starts, or after the last activity from an open page,** to save power. Press **WIFI** to turn it on for another 5 minutes. The button also wakes the board from sleep.

| Page | Address | Use |
|------|---------|-----|
| Overview | `/` | Live power flow (UPS power, PV power, power rail, load, battery), battery status and energy totals |
| Settings | `/settings` | Battery, charging, input/MPPT, timers, power save and low-voltage cut-off |
| Debug | `/debug` | Charger status registers and configuration readback |

The access point is open, and anyone in range can change the charger settings while it is on. Keep that in mind for public installations.

## 4. Configure the battery

On the **Settings** page, set the battery type, cell count, charge voltage and charge current, then **Save**.

![Settings page, basic view](../images/ui-settings.webp)

The page opens in a **Basic** view with only the settings most installations need. Tap **?** next to any setting for a plain-language explanation, and tick **Show advanced settings** for the rest. When you change the cell count, the page suggests a typical charge voltage and TI's default minimum system voltage. Press **Use** to accept them.

- **Saving.** Settings are written to `/config/mppt_config.json` and applied to the charger immediately. The status bar shows the device's reply. Values are rounded to the charger's register steps, for example 40 mA for the termination current, and the page then shows the rounded value.
- **Checking.** Under each field, *Saved* is the value stored on the device and *Charger* is the value read back from the charger. A difference is highlighted. The input voltage limit is expected to differ while MPPT is on.
- **Re-applying.** The firmware re-applies the full settings every 5 minutes, and at every boot.
- **Validation.** The firmware rejects values outside the charger's ranges, and a charge voltage that does not suit the selected cell count and chemistry. The message names the field. When that happens, nothing is saved and the previous settings stay in force.

Typical settings (always check your cell datasheet):

| Pack | Battery type | Cells | Charge voltage | Charge current |
|------|--------------|-------|----------------|----------------|
| 2S Li-ion / Li-Po | Li-Po | 2 | 8.4 V | up to 3 A |
| 3S Li-ion / Li-Po | Li-Po | 3 | 12.6 V | up to 3 A |
| 4S Li-ion / Li-Po (default) | Li-Po | 4 | 16.8 V | 1.0 A default |
| 2S LiFePO4 | LiFePO4 | 2 | 7.2-7.3 V | up to 3 A |
| 3S LiFePO4 | LiFePO4 | 3 | 10.8-10.95 V | up to 3 A |
| 4S LiFePO4 | LiFePO4 | 4 | 14.4-14.6 V | up to 3 A |

**Other settings:**

- **Charge current.** A common choice is 0.2C to 0.5C of the pack capacity, and no more than 3 A on this board.
- **MPPT.**
  - Leave **MPPT enabled** for solar.
  - **VOC %** sets the panel operating point as a fraction of its open-circuit voltage. The default is 87.5 %; most panels have their maximum power point at 70-90 % of Voc.
  - **VOC rate** sets how often the panel is sampled.
- **Factory reset.** **Reset to defaults** restores the 4S Li-Po defaults (16.8 V, 1.0 A, VSYSMIN 12 V) and applies them to the charger straight away. Disconnect any pack that is not 4S Li-ion first.

### Power save

![Advanced settings: power save, cut-off and system](../images/ui-settings-advanced.webp)

**Power save** is on by default. The charger keeps charging and powering the load the whole time. Only the ESP32-C3 controller sleeps:

- **Battery at or above the low-battery level (20 %):** awake 10 s, asleep 50 s.
- **Below it:** deep sleep for 10 minutes, then a 10 s check.
- **WIFI button:** wakes the board from either and turns the access point on for 5 minutes.

All the times and the level are adjustable under **Power save** (advanced settings). The battery % is estimated from voltage.

### Low-voltage cut-off

**Cut-off** is off by default. When it is on, the input is absent and the battery falls below the cut-off voltage per cell, the charger's ship FET disconnects the battery after a 10 s delay. **The whole board turns off, including the load output.** It turns back on when the panel or DC input produces voltage again, or when **QON** is held for about 1 s. Set the cut-off voltage from your battery datasheet.

## Charging behaviour

The BQ25798 runs a standard Li-ion charge cycle:

| CHG_STAT state | What happens |
|----------------|--------------|
| Trickle / Pre-charge | Deeply discharged pack: low current until the pre-charge threshold |
| Fast charge (CC) | Constant current at the charge-current setting |
| Taper (CV) | Constant voltage at the charge voltage; current falls |
| Top-off | Optional extra time after taper (top-off timer) |
| Termination done | Current fell below the termination threshold; charging stops |

Charging restarts when the battery falls by the recharge threshold (default 0.4 V) below the charge voltage. Li-ion chemistries have no float stage.

The green **CHG** LED is on while charging and blinks on a charger fault. The **SYS** RGB LED shows the firmware state: yellow while charging, green when done, blue when idle, red on a fault, blinking red when the controller cannot talk to the charger, and off while the controller sleeps.

## Troubleshooting

| Symptom | Check |
|---------|-------|
| No charging | Input above 3.6 V and below the VAC OVP setting; JP2 bridged, or an NTC fitted with JP2 open; battery voltage inside the configured cell-count range; fault bits on the Debug page |
| Panel connected but input reads 0 V | Polarity on PV+/GND-; panel Voc above 24 V triggers input over-voltage protection |
| Access point not visible | Press WIFI. It turns off after 5 minutes, and the button also wakes the board from sleep |
| Board and load dead at night, back in the morning | The low-voltage cut-off triggered (if enabled). Hold QON for about 1 s to restart it early |
| SYS LED blinking red | The ESP32-C3 cannot reach the charger over I2C. The charger keeps charging on its defaults; check the Debug page and the serial log |
| Web page blank or 404 | Filesystem not uploaded: run `pio run -t uploadfs` |
| Settings rejected | The status bar names the field and the allowed range |
| Serial readings are zero or meaningless | Normal with USB only: the charger IC is unpowered until a battery or input is connected |

See [HARDWARE.md](./HARDWARE.md) for the electrical details and [SOFTWARE.md](./SOFTWARE.md) for firmware internals.
