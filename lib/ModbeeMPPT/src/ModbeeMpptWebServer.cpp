/*!
 * @file ModbeeMpptWebServer.cpp
 *
 * @brief Implementation of ModbeeMPPT web server
 */

#include "ModbeeMpptWebServer.h"
#include "ModbeeMPPT.h"
#include "ModbeeMpptLog.h"
#include <type_traits>

ModbeeMpptWebServer::ModbeeMpptWebServer(ModbeeMPPT& mppt)
  : _mppt(mppt),
    _server(80),
    _webSocket("/ws"),
    _wifiActive(false),
    _clientConnected(false),
    _serverStarted(false),
    _lastBroadcast(0),
    _queueMutex(xSemaphoreCreateMutex()) {
}

bool ModbeeMpptWebServer::begin() {
  // Initialize LittleFS for web files
  if (!LittleFS.begin()) {
    Serial.println("Failed to initialize LittleFS filesystem");
    return false;
  }

  _webSocket.onEvent([this](AsyncWebSocket *server, AsyncWebSocketClient *client,
                            AwsEventType type, void *arg, uint8_t *data, size_t len) {
    this->onWebSocketEvent(server, client, type, arg, data, len);
  });

  // Pages are served from LittleFS ("/" serves index.html)
  _server.on("/settings", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(LittleFS, "/settings.html", "text/html");
  });
  _server.on("/debug", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(LittleFS, "/debug.html", "text/html");
  });
  _server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");
  _server.addHandler(&_webSocket);

  // Captive portal: anything unknown goes to the overview page
  _server.onNotFound([](AsyncWebServerRequest *request) {
    request->redirect("/");
  });

  Serial.println("Web server initialized");
  return true;
}

void ModbeeMpptWebServer::loop() {
  // Commands queued by the AsyncTCP task are handled here, on the main loop, so charger
  // I2C traffic and LittleFS writes never run on two tasks at once.
  PendingCommand cmd;
  while (dequeue(cmd)) {
    handleCommand(cmd.clientId, cmd.text);
  }

  if (!_wifiActive) return;

  unsigned long now = millis();
  if (now - _lastBroadcast >= 1000) {
    _lastBroadcast = now;
    _webSocket.cleanupClients(MODBEE_WS_MAX_CLIENTS);
    _clientConnected = (_webSocket.count() > 0);
    broadcastData();
  }
}

void ModbeeMpptWebServer::stop() {
  stopWiFi();
}

bool ModbeeMpptWebServer::startWiFi() {
  if (_wifiActive) return true;

  Serial.println("Starting WiFi AP...");
  WiFi.mode(WIFI_AP);
  WiFi.softAP(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("WiFi AP started. IP: ");
  Serial.println(WiFi.softAPIP());

  // Start DNS server for captive portal
  _dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());

  if (!_serverStarted) {
    _server.begin();
    _serverStarted = true;
  }

  _wifiActive = true;
  Serial.println("Web server started on http://192.168.4.1");
  return true;
}

void ModbeeMpptWebServer::stopWiFi() {
  if (!_wifiActive) return;

  Serial.println("Stopping WiFi...");
  _webSocket.closeAll();
  _dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);

  _wifiActive = false;
  _clientConnected = false;
  Serial.println("WiFi stopped");
}

// ---------------------------------------------------------------------------
// WebSocket events (AsyncTCP task) -> queue
// ---------------------------------------------------------------------------

void ModbeeMpptWebServer::enqueue(uint32_t clientId, const String& text) {
  if (xSemaphoreTake(_queueMutex, pdMS_TO_TICKS(50)) != pdTRUE) return;
  if (_queue.size() < MODBEE_WS_QUEUE_MAX) {
    _queue.push_back({clientId, text});
  } else {
    Serial.println("WebSocket command queue full, command dropped");
  }
  xSemaphoreGive(_queueMutex);
}

bool ModbeeMpptWebServer::dequeue(PendingCommand& out) {
  if (xSemaphoreTake(_queueMutex, 0) != pdTRUE) return false;
  bool have = !_queue.empty();
  if (have) {
    out = _queue.front();
    _queue.pop_front();
  }
  xSemaphoreGive(_queueMutex);
  return have;
}

