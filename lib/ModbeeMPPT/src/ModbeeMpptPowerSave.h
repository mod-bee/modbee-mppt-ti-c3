#ifndef MODBEE_MPPT_POWERSAVE_H
#define MODBEE_MPPT_POWERSAVE_H

#include <Arduino.h>

// WIFI button: SW3 connects GPIO0 to +3.3V, R16 (10k) pulls it down -> active HIGH.
// GPIO0 is one of the ESP32-C3 GPIOs that can wake the chip from deep sleep.
#define WIFI_BUTTON_PIN 0
// WS2812B status LED (D3) data input
#define STATUS_LED_PIN 10

// Access point stays on this long after it starts or after the last client activity
#define WIFI_AP_TIMEOUT_MS (5UL * 60UL * 1000UL)

class ModbeeMPPT;

enum class ModbeeWakeReason : uint8_t {
  PowerOn,          // cold boot / reset
  DeepSleepTimer,   // scheduled deep-sleep wake: quick check, no AP
  Button,           // WIFI button pressed during deep sleep
  Other
};

/*!
 * Power save for the ESP32-C3. The BQ25798 charges and powers the load on its own,
 * so the ESP32 only needs to wake to read the charger, re-check settings and update stats.
 *
 *  - SOC >= threshold: awake for ps_awake_s, then light sleep for ps_light_sleep_s, repeat.
 *  - SOC <  threshold: deep sleep for ps_deep_sleep_min, wake for ps_deep_wake_s to check.
 *    Deep sleep restarts the chip; setup() sees the timer wake and skips the AP.
 *  - The WIFI button wakes the board from either sleep and starts the AP for 5 minutes.
 *    No sleep while the AP is on or a client is connected.
 *  - The charger ADC is switched off for every sleep and back on at wake.
 */
class ModbeeMpptPowerSave {
public:
  explicit ModbeeMpptPowerSave(ModbeeMPPT& mppt);

  void earlyInit();          // call first in setup(): wake cause, release sleep pin holds
  void begin();
  void loop();

  void configure(bool enable, float socThreshold, uint16_t awakeS, uint16_t lightSleepS,
                 uint16_t deepSleepMin, uint16_t deepWakeS);

  ModbeeWakeReason wakeReason() const { return _wakeReason; }
  bool isQuickWake() const { return _wakeReason == ModbeeWakeReason::DeepSleepTimer; }
  uint32_t deepSleepCount() const;
  const char* stateName() const;
  bool isEnabled() const { return _enabled; }
  // Status LED stays dark during the short deep-sleep check wakes
  bool ledsSuppressed() const { return _inDeepCycle && !_apActive; }

  // Access point control
  void startAccessPoint();
  void stopAccessPoint();
  bool isApActive() const { return _apActive; }
  void noteClientActivity() { _apLastActivity = millis(); }

  // Radio helpers
  void enableWiFi() { startAccessPoint(); }
  void disableWiFi();
  void disableBluetooth();

  // Sleep primitives
  void enterLightSleep(uint32_t ms);
  [[noreturn]] void enterDeepSleep(uint32_t ms);

private:
  ModbeeMPPT& _mppt;
  ModbeeWakeReason _wakeReason;

  bool _enabled;
  float _socThreshold;
  uint16_t _awakeS;
  uint16_t _lightSleepS;
  uint16_t _deepSleepMin;
  uint16_t _deepWakeS;

  bool _apActive;
  unsigned long _apLastActivity;
  unsigned long _awakeStart;
  bool _inDeepCycle;         // true after a deep-sleep timer wake until SOC recovers

  void handleWiFiButton();
  void ledOff();
};

#endif // MODBEE_MPPT_POWERSAVE_H
