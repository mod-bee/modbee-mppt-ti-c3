/*!
 * @file ModbeeMpptConfig.cpp
 *
 * @brief Implementation of ModbeeMPPT configuration management
 */

#include "ModbeeMpptConfig.h"

ModbeeMpptConfig::ModbeeMpptConfig() : _initialized(false) {
  setDefaults();
}

bool ModbeeMpptConfig::begin() {
  if (!LittleFS.begin()) {
    Serial.println("Failed to initialize LittleFS");
    return false;
  }

  if (!ensureConfigDirectory()) {
    Serial.println("Failed to create config directory");
    return false;
  }

  _initialized = true;

  // Try to load existing config, use defaults if not found
  if (!loadConfig()) {
    Serial.println("No valid config found, using defaults");
    return saveConfig(); // Save defaults
  }

  return true;
}

bool ModbeeMpptConfig::loadConfig() {
  if (!_initialized) return false;

  if (!LittleFS.exists(MODBEE_CONFIG_FILE)) {
    Serial.println("Config file does not exist");
    return false;
  }

  File file = LittleFS.open(MODBEE_CONFIG_FILE, "r");
  if (!file) {
    Serial.println("Failed to open config file for reading");
    return false;
  }

  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, file);
  file.close();

  if (error) {
    Serial.printf("Failed to parse config JSON: %s\n", error.c_str());
    setDefaults();
    return false;
  }

  loadFromJson(doc);
  normalize();
  repairLoaded();
  if (validateConfig(false)) {
    Serial.println("Configuration loaded successfully");
    return true;
  }
  Serial.printf("Invalid configuration loaded (%s), reverting to defaults\n", _lastError);
  setDefaults();
  return false;
}

bool ModbeeMpptConfig::saveConfig() {
  if (!_initialized) return fail("Filesystem not initialised");

  if (!validateConfig()) {
    Serial.printf("Cannot save invalid configuration: %s\n", _lastError);
    return false;
  }

  JsonDocument doc;
  saveToJson(doc);

  // Write to a temporary file first, then swap it in, so a reset or power loss
  // during the write cannot leave a truncated config behind.
  const char* tmpPath = MODBEE_CONFIG_FILE ".tmp";
  File file = LittleFS.open(tmpPath, "w");
  if (!file) {
    return fail("Failed to open config file for writing");
  }
  size_t bytesWritten = serializeJsonPretty(doc, file);
  file.close();
  if (bytesWritten == 0) {
    LittleFS.remove(tmpPath);
    return fail("Failed to write config file");
  }
  LittleFS.remove(MODBEE_CONFIG_FILE);
  if (!LittleFS.rename(tmpPath, MODBEE_CONFIG_FILE)) {
    return fail("Failed to replace config file");
  }

  Serial.printf("Configuration saved (%u bytes)\n", (unsigned)bytesWritten);
  return true;
}

bool ModbeeMpptConfig::resetToDefaults() {
  setDefaults();
  return saveConfig();
}

bool ModbeeMpptConfig::applyToMPPT(ModbeeMpptAPI& api) {
  if (!validateConfig(false)) return false;
  bool ok = true;

  // Battery configuration. CELL goes first: changing CELL makes the charger reload its
  // VREG/ICHG/VSYSMIN defaults (datasheet 7.3.2), so those are written after it.
  ok &= api.setBatteryType(data.battery_type, data.battery_cell_count);
  ok &= api.setChargeVoltage(data.charge_voltage);
  ok &= api.setChargeCurrent(data.charge_current);
  ok &= api.setMinSystemVoltage(data.min_system_voltage);

  // Charging control
  ok &= api.setTerminationCurrent(data.termination_current);
  ok &= api.setRechargeThreshold(data.recharge_threshold);
  ok &= api.setPrechargeCurrent(data.precharge_current);
  ok &= api.setPrechargeVoltageThreshold(data.precharge_voltage_threshold);

  // Input limits & protection
  ok &= api.setInputVoltageLimit(data.input_voltage_limit);
  ok &= api.setInputCurrentLimit(data.input_current_limit);
  ok &= api.setVACOVP(data.vac_ovp_threshold);

  // Timer configuration
  ok &= api.setFastChargeTimerEnable(data.fast_charge_timer_enable);
  ok &= api.setFastChargeTimer(data.fast_charge_timer);
  ok &= api.setPrechargeTimerEnable(data.precharge_timer_enable);
  ok &= api.setPrechargeTimer(data.precharge_timer);
  ok &= api.setTopOffTimer(data.topoff_timer);

  // MPPT configuration
  ok &= api.setMPPTVOCPercent(data.mppt_voc_percent);
  ok &= api.setMPPTVOCDelay(data.mppt_voc_delay);
  ok &= api.setMPPTVOCRate(data.mppt_voc_rate);
  ok &= api.setMPPTEnable(data.mppt_enable);

  // Power Management & Noise Control
  ok &= api.setForwardPFM(data.pfm_forward_enable);
  ok &= api.setForwardOOA(data.ooa_forward_enable);

  // Not a charger register, but the API needs it to convert TS readings
  api.setNtcBypass(data.ntc_bypass);

  if (!ok) {
    _lastError = "One or more charger register writes failed (I2C)";
    Serial.println("WARNING: configuration only partly applied (I2C error)");
  }
  return ok;
}