void ModbeeMpptWebServer::onWebSocketEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
                                           AwsEventType type, void *arg, uint8_t *data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT:
      Serial.printf("WebSocket client #%u connected from %s\n", client->id(), client->remoteIP().toString().c_str());
      _clientConnected = true;
      enqueue(client->id(), "{\"command\":\"hello\"}");   // initial data is sent from the main loop
      break;

    case WS_EVT_DISCONNECT:
      Serial.printf("WebSocket client #%u disconnected\n", client->id());
      break;

    case WS_EVT_DATA: {
      AwsFrameInfo *info = (AwsFrameInfo*)arg;
      if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT) {
        String message;
        message.reserve(len);
        for (size_t i = 0; i < len; i++) {
          message += (char)data[i];
        }
        enqueue(client->id(), message);
      }
      break;
    }

    case WS_EVT_ERROR:
      Serial.printf("WebSocket client #%u error\n", client->id());
      break;

    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Command handling (main loop)
// ---------------------------------------------------------------------------

void ModbeeMpptWebServer::sendTo(uint32_t clientId, const String& payload) {
  AsyncWebSocketClient* client = _webSocket.client(clientId);
  if (client && client->status() == WS_CONNECTED) {
    client->text(payload);
  }
}

void ModbeeMpptWebServer::sendStatus(uint32_t clientId, bool success, const String& message) {
  JsonDocument response;
  response["type"] = "status";
  response["success"] = success;
  response["message"] = message;
  String out;
  serializeJson(response, out);
  sendTo(clientId, out);
}

void ModbeeMpptWebServer::handleCommand(uint32_t clientId, const String& message) {
  JsonDocument doc;
  if (deserializeJson(doc, message)) {
    Serial.println("Failed to parse WebSocket message");
    sendStatus(clientId, false, "Malformed request");
    return;
  }
  _mppt.powerSave.noteClientActivity();

  const String command = doc["command"] | "";

  if (command == "hello") {
    sendTo(clientId, getSystemData());
    sendTo(clientId, getSettingsData());
  } else if (command == "getSettings") {
    sendTo(clientId, getSettingsData());
  } else if (command == "getDebugData") {
    sendTo(clientId, getDebugData());
  } else if (command == "getSystemData") {
    sendTo(clientId, getSystemData());
  } else if (command == "saveSettings") {
    if (doc["settings"].is<JsonObjectConst>()) {
      saveSettings(clientId, doc["settings"].as<JsonVariantConst>());
    } else {
      sendStatus(clientId, false, "No settings in request");
    }
  } else if (command == "resetDefaults" || command == "resetSettings") {
    resetDefaults(clientId);
  } else if (command == "resetStat") {
    String domain = doc["domain"] | "";
    if (domain == "vin1") {
      _mppt.api.resetVin1Stats();
    } else if (domain == "vin2") {
      _mppt.api.resetVin2Stats();
    } else if (domain == "vbus") {
      _mppt.api.resetVbusStats();
    } else if (domain == "vbat") {
      _mppt.api.resetBatteryStats();
    } else if (domain == "vsys") {
      _mppt.api.resetSystemStats();
    }
    sendTo(clientId, getSystemData());
  } else if (command == "resetBatteryAmpStats") {
    _mppt.api.resetBatteryAmpStats();
    sendTo(clientId, getSystemData());
  } else if (command == "resetBatteryDischargePowerStats") {
    _mppt.api.resetBatteryDischargePowerStats();
    sendTo(clientId, getSystemData());
  } else {
    sendStatus(clientId, false, "Unknown command");
  }
}

