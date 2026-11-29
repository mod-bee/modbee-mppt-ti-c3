/*!
 * @file ModbeeMpptConfig.h
 *
 * @brief Configuration management for ModbeeMPPT using JSON storage
 *
 * Loads, validates, saves and applies every user setting. The JSON file on
 * LittleFS is the single source of truth: the web UI shows what is saved here,
 * and the charger registers are written from it.
 */

#ifndef MODBEE_MPPT_CONFIG_H
#define MODBEE_MPPT_CONFIG_H

#include "ModbeeMpptGlobal.h"
#include "ModbeeMpptAPI.h"
#include <ArduinoJson.h>
#include <LittleFS.h>

// Configuration file path
#define MODBEE_CONFIG_FILE "/config/mppt_config.json"

// Configuration structure for all user-adjustable parameters
struct ModbeeMpptConfigData {
  // Battery Configuration
  modbee_battery_type_t battery_type;
  uint8_t battery_cell_count;
  float charge_voltage;              // V   (VREG, 10 mV steps)
  float charge_current;              // A   (ICHG, 10 mA steps)
  float min_system_voltage;          // V   (VSYSMIN, 250 mV steps from 2.5 V)

  // Charging Control
  float termination_current;         // A   (ITERM, 40 mA steps)
  float recharge_threshold;          // V below VREG (VRECHG, 50 mV steps from 50 mV)
  float precharge_current;           // A   (IPRECHG, 40 mA steps)
  modbee_vbat_lowv_t precharge_voltage_threshold;

  // Input Limits & Protection
  float input_voltage_limit;         // V   (VINDPM, 100 mV steps)
  float input_current_limit;         // A   (IINDPM, 10 mA steps)
  float vac_ovp_threshold;           // V   (one of 7, 12, 18, 26)

  // Timer Configuration
  bool fast_charge_timer_enable;
  modbee_charge_timer_t fast_charge_timer;
  bool precharge_timer_enable;
  modbee_precharge_timer_t precharge_timer;
  modbee_topoff_timer_t topoff_timer;

  // MPPT Configuration
  modbee_voc_percent_t mppt_voc_percent;
  modbee_voc_delay_t mppt_voc_delay;
  modbee_voc_rate_t mppt_voc_rate;
  bool mppt_enable;

  // Power Management & Noise Control
  bool pfm_forward_enable;           // PFM in forward mode (better light-load efficiency, may be audible)
  bool ooa_forward_enable;           // Out-of-audio mode (keeps PFM above 25 kHz; only matters with PFM on)

  // Battery temperature sensing
  bool ntc_bypass;                   // JP2 bridged: R29 (10k) replaces the NTC, no temperature reading

  // Power save (ESP32 sleep cycle; the charger keeps running on its own)
  bool ps_enable;
  float ps_soc_threshold;            // %   below this: deep-sleep cycle, at or above: light-sleep cycle
  uint16_t ps_awake_s;               // s   awake time in the light-sleep cycle
  uint16_t ps_light_sleep_s;         // s   light-sleep time
  uint16_t ps_deep_sleep_min;        // min deep-sleep time
  uint16_t ps_deep_wake_s;           // s   awake time after each deep-sleep wake

  // Low-voltage cut-off through the ship FET (Q5); off by default
  bool cutoff_enable;
  float cutoff_cell_voltage;         // V per cell; pack cut-off = this x cell count

  // Loop Intervals (in milliseconds)
  unsigned long battery_check_interval;
  unsigned long soc_check_interval;
  unsigned long config_apply_interval; // periodic re-apply of the settings to the charger
};

class ModbeeMpptConfig {
public:
  ModbeeMpptConfig();

  // Configuration management
  bool begin();
  bool loadConfig();
  bool saveConfig();
  bool resetToDefaults();

  // Direct access to config data
  ModbeeMpptConfigData data;

  // Apply configuration to the charger. Returns false if any register write failed.
  bool applyToMPPT(class ModbeeMpptAPI& api);

  // Round every value to the charger's register step so the saved value is exactly
  // what the charger is programmed with (and what the UI reads back).
  void normalize();

  // Validation. On failure lastError() names the field and the allowed range.
  // strict = true for new values from the UI; false for a file already on the device
  // (skips cross-field checks that older firmware did not enforce).
  bool validateConfig(bool strict = true) const;
  const char* lastError() const { return _lastError; }

  // Debug and status
  void printConfig() const;
  String getConfigAsString() const;

  // JSON helpers (also used by the web server for the settings round trip)
  bool loadFromJson(const JsonDocument& doc);
  bool saveToJson(JsonDocument& doc) const;

private:
  bool _initialized;
  mutable const char* _lastError = "";
  mutable bool _strict = true;
  void repairLoaded();

  void setDefaults();
  bool ensureConfigDirectory();

  bool fail(const char* msg) const { _lastError = msg; return false; }
  bool validateBatteryConfig() const;
  bool validateChargingConfig() const;
  bool validateInputConfig() const;
  bool validateTimerConfig() const;
  bool validatePowerSaveConfig() const;
  bool validateIntervalConfig() const;
};

#endif // MODBEE_MPPT_CONFIG_H