void ModbeeMpptConfig::setDefaults() {
  // Battery Configuration - Default 4S Li-Ion, matching the BQ25798 PROG power-on default (18 kOhm)
  data.battery_type = MODBEE_BATTERY_LIPO;
  data.battery_cell_count = 4;
  data.charge_voltage = 16.8f;
  data.charge_current = 1.0f;
  data.min_system_voltage = 12.0f;  // BQ25798 4S default VSYSMIN

  // Charging Control
  data.termination_current = 0.12f;  // 120 mA (ITERM step is 40 mA)
  data.recharge_threshold = 0.4f;    // 400 mV for better hysteresis
  data.precharge_current = 0.2f;     // 200 mA (IPRECHG step is 40 mA; stored as 0.20)
  data.precharge_voltage_threshold = MODBEE_VBAT_LOWV_71_4_PERCENT;

  // Input Limits & Protection
  data.input_voltage_limit = 22.0f;
  data.input_current_limit = 3.0f;
  data.vac_ovp_threshold = 26.0f;

  // Timer Configuration
  data.fast_charge_timer_enable = true;
  data.fast_charge_timer = MODBEE_TIMER_12HR;
  data.precharge_timer_enable = true;
  data.precharge_timer = MODBEE_PRECHARGE_TIMER_2HR;
  data.topoff_timer = MODBEE_TOPOFF_TIMER_15MIN;

  // MPPT Configuration
  data.mppt_voc_percent = MODBEE_VOC_PERCENT_87_5;
  data.mppt_voc_delay = MODBEE_VOC_DELAY_300MS;
  data.mppt_voc_rate = MODBEE_VOC_RATE_30S;
  data.mppt_enable = true;

  // Power Management & Noise Control
  data.pfm_forward_enable = false;   // PFM off: quiet operation
  data.ooa_forward_enable = true;    // OOA on (only takes effect when PFM is on)

  // Battery temperature sensing: boards ship with JP2 bridged (no NTC)
  data.ntc_bypass = true;

  // Power save
  data.ps_enable = true;
  data.ps_soc_threshold = 20.0f;
  data.ps_awake_s = 10;
  data.ps_light_sleep_s = 50;
  data.ps_deep_sleep_min = 10;
  data.ps_deep_wake_s = 10;

  // Low-voltage cut-off (off by default)
  data.cutoff_enable = false;
  data.cutoff_cell_voltage = 3.0f;

  // Loop Intervals (in milliseconds)
  data.battery_check_interval = 30000;  // 30 seconds
  data.soc_check_interval = 60000;      // 60 seconds
  data.config_apply_interval = 300000;  // 5 minutes
}