void ModbeeMpptWebServer::saveSettings(uint32_t clientId, JsonVariantConst settings) {
  ModbeeMpptConfigData& d = _mppt.config.data;
  const ModbeeMpptConfigData previous = d;
  String parseError;

  // Each reader leaves the field untouched when the key is absent, and records an error
  // (instead of silently writing garbage) when the value has the wrong type or is out of
  // the field's storage range. Range rules live in ModbeeMpptConfig::validateConfig().
  auto badField = [&](const char* key, const char* why) {
    if (parseError.length() == 0) parseError = String(key) + ": " + why;
  };
  auto readFloat = [&](const char* key, float& field) {
    JsonVariantConst v = settings[key];
    if (v.isNull()) return;
    if (!v.is<float>()) { badField(key, "not a number"); return; }
    float f = v.as<float>();
    if (!isfinite(f)) { badField(key, "not a number"); return; }
    field = f;
  };
  auto readBool = [&](const char* key, bool& field) {
    JsonVariantConst v = settings[key];
    if (v.isNull()) return;
    if (v.is<bool>()) field = v.as<bool>();
    else if (v.is<float>()) field = v.as<float>() != 0.0f;
    else badField(key, "not true/false");
  };
  auto readInt = [&](const char* key, auto& field, long maxValue) {
    JsonVariantConst v = settings[key];
    if (v.isNull()) return;
    if (!v.is<float>()) { badField(key, "not a number"); return; }
    long x = lroundf(v.as<float>());
    if (x < 0 || x > maxValue) { badField(key, "out of range"); return; }
    field = static_cast<std::remove_reference_t<decltype(field)>>(x);
  };

  readInt("batteryType", d.battery_type, 255);
  readInt("cellCount", d.battery_cell_count, 255);
  readFloat("chargeVoltage", d.charge_voltage);
  readFloat("chargeCurrent", d.charge_current);
  readFloat("systemVoltage", d.min_system_voltage);
  readFloat("termCurrent", d.termination_current);
  readFloat("rechargeThreshold", d.recharge_threshold);
  readFloat("prechargeCurrent", d.precharge_current);
  readInt("prechargeVoltageThreshold", d.precharge_voltage_threshold, 255);
  readFloat("inputVoltage", d.input_voltage_limit);
  readFloat("inputCurrent", d.input_current_limit);
  readFloat("vacOvp", d.vac_ovp_threshold);
  readBool("mpptEnable", d.mppt_enable);
  readInt("vocPercent", d.mppt_voc_percent, 255);
  readInt("vocDelay", d.mppt_voc_delay, 255);
  readInt("vocRate", d.mppt_voc_rate, 255);
  readBool("chargeTimerEnable", d.fast_charge_timer_enable);
  readInt("chargeTimer", d.fast_charge_timer, 255);
  readBool("prechargeTimerEnable", d.precharge_timer_enable);
  readInt("prechargeTimer", d.precharge_timer, 255);
  readInt("topoffTimer", d.topoff_timer, 255);
  readBool("pfmForwardEnable", d.pfm_forward_enable);
  readBool("ooaForwardEnable", d.ooa_forward_enable);
  readBool("ntcBypass", d.ntc_bypass);
  readBool("psEnable", d.ps_enable);
  readFloat("psSocThreshold", d.ps_soc_threshold);
  readInt("psAwakeS", d.ps_awake_s, 65535);
  readInt("psLightSleepS", d.ps_light_sleep_s, 65535);
  readInt("psDeepSleepMin", d.ps_deep_sleep_min, 65535);
  readInt("psDeepWakeS", d.ps_deep_wake_s, 65535);
  readBool("cutoffEnable", d.cutoff_enable);
  readFloat("cutoffCellVoltage", d.cutoff_cell_voltage);
  readInt("batteryCheckInterval", d.battery_check_interval, 3600000L);
  readInt("socCheckInterval", d.soc_check_interval, 3600000L);
  readInt("configApplyInterval", d.config_apply_interval, 3600000L);

  if (parseError.length()) {
    d = previous;
    Serial.printf("Settings rejected: %s\n", parseError.c_str());
    sendStatus(clientId, false, "Not saved. " + parseError);
    return;
  }

  _mppt.config.normalize();
  if (!_mppt.config.validateConfig(true)) {
    String why = _mppt.config.lastError();
    d = previous;
    Serial.printf("Settings rejected: %s\n", why.c_str());
    sendStatus(clientId, false, "Not saved. " + why);
    return;
  }

  if (!_mppt.config.saveConfig()) {
    String why = _mppt.config.lastError();
    d = previous;   // keep RAM in step with the file that is still on flash
    sendStatus(clientId, false, "Not saved. " + why);
    return;
  }

  _mppt.applyRuntimeConfig();
  bool applied = _mppt.isChargerOnline() && _mppt.config.applyToMPPT(_mppt.api);
  if (applied) {
    sendStatus(clientId, true, "Settings saved and applied to the charger");
  } else {
    sendStatus(clientId, true, "Settings saved, but the charger could not be updated (I2C). "
                               "They will be applied automatically when it responds.");
  }
  broadcastSettings();
}

void ModbeeMpptWebServer::resetDefaults(uint32_t clientId) {
  if (!_mppt.resetConfig()) {
    sendStatus(clientId, false, String("Reset failed. ") + _mppt.config.lastError());
    return;
  }
  _mppt.applyRuntimeConfig();
  bool applied = _mppt.isChargerOnline() && _mppt.config.applyToMPPT(_mppt.api);
  sendStatus(clientId, true, applied ? "Defaults restored and applied to the charger"
                                     : "Defaults restored, but the charger could not be updated (I2C)");
  broadcastSettings();
}

void ModbeeMpptWebServer::broadcastData() {
  if (_webSocket.count() > 0) {
    _webSocket.textAll(getSystemData());
  }
}

void ModbeeMpptWebServer::broadcastSettings() {
  if (_webSocket.count() > 0) {
    _webSocket.textAll(getSettingsData());
  }
}

// ---------------------------------------------------------------------------
// Payloads
// ---------------------------------------------------------------------------

static const char* chargeStateName(uint8_t state) {
  // REG1C CHG_STAT_2:0
  static const char* const names[] = {"Not Charging", "Trickle Charge", "Pre-charge", "Fast Charge (CC)",
                                      "Taper Charge (CV)", "Reserved", "Top-off Timer Active",
                                      "Charge Termination Done"};
  return names[state & 0x07];
}

static void putFloat(JsonObject obj, const char* key, float value) {
  if (isfinite(value)) obj[key] = value; else obj[key] = nullptr;
}

String ModbeeMpptWebServer::getSystemData() {
  JsonDocument doc;
  doc["type"] = "data";
  ModbeeMpptAPI& api = _mppt.api;
  const modbee_snapshot_t& s = api.snapshot();

  // Accumulated stats (kept in RAM, saved to flash every 5 minutes and before deep sleep)
  doc["vin1PeakPower"] = api.getVin1PeakPower();
  doc["vin1TotalEnergyWh"] = api.getVin1TotalEnergyWh();
  doc["vin2PeakPower"] = api.getVin2PeakPower();
  doc["vin2TotalEnergyWh"] = api.getVin2TotalEnergyWh();
  doc["vbusPeakPower"] = api.getVbusPeakPower();
  doc["vbusTotalEnergyWh"] = api.getVbusTotalEnergyWh();
  doc["batteryPeakPower"] = api.getBatteryPeakPower();
  doc["batteryTotalEnergyWh"] = api.getBatteryTotalEnergyWh();
  doc["batteryPeakChargeAmps"] = api.getBatteryPeakChargeAmps();
  doc["batteryPeakDischargeAmps"] = api.getBatteryPeakDischargeAmps();
  doc["batteryAmpHoursCharge"] = api.getBatteryAmpHoursCharge();
  doc["batteryAmpHoursDischarge"] = api.getBatteryAmpHoursDischarge();
  doc["batteryPeakDischargePower"] = api.getBatteryPeakDischargePower();
  doc["batteryWattHoursDischarge"] = api.getBatteryWattHoursDischarge();
  doc["systemPeakPower"] = api.getSystemPeakPower();
  doc["systemTotalEnergyWh"] = api.getSystemTotalEnergyWh();

  // Live measurements, all from one snapshot
  JsonObject root = doc.as<JsonObject>();
  modbee_power_data_t vac1 = api.snapVAC1Power();
  modbee_power_data_t vac2 = api.snapVAC2Power();
  modbee_power_data_t vbus = api.snapVbusPower();
  modbee_power_data_t sys = api.snapSystemPowerEstimate();
  modbee_power_data_t bat = api.snapBatteryPower();
  doc["vac1Voltage"] = vac1.voltage;
  doc["vac1Current"] = vac1.current;
  doc["vac1Power"] = vac1.power;
  doc["vac2Voltage"] = vac2.voltage;
  doc["vac2Current"] = vac2.current;
  doc["vac2Power"] = vac2.power;
  doc["vbusVoltage"] = vbus.voltage;
  doc["vbusCurrent"] = vbus.current;
  doc["vbusPower"] = vbus.power;
  doc["vsysVoltage"] = sys.voltage;
  doc["vsysCurrent"] = sys.current;     // estimate (power balance), see docs
  doc["vsysPower"] = sys.power;         // estimate
  doc["vsysIsEstimate"] = true;
  doc["vbatVoltage"] = bat.voltage;
  doc["vbatCurrent"] = bat.current;
  doc["vbatPower"] = bat.power;
  doc["vbatTrueVoltage"] = api.isMeasurementIdle() ? api.getTrueBatteryVoltage() : bat.voltage;

  // Battery SOC (voltage based, see docs: a rough estimate, especially while charging)
  const float vTrue = doc["vbatTrueVoltage"].as<float>();
  doc["actualSOC"] = api.socFromVoltage(vTrue);
  const ModbeeMpptConfigData& cfg = _mppt.config.data;
  float usable = 0.0f;
  if (cfg.charge_voltage > cfg.min_system_voltage) {
    usable = (vTrue - cfg.min_system_voltage) / (cfg.charge_voltage - cfg.min_system_voltage) * 100.0f;
  }
  doc["usableSOC"] = usable < 0.0f ? 0.0f : (usable > 100.0f ? 100.0f : usable);

  // System status
  const uint8_t chgState = (s.stat1 >> 5) & 0x07;
  doc["isCharging"] = api.snapIsCharging();
  doc["hasFaults"] = (s.fault0 != 0) || ((s.fault1 & 0xF4) != 0);
  doc["chargeState"] = chargeStateName(chgState);
  doc["mpptEnabled"] = _mppt.config.data.mppt_enable;
  doc["batteryConnected"] = s.vbat > MODBEE_MIN_BATTERY_VOLTAGE && s.vbat < MODBEE_MAX_BATTERY_VOLTAGE;
  doc["inputPresent"] = api.snapInputPresent();

  // Temperature
  putFloat(root, "dieTemperature", s.tdie);
  putFloat(root, "batteryTemperature", api.snapBatteryTemperature());
  doc["ntcBypass"] = api.getNtcBypass();
  doc["tsPercent"] = s.tsPercent;

  // Device status
  JsonObject dev = doc["device"].to<JsonObject>();
  dev["chargerOnline"] = _mppt.isChargerOnline() && s.valid;
  dev["i2cErrors"] = api.getI2CErrorCount();
  dev["powerSave"] = _mppt.powerSave.stateName();
  dev["deepSleeps"] = _mppt.powerSave.deepSleepCount();
  dev["cutoffPending"] = _mppt.isCutoffPending();
  dev["uptimeS"] = millis() / 1000;
  dev["dataAgeMs"] = millis() - s.timestampMs;

  String result;
  serializeJson(doc, result);
  return result;
}