bool ModbeeMpptConfig::loadFromJson(const JsonDocument& doc) {
  // Start from the defaults and only override keys that are present, so a file written
  // by an older firmware (missing newer keys) still loads with sensible values and the
  // defaults live in exactly one place (setDefaults()).
  setDefaults();
  JsonVariantConst b = doc["battery"];
  data.battery_type = static_cast<modbee_battery_type_t>(b["type"] | (int)data.battery_type);
  data.battery_cell_count = b["cell_count"] | data.battery_cell_count;
  data.charge_voltage = b["charge_voltage"] | data.charge_voltage;
  data.charge_current = b["charge_current"] | data.charge_current;
  data.min_system_voltage = b["min_system_voltage"] | data.min_system_voltage;

  JsonVariantConst c = doc["charging"];
  data.termination_current = c["termination_current"] | data.termination_current;
  data.recharge_threshold = c["recharge_threshold"] | data.recharge_threshold;
  data.precharge_current = c["precharge_current"] | data.precharge_current;
  data.precharge_voltage_threshold = static_cast<modbee_vbat_lowv_t>(c["precharge_voltage_threshold"] | (int)data.precharge_voltage_threshold);

  JsonVariantConst in = doc["input"];
  data.input_voltage_limit = in["voltage_limit"] | data.input_voltage_limit;
  data.input_current_limit = in["current_limit"] | data.input_current_limit;
  data.vac_ovp_threshold = in["vac_ovp_threshold"] | data.vac_ovp_threshold;

  JsonVariantConst t = doc["timers"];
  data.fast_charge_timer_enable = t["fast_charge_enable"] | data.fast_charge_timer_enable;
  data.fast_charge_timer = static_cast<modbee_charge_timer_t>(t["fast_charge_timer"] | (int)data.fast_charge_timer);
  data.precharge_timer_enable = t["precharge_enable"] | data.precharge_timer_enable;
  data.precharge_timer = static_cast<modbee_precharge_timer_t>(t["precharge_timer"] | (int)data.precharge_timer);
  data.topoff_timer = static_cast<modbee_topoff_timer_t>(t["topoff_timer"] | (int)data.topoff_timer);

  JsonVariantConst m = doc["mppt"];
  data.mppt_voc_percent = static_cast<modbee_voc_percent_t>(m["voc_percent"] | (int)data.mppt_voc_percent);
  data.mppt_voc_delay = static_cast<modbee_voc_delay_t>(m["voc_delay"] | (int)data.mppt_voc_delay);
  data.mppt_voc_rate = static_cast<modbee_voc_rate_t>(m["voc_rate"] | (int)data.mppt_voc_rate);
  data.mppt_enable = m["enable"] | data.mppt_enable;

  JsonVariantConst p = doc["power"];
  data.pfm_forward_enable = p["pfm_forward_enable"] | data.pfm_forward_enable;
  data.ooa_forward_enable = p["ooa_forward_enable"] | data.ooa_forward_enable;

  data.ntc_bypass = doc["temperature"]["ntc_bypass"] | data.ntc_bypass;

  JsonVariantConst ps = doc["power_save"];
  data.ps_enable = ps["enable"] | data.ps_enable;
  data.ps_soc_threshold = ps["soc_threshold"] | data.ps_soc_threshold;
  data.ps_awake_s = ps["awake_s"] | data.ps_awake_s;
  data.ps_light_sleep_s = ps["light_sleep_s"] | data.ps_light_sleep_s;
  data.ps_deep_sleep_min = ps["deep_sleep_min"] | data.ps_deep_sleep_min;
  data.ps_deep_wake_s = ps["deep_wake_s"] | data.ps_deep_wake_s;

  JsonVariantConst co = doc["cutoff"];
  data.cutoff_enable = co["enable"] | data.cutoff_enable;
  data.cutoff_cell_voltage = co["cell_voltage"] | data.cutoff_cell_voltage;

  JsonVariantConst iv = doc["intervals"];
  data.battery_check_interval = iv["battery_check"] | data.battery_check_interval;
  data.soc_check_interval = iv["soc_check"] | data.soc_check_interval;
  data.config_apply_interval = iv["config_apply"] | data.config_apply_interval;

  return true;
}