String ModbeeMpptWebServer::getSettingsData() {
  JsonDocument doc;
  doc["type"] = "settings";
  const ModbeeMpptConfigData& d = _mppt.config.data;

  // Saved values (the JSON file on the device)
  JsonObject settings = doc["settings"].to<JsonObject>();
  settings["batteryType"] = (int)d.battery_type;
  settings["cellCount"] = d.battery_cell_count;
  settings["chargeVoltage"] = d.charge_voltage;
  settings["chargeCurrent"] = d.charge_current;
  settings["systemVoltage"] = d.min_system_voltage;
  settings["termCurrent"] = d.termination_current;
  settings["rechargeThreshold"] = d.recharge_threshold;
  settings["prechargeCurrent"] = d.precharge_current;
  settings["prechargeVoltageThreshold"] = (int)d.precharge_voltage_threshold;
  settings["inputVoltage"] = d.input_voltage_limit;
  settings["inputCurrent"] = d.input_current_limit;
  settings["vacOvp"] = d.vac_ovp_threshold;
  settings["mpptEnable"] = d.mppt_enable;
  settings["vocPercent"] = (int)d.mppt_voc_percent;
  settings["vocDelay"] = (int)d.mppt_voc_delay;
  settings["vocRate"] = (int)d.mppt_voc_rate;
  settings["chargeTimerEnable"] = d.fast_charge_timer_enable;
  settings["chargeTimer"] = (int)d.fast_charge_timer;
  settings["prechargeTimerEnable"] = d.precharge_timer_enable;
  settings["prechargeTimer"] = (int)d.precharge_timer;
  settings["topoffTimer"] = (int)d.topoff_timer;
  settings["pfmForwardEnable"] = d.pfm_forward_enable;
  settings["ooaForwardEnable"] = d.ooa_forward_enable;
  settings["ntcBypass"] = d.ntc_bypass;
  settings["psEnable"] = d.ps_enable;
  settings["psSocThreshold"] = d.ps_soc_threshold;
  settings["psAwakeS"] = d.ps_awake_s;
  settings["psLightSleepS"] = d.ps_light_sleep_s;
  settings["psDeepSleepMin"] = d.ps_deep_sleep_min;
  settings["psDeepWakeS"] = d.ps_deep_wake_s;
  settings["cutoffEnable"] = d.cutoff_enable;
  settings["cutoffCellVoltage"] = d.cutoff_cell_voltage;
  settings["batteryCheckInterval"] = d.battery_check_interval;
  settings["socCheckInterval"] = d.soc_check_interval;
  settings["configApplyInterval"] = d.config_apply_interval;

  // Values read back from the charger registers right now, so the UI can show where the
  // charger differs from the saved settings. VINDPM is expected to differ while MPPT is
  // on (the charger sets it from the panel's open-circuit voltage).
  doc["liveOk"] = false;
  if (_mppt.isChargerOnline()) {
    BQ25798& bq = _mppt._bq25798;
    ModbeeMpptAPI& api = _mppt.api;
    uint32_t errorsBefore = bq.getI2CErrorCount();
    JsonObject live = doc["live"].to<JsonObject>();
    live["cellCount"] = api.getCellCount();
    live["chargeVoltage"] = bq.getChargeLimitV();
    live["chargeCurrent"] = bq.getChargeLimitA();
    live["systemVoltage"] = bq.getMinSystemV();
    live["termCurrent"] = bq.getTerminationA();
    live["rechargeThreshold"] = bq.getRechargeThreshOffsetV();
    live["prechargeCurrent"] = bq.getPrechargeLimitA();
    live["prechargeVoltageThreshold"] = (int)bq.getVBatLowV();
    live["inputVoltage"] = bq.getInputLimitV();
    live["inputCurrent"] = bq.getInputLimitA();
    live["vacOvp"] = api.getVACOVP();
    live["mpptEnable"] = bq.getMPPTenable();
    live["vocPercent"] = (int)bq.getVINDPM_VOCpercent();
    live["vocDelay"] = (int)bq.getVOCdelay();
    live["vocRate"] = (int)bq.getVOCrate();
    live["chargeTimerEnable"] = bq.getFastChargeTimerEnable();
    live["chargeTimer"] = (int)bq.getFastChargeTimer();
    live["prechargeTimerEnable"] = bq.getPrechargeTimerEnable();
    live["prechargeTimer"] = (int)bq.getPrechargeTimer();
    live["topoffTimer"] = (int)bq.getTopOffTimer();
    live["pfmForwardEnable"] = bq.getForwardPFM();
    live["ooaForwardEnable"] = bq.getForwardOOA();
    doc["liveOk"] = (bq.getI2CErrorCount() == errorsBefore);
  }

  String result;
  serializeJson(doc, result);
  return result;
}