bool ModbeeMpptConfig::saveToJson(JsonDocument& doc) const {
  doc["version"] = 2;

  JsonObject b = doc["battery"].to<JsonObject>();
  b["type"] = (int)data.battery_type;
  b["cell_count"] = data.battery_cell_count;
  b["charge_voltage"] = data.charge_voltage;
  b["charge_current"] = data.charge_current;
  b["min_system_voltage"] = data.min_system_voltage;

  JsonObject c = doc["charging"].to<JsonObject>();
  c["termination_current"] = data.termination_current;
  c["recharge_threshold"] = data.recharge_threshold;
  c["precharge_current"] = data.precharge_current;
  c["precharge_voltage_threshold"] = (int)data.precharge_voltage_threshold;

  JsonObject in = doc["input"].to<JsonObject>();
  in["voltage_limit"] = data.input_voltage_limit;
  in["current_limit"] = data.input_current_limit;
  in["vac_ovp_threshold"] = data.vac_ovp_threshold;

  JsonObject t = doc["timers"].to<JsonObject>();
  t["fast_charge_enable"] = data.fast_charge_timer_enable;
  t["fast_charge_timer"] = (int)data.fast_charge_timer;
  t["precharge_enable"] = data.precharge_timer_enable;
  t["precharge_timer"] = (int)data.precharge_timer;
  t["topoff_timer"] = (int)data.topoff_timer;

  JsonObject m = doc["mppt"].to<JsonObject>();
  m["voc_percent"] = (int)data.mppt_voc_percent;
  m["voc_delay"] = (int)data.mppt_voc_delay;
  m["voc_rate"] = (int)data.mppt_voc_rate;
  m["enable"] = data.mppt_enable;

  JsonObject p = doc["power"].to<JsonObject>();
  p["pfm_forward_enable"] = data.pfm_forward_enable;
  p["ooa_forward_enable"] = data.ooa_forward_enable;

  doc["temperature"]["ntc_bypass"] = data.ntc_bypass;

  JsonObject ps = doc["power_save"].to<JsonObject>();
  ps["enable"] = data.ps_enable;
  ps["soc_threshold"] = data.ps_soc_threshold;
  ps["awake_s"] = data.ps_awake_s;
  ps["light_sleep_s"] = data.ps_light_sleep_s;
  ps["deep_sleep_min"] = data.ps_deep_sleep_min;
  ps["deep_wake_s"] = data.ps_deep_wake_s;

  JsonObject co = doc["cutoff"].to<JsonObject>();
  co["enable"] = data.cutoff_enable;
  co["cell_voltage"] = data.cutoff_cell_voltage;

  JsonObject iv = doc["intervals"].to<JsonObject>();
  iv["battery_check"] = data.battery_check_interval;
  iv["soc_check"] = data.soc_check_interval;
  iv["config_apply"] = data.config_apply_interval;

  return true;
}

bool ModbeeMpptConfig::ensureConfigDirectory() {
  if (!LittleFS.exists("/config")) {
    return LittleFS.mkdir("/config");
  }
  return true;
}

// Round x to offset + n*step (n integer). Used so the stored value is the programmed value.
static float quantize(float x, float offset, float step) {
  return offset + lroundf((x - offset) / step) * step;
}

void ModbeeMpptConfig::normalize() {
  // Register steps, datasheet SLUSDV2C section 7.5 register tables
  data.charge_voltage      = quantize(data.charge_voltage, 0.0f, 0.01f);   // VREG 10 mV
  data.charge_current      = quantize(data.charge_current, 0.0f, 0.01f);   // ICHG 10 mA
  data.min_system_voltage  = quantize(data.min_system_voltage, 2.5f, 0.25f); // VSYSMIN 250 mV from 2.5 V
  data.termination_current = quantize(data.termination_current, 0.0f, 0.04f); // ITERM 40 mA
  data.recharge_threshold  = quantize(data.recharge_threshold, 0.05f, 0.05f); // VRECHG 50 mV from 50 mV
  data.precharge_current   = quantize(data.precharge_current, 0.0f, 0.04f);  // IPRECHG 40 mA
  data.input_voltage_limit = quantize(data.input_voltage_limit, 0.0f, 0.1f); // VINDPM 100 mV
  data.input_current_limit = quantize(data.input_current_limit, 0.0f, 0.01f); // IINDPM 10 mA
  data.cutoff_cell_voltage = quantize(data.cutoff_cell_voltage, 0.0f, 0.01f);
  data.ps_soc_threshold    = quantize(data.ps_soc_threshold, 0.0f, 1.0f);
}

void ModbeeMpptConfig::repairLoaded() {
  // A file written by older firmware may hold values the stricter checks reject. Bring
  // those into range the same way the old API clamped them on write, so a firmware update
  // never throws away a working configuration (an invalid file falls back to defaults).
  auto clampf = [](float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); };
  const float ovp = data.vac_ovp_threshold;
  data.vac_ovp_threshold = ovp <= 7.0f ? 7.0f : ovp <= 12.0f ? 12.0f : ovp <= 18.0f ? 18.0f : 26.0f;
  data.min_system_voltage = clampf(data.min_system_voltage, 2.5f, 16.0f);
  data.input_current_limit = clampf(data.input_current_limit, 0.1f, 3.3f);
  data.charge_current = clampf(data.charge_current, 0.05f, 5.0f);
  data.ps_soc_threshold = clampf(data.ps_soc_threshold, 0.0f, 100.0f);
  data.cutoff_cell_voltage = clampf(data.cutoff_cell_voltage, 2.5f, 4.2f);
  if (data.config_apply_interval < 10000) data.config_apply_interval = 10000;
  if (data.config_apply_interval > 3600000) data.config_apply_interval = 3600000;
}

bool ModbeeMpptConfig::validateConfig(bool strict) const {
  _lastError = "";
  _strict = strict;
  return validateBatteryConfig() &&
         validateChargingConfig() &&
         validateInputConfig() &&
         validateTimerConfig() &&
         validatePowerSaveConfig() &&
         validateIntervalConfig();
}

// Small epsilon for float range checks on quantised values
#define CFG_EPS 0.0005f

bool ModbeeMpptConfig::validateBatteryConfig() const {
  if ((int)data.battery_type < 0 || data.battery_type > MODBEE_BATTERY_CUSTOM) return fail("Battery type: unknown value");
  if (data.battery_cell_count < 1 || data.battery_cell_count > 4) return fail("Cell count: must be 1 to 4");

  // VREG must sit inside the BQ25798 window for the selected cell count (datasheet Table 7-2).
  // Writes outside the window are ignored by the charger.
  static const float vreg_min[] = {3.0f, 5.0f, 10.0f, 14.0f};
  static const float vreg_max[] = {4.99f, 9.99f, 13.99f, 18.8f};
  static const char* const vreg_msg[] = {
    "Charge voltage: 1S allows 3.00 to 4.99 V",
    "Charge voltage: 2S allows 5.00 to 9.99 V",
    "Charge voltage: 3S allows 10.00 to 13.99 V",
    "Charge voltage: 4S allows 14.00 to 18.80 V"};
  const uint8_t cell_idx = data.battery_cell_count - 1;
  if (data.charge_voltage < vreg_min[cell_idx] - CFG_EPS || data.charge_voltage > vreg_max[cell_idx] + CFG_EPS) {
    return fail(vreg_msg[cell_idx]);
  }

  // Per-cell ceiling for lithium chemistries (Li-Po allows up to 4.35 V for high-voltage cells)
  const float cell_voltage = data.charge_voltage / data.battery_cell_count;
  if (data.battery_type == MODBEE_BATTERY_LIFEPO4 && cell_voltage > MODBEE_LIFEPO4_MAX_VOLTAGE + 0.005f) {
    return fail("Charge voltage: above 3.65 V per cell for LiFePO4");
  }
  if (data.battery_type == MODBEE_BATTERY_LIPO && cell_voltage > 4.35f + 0.005f) {
    return fail("Charge voltage: above 4.35 V per cell for Li-ion/Li-Po");
  }
  if (data.charge_current < 0.05f - CFG_EPS || data.charge_current > 5.0f + CFG_EPS) return fail("Charge current: 0.05 to 5.00 A");
  if (data.min_system_voltage < 2.5f - CFG_EPS || data.min_system_voltage > 16.0f + CFG_EPS) return fail("Minimum system voltage: 2.5 to 16.0 V");
  if (_strict && data.min_system_voltage >= data.charge_voltage) return fail("Minimum system voltage must be below the charge voltage");
  return true;
}

bool ModbeeMpptConfig::validateChargingConfig() const {
  if (data.termination_current < 0.04f - CFG_EPS || data.termination_current > 1.0f + CFG_EPS) return fail("Termination current: 0.04 to 1.00 A");
  if (data.recharge_threshold < 0.05f - CFG_EPS || data.recharge_threshold > 0.8f + CFG_EPS) return fail("Recharge threshold: 0.05 to 0.80 V");
  if (data.precharge_current < 0.04f - CFG_EPS || data.precharge_current > 2.0f + CFG_EPS) return fail("Precharge current: 0.04 to 2.00 A");
  if ((int)data.precharge_voltage_threshold < 0 || data.precharge_voltage_threshold > MODBEE_VBAT_LOWV_71_4_PERCENT) return fail("Precharge threshold: unknown value");
  return true;
}

bool ModbeeMpptConfig::validateInputConfig() const {
  if (data.input_voltage_limit < 3.6f - CFG_EPS || data.input_voltage_limit > 22.0f + CFG_EPS) return fail("Input voltage limit: 3.6 to 22.0 V");
  if (data.input_current_limit < 0.1f - CFG_EPS || data.input_current_limit > 3.3f + CFG_EPS) return fail("Input current limit: 0.10 to 3.30 A");
  const float ovp = data.vac_ovp_threshold;
  if (ovp != 7.0f && ovp != 12.0f && ovp != 18.0f && ovp != 26.0f) return fail("VAC OVP: must be 7, 12, 18 or 26 V");
  return true;
}