String ModbeeMpptWebServer::getDebugData() {
  JsonDocument doc;
  doc["type"] = "debug";
  ModbeeMpptAPI& api = _mppt.api;

  // All measurements with high precision (fresh reads)
  modbee_power_data_t vbusPower = api.getVbusPower();
  doc["vbusVoltage"] = String(vbusPower.voltage, 3);
  doc["ibusCurrent"] = String(vbusPower.current, 3);
  doc["vbusPower"] = String(vbusPower.power, 3);

  modbee_power_data_t batteryPower = api.getBatteryPower();
  doc["vbatVoltage"] = String(batteryPower.voltage, 3);
  doc["batteryCurrent"] = String(batteryPower.current, 3);
  doc["batteryPower"] = String(batteryPower.power, 3);

  modbee_power_data_t systemPower = api.getSystemPower();
  doc["vsysVoltage"] = String(systemPower.voltage, 3);
  doc["systemCurrent"] = String(systemPower.current, 3) + " (est.)";
  doc["systemPower"] = String(systemPower.power, 3) + " (est.)";

  modbee_power_data_t vac1Power = api.getVAC1Power();
  doc["vac1Voltage"] = String(vac1Power.voltage, 3);
  doc["vac1Current"] = String(vac1Power.current, 3);
  doc["vac1Power"] = String(vac1Power.power, 3);

  modbee_power_data_t vac2Power = api.getVAC2Power();
  doc["vac2Voltage"] = String(vac2Power.voltage, 3);
  doc["vac2Current"] = String(vac2Power.current, 3);
  doc["vac2Power"] = String(vac2Power.power, 3);

  doc["trueBatteryVoltage"] = String(api.getTrueBatteryVoltage(), 3);
  doc["temperature"] = String(api.getDieTemperature(), 1);
  float tBat = api.getBatteryTemperature();
  doc["batteryTemperature"] = isfinite(tBat) ? String(tBat, 1) : String(api.getNtcBypass() ? "bypassed (JP2)" : "no NTC / out of range");
  doc["tsPercent"] = String(api.getRawTSPercent(), 1);

  // Battery SOC using proper API methods
  doc["actualSOC"] = String(api.getActualBatterySOC(), 1);
  doc["usableSOC"] = String(api.getUsableBatterySOC(), 1);
  doc["chargePercent"] = String(api.getBatteryChargePercent(), 1);

  // System status strings from API
  doc["chargeState"] = api.getChargeStateString();
  doc["faultStatus"] = api.getFaultString();
  doc["mpptEnabled"] = api.getMPPTEnable();
  doc["batteryConnected"] = api.detectBatteryConnected();
  doc["i2cErrors"] = api.getI2CErrorCount();
  doc["powerSave"] = _mppt.powerSave.stateName();

  // Status register sections with decoded strings from API
  JsonObject statusRegs = doc["statusRegisters"].to<JsonObject>();
  statusRegs["status0"] = api.getStatus0String();
  statusRegs["status1"] = api.getStatus1String();
  statusRegs["status2"] = api.getStatus2String();
  statusRegs["status3"] = api.getStatus3String();
  statusRegs["status4"] = api.getStatus4String();

  // Configuration values read back from the charger
  JsonObject config = doc["configuration"].to<JsonObject>();
  config["chargeVoltage"] = String(api.getChargeVoltage(), 3);
  config["chargeCurrent"] = String(api.getChargeCurrent(), 3);
  config["terminationCurrent"] = String(api.getTerminationCurrent(), 3);
  config["rechargeThreshold"] = String(api.getRechargeThreshold(), 3);
  config["prechargeCurrent"] = String(api.getPrechargeCurrent(), 3);
  config["prechargeVoltageThreshold"] = (int)api.getPrechargeVoltageThreshold();
  config["inputCurrentLimit"] = String(api.getInputCurrentLimit(), 3);
  config["inputVoltageLimit"] = String(api.getInputVoltageLimit(), 3);
  config["minSystemVoltage"] = String(api.getMinSystemVoltage(), 3);
  config["vacOVPThreshold"] = String(api.getVACOVP(), 1);
  config["cellCount"] = api.getCellCount();
  config["chargeEnable"] = api.getChargeEnable();
  config["hizMode"] = api.getHIZMode();
  config["backupMode"] = api.getBackupMode();
  config["shipMode"] = api.getShipMode();
  config["batteryDischargeSense"] = api.getBatteryDischargeSenseEnable();
  config["fastChargeTimerEnable"] = api.getFastChargeTimerEnable();
  config["prechargeTimerEnable"] = api.getPrechargeTimerEnable();
  config["topoffTimer"] = (int)api.getTopOffTimer();
  config["trickleChargeTimerEnable"] = api.getTrickleChargeTimerEnable();
  config["timerHalfRateEnable"] = api.getTimerHalfRateEnable();
  config["watchdogEnable"] = api.getWatchdogEnable();
  config["watchdogTimer"] = (int)api.getWatchdogTimer();
  config["mpptEnable"] = api.getMPPTEnable();
  config["mpptVOCPercent"] = (int)api.getMPPTVOCPercent();
  config["mpptVOCPercentFloat"] = String(api.vocPercentToFloat(api.getMPPTVOCPercent()), 2);
  config["pfmForward"] = _mppt._bq25798.getForwardPFM();
  config["ooaForward"] = _mppt._bq25798.getForwardOOA();

  String result;
  serializeJson(doc, result);
  return result;
}