bool ModbeeMpptConfig::validateTimerConfig() const {
  if ((int)data.fast_charge_timer < 0 || data.fast_charge_timer > MODBEE_TIMER_24HR) return fail("Charge timer: unknown value");
  if ((int)data.precharge_timer < 0 || data.precharge_timer > MODBEE_PRECHARGE_TIMER_0_5HR) return fail("Precharge timer: unknown value");
  if ((int)data.topoff_timer < 0 || data.topoff_timer > MODBEE_TOPOFF_TIMER_45MIN) return fail("Top-off timer: unknown value");
  if ((int)data.mppt_voc_percent < 0 || data.mppt_voc_percent > MODBEE_VOC_PERCENT_100) return fail("VOC percentage: unknown value");
  if ((int)data.mppt_voc_delay < 0 || data.mppt_voc_delay > MODBEE_VOC_DELAY_5S) return fail("VOC delay: unknown value");
  if ((int)data.mppt_voc_rate < 0 || data.mppt_voc_rate > MODBEE_VOC_RATE_30MIN) return fail("VOC rate: unknown value");
  return true;
}

bool ModbeeMpptConfig::validatePowerSaveConfig() const {
  if (data.ps_soc_threshold < 0.0f || data.ps_soc_threshold > 100.0f) return fail("Power save SOC threshold: 0 to 100 %");
  if (data.ps_awake_s < 5 || data.ps_awake_s > 300) return fail("Awake time: 5 to 300 s");
  if (data.ps_light_sleep_s < 5 || data.ps_light_sleep_s > 3600) return fail("Light-sleep time: 5 to 3600 s");
  if (data.ps_deep_sleep_min < 1 || data.ps_deep_sleep_min > 1440) return fail("Deep-sleep time: 1 to 1440 min");
  if (data.ps_deep_wake_s < 5 || data.ps_deep_wake_s > 120) return fail("Deep-sleep wake time: 5 to 120 s");
  if (data.cutoff_cell_voltage < 2.5f - CFG_EPS || data.cutoff_cell_voltage > 4.2f + CFG_EPS) return fail("Cut-off voltage: 2.50 to 4.20 V per cell");
  if (data.cutoff_enable && data.cutoff_cell_voltage * data.battery_cell_count >= data.charge_voltage) {
    return fail("Cut-off voltage must be below the charge voltage");
  }
  return true;
}

bool ModbeeMpptConfig::validateIntervalConfig() const {
  if (data.battery_check_interval < 1000 || data.battery_check_interval > 300000) return fail("Battery check interval: 1 to 300 s");
  if (data.soc_check_interval < 5000 || data.soc_check_interval > 600000) return fail("SOC check interval: 5 to 600 s");
  if (data.config_apply_interval < 10000 || data.config_apply_interval > 3600000) return fail("Settings re-apply interval: 10 to 3600 s");
  return true;
}

void ModbeeMpptConfig::printConfig() const {
  Serial.println("=== MPPT Configuration ===");
  Serial.printf("Battery Type: %d, Cells: %d\n", data.battery_type, data.battery_cell_count);
  Serial.printf("Charge: %.2fV, %.2fA, VSYSMIN %.2fV\n", data.charge_voltage, data.charge_current, data.min_system_voltage);
  Serial.printf("Termination: %.3fA, Recharge: %.3fV\n", data.termination_current, data.recharge_threshold);
  Serial.printf("Input Limits: %.1fV, %.2fA\n", data.input_voltage_limit, data.input_current_limit);
  Serial.printf("Power save: %s, SOC<%.0f%% deep %u min, else %us awake / %us light sleep\n",
                data.ps_enable ? "on" : "off", data.ps_soc_threshold, data.ps_deep_sleep_min,
                data.ps_awake_s, data.ps_light_sleep_s);
  Serial.printf("Cut-off: %s at %.2f V/cell\n", data.cutoff_enable ? "on" : "off", data.cutoff_cell_voltage);
  Serial.printf("Intervals: Battery=%lums, SOC=%lums, re-apply=%lums\n",
                data.battery_check_interval, data.soc_check_interval, data.config_apply_interval);
}

String ModbeeMpptConfig::getConfigAsString() const {
  JsonDocument doc;
  saveToJson(doc);
  String output;
  serializeJsonPretty(doc, output);
  return output;
}
