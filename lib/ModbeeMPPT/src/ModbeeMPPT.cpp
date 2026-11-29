#include "ModbeeMPPT.h"
#include "ModbeeMpptAPI.h"
#include "ModbeeMpptDebug.h"
#include "ModbeeMpptWebServer.h"
#include "ModbeeMpptLog.h"

ModbeeMPPT::ModbeeMPPT()
  : _bq25798(&_i2c),
    api(*this),
    config(),
    statsLog(&api),
    powerSave(*this),
    _webServer(nullptr),
    _leds(nullptr),
    _numLeds(0),
    _ledBrightness(250),
    _ledsInitialized(false),
    _lastErrorBlink(0),
    _errorBlinkState(false),
    _cachedSOC(0.0f),
    _batteryPresent(false),
    _chargerOnline(false),
    _lowPowerBootMode(false)
{
  // Load default intervals (will be overridden when config loads)
  _batteryCheckInterval = 30000;
  _socCheckInterval = 60000;
  _ledUpdateInterval = 1000;
  _criticalSettingsUpdateInterval = 60000;  // Re-apply critical settings every 60 seconds (hardcoded)
  _configApplyInterval = 300000;  // Re-apply user-configurable settings every 5 minutes (default)
}

bool ModbeeMPPT::begin(const char* configFile) {
  // Always boot radios off and at 80MHz to minimize consumption until we decide otherwise
  powerSave.disableWiFi();
  powerSave.disableBluetooth();

  // Initialize I2C and BQ25798. The charger's registers are reachable about 20 ms after
  // its power-on reset (datasheet 7.3.3), so retry briefly before giving up.
  _i2c.begin(SDA_PIN, SCL_PIN);
  _chargerOnline = false;
  for (int attempt = 0; attempt < 5 && !_chargerOnline; attempt++) {
    _chargerOnline = _bq25798.begin(BQ25798_I2C_ADDRESS);
    if (!_chargerOnline) delay(20);
  }
  if (!_chargerOnline) {
    Serial.println("ERROR: BQ25798 not responding on I2C (SDA GPIO3, SCL GPIO2). "
                   "The charger still runs on its PROG defaults; retrying every minute.");
  }

  // Initialize configuration system (also needed when the charger is offline, so the
  // web UI shows the saved settings)
  if (!config.begin()) {
    Serial.println("Warning: Failed to initialize config system, using defaults");
  }
  applyRuntimeConfig();

  if (_chargerOnline) {
    // Apply critical non-user-configurable settings (ADC, watchdog, HIZ)
    applyCriticalSettings();

    // Apply all user-configurable settings from config (including MPPT)
    if (!config.applyToMPPT(api)) {
      Serial.printf("Warning: Failed to apply configuration: %s\n", config.lastError());
    }

    // Charge-at-boot: charging is always enabled here (intentional, see docs).
    _batteryPresent = api.detectBatteryConnected();
    float bootSoc = api.getActualBatterySOC();
    _cachedSOC = bootSoc; // seed cached SOC at boot
    bool flatOrMissing = (!_batteryPresent) || (bootSoc < _lowPowerSocThreshold);
    if (flatOrMissing) {
      // Force charging path to recover system. Ensure charge path enabled and HIZ off.
      api.setHIZMode(false);
      api.setChargeEnable(true);
      _lowPowerBootMode = true;
    } else {
      // Normal behavior: enable charging based on detection
      api.setChargeEnable(_batteryPresent);
    }

    api.updateTrueBatteryVoltage();
    api.refreshSnapshot();
  }

  Serial.println("MPPT initialized with configuration:");
  config.printConfig();

  statsLog.begin();
  statsLog.loadStatsToAPI();

  powerSave.begin();

  return _chargerOnline;
}

void ModbeeMPPT::applyRuntimeConfig() {
  const auto& d = config.data;
  _batteryCheckInterval = d.battery_check_interval;
  _socCheckInterval = d.soc_check_interval;
  _configApplyInterval = d.config_apply_interval;
  api.setNtcBypass(d.ntc_bypass);
  powerSave.configure(d.ps_enable, d.ps_soc_threshold, d.ps_awake_s, d.ps_light_sleep_s,
                      d.ps_deep_sleep_min, d.ps_deep_wake_s);
  if (!d.cutoff_enable) {
    _cutoffLowCount = 0;
  }
}

void ModbeeMPPT::checkCutoff() {
  // Optional low-voltage cut-off. With no input present and the battery below the
  // configured voltage for several consecutive readings, put the charger in ship mode:
  // the ship FET (Q5) disconnects the battery and the whole board (load and ESP32) turns
  // off after the 10 s SDRV delay. It comes back when an input appears (or QON is pressed).
  const auto& d = config.data;
  if (!d.cutoff_enable || _cutoffPending) {
    _cutoffLowCount = 0;
    return;
  }
  const modbee_snapshot_t& s = api.snapshot();
  if (!s.valid) return;
  const float cutoffV = d.cutoff_cell_voltage * d.battery_cell_count;
  const bool low = !api.snapInputPresent() && s.vbat > 0.5f && s.vbat < cutoffV;
  _cutoffLowCount = low ? (uint8_t)(_cutoffLowCount + 1) : 0;
  if (_cutoffLowCount < 5) return;

  Serial.printf("Cut-off: battery %.2f V < %.2f V with no input, entering ship mode in 10 s\n", s.vbat, cutoffV);
  statsLog.saveStatsFromAPI();
  if (api.enterShipMode()) {
    _cutoffPending = true;
  } else {
    Serial.println("Cut-off: charger did not accept ship mode (input present?)");
    _cutoffLowCount = 0;
  }
}

void ModbeeMPPT::loop() {
  // Periodically check for battery connection changes
  static unsigned long lastBatteryCheck = 0;
  // SOC check interval - only when charging
  static unsigned long lastSOCCheck = 0;
  // LED update interval
  static unsigned long lastLEDUpdate = 0;
  // Critical settings update interval (re-apply watchdog, HIZ, ADC settings)
  static unsigned long lastCriticalSettingsUpdate = 0;
  // Config settings re-apply interval
  static unsigned long lastConfigApply = 0;
  // Stats update interval
  static unsigned long lastStatsUpdate = 0;
  static unsigned long lastStatsSave = 0;
  static unsigned long cutoffRequestedAt = 0;
  unsigned long currentTime = millis();

  // One coherent read of the charger per second; stats, the web UI and the cut-off check use it
  if (currentTime - lastStatsUpdate >= 1000) {
    lastStatsUpdate = currentTime;
    if (_chargerOnline) {
      api.refreshSnapshot();
      api.updateStats();
      checkCutoff();
    }
  }
  if (_chargerOnline) {
    api.update();
  }

  // Battery connection and charge enable logic (using configurable interval)
  if (_chargerOnline && currentTime - lastBatteryCheck >= _batteryCheckInterval) {
    lastBatteryCheck = currentTime;
    // Only check for battery presence if NOT actually charging
    if (!api.isCharging()) {
      _batteryPresent = api.detectBatteryConnected();
      if (_batteryPresent) {
        api.setChargeEnable(true);
      }
    }
    // If charging, do not toggle anything here; let charging run unless a fault is detected elsewhere
  }

  // SOC measurement (using configurable interval)
  if (_chargerOnline && currentTime - lastSOCCheck >= _socCheckInterval) {
    lastSOCCheck = currentTime;
    // Only update true battery voltage measurement if we are actually charging
    if (api.isCharging()) {
      api.updateTrueBatteryVoltage();
    }
    _cachedSOC = api.getActualBatterySOC();
  }

  // Update LEDs based on current status
  if (currentTime - lastLEDUpdate >= _ledUpdateInterval) {
    lastLEDUpdate = currentTime;
    updateLEDs();
  }

  // Low-power boot (flat/missing battery at boot): Wi-Fi stays off unless the button is pressed.
  // Leave this mode once the battery has recovered a little.
  if (_lowPowerBootMode && _chargerOnline && api.isCharging() && _cachedSOC > (_lowPowerSocThreshold + 3.0f)) {
    _lowPowerBootMode = false;
  }

  // Re-apply critical settings periodically (watchdog, HIZ, ADC); retry a charger that
  // did not answer at start-up
  if (currentTime - lastCriticalSettingsUpdate >= _criticalSettingsUpdateInterval) {
    lastCriticalSettingsUpdate = currentTime;
    if (!_chargerOnline && _bq25798.begin(BQ25798_I2C_ADDRESS)) {
      Serial.println("BQ25798 is responding again, applying settings");
      _chargerOnline = true;
      config.applyToMPPT(api);
      lastConfigApply = currentTime;
    }
    if (_chargerOnline) {
      applyCriticalSettings();
    }
  }

  // Periodically re-apply config settings to BQ25798. Registers that already hold the
  // right value are not rewritten (the driver compares before writing).
  if (_chargerOnline && currentTime - lastConfigApply >= _configApplyInterval) {
    lastConfigApply = currentTime;
    config.applyToMPPT(api);
  }

  // Save stats to JSON every 5 minutes
  if (currentTime - lastStatsSave >= 300000) {
    lastStatsSave = currentTime;
    statsLog.saveStatsFromAPI();
  }

  // Web server: handles queued WebSocket commands and broadcasts while the AP is up
  if (_webServer) {
    _webServer->loop();
  }

  // Power management. While a ship-mode cut-off is pending the board is about to lose
  // power, so don't go to sleep; if the charger cleared the request (an input appeared),
  // resume normal operation.
  if (_cutoffPending) {
    if (cutoffRequestedAt == 0) cutoffRequestedAt = currentTime;
    if (currentTime - cutoffRequestedAt > 30000 && !api.getShipMode()) {
      Serial.println("Cut-off: still running and ship mode is clear, resuming");
      _cutoffPending = false;
      cutoffRequestedAt = 0;
    }
  } else {
    powerSave.loop();
  }
}

void ModbeeMPPT::printStatus() {
  ModbeeMpptDebug debug(*this);
  debug.printCompleteStatus();
}

void ModbeeMPPT::printQuickStatus() {
  ModbeeMpptDebug debug(*this);
  debug.printPowerMeasurements();
  Serial.println();
  debug.printStatus();
  Serial.println();
  debug.printFaults();
}

void ModbeeMPPT::printPowerMeasurements() {
  ModbeeMpptDebug debug(*this);
  debug.printPowerMeasurements();
}

void ModbeeMPPT::printConfiguration() {
  ModbeeMpptDebug debug(*this);
  debug.printConfiguration();
}

void ModbeeMPPT::printFaults() {
  ModbeeMpptDebug debug(*this);
  debug.printFaults();
}

void ModbeeMPPT::printRegisterDebug() {
  ModbeeMpptDebug debug(*this);
  debug.printRawRegisters();
  Serial.println();
  debug.printRegisterDecoding();
}

void ModbeeMPPT::printComprehensiveBatteryStatus() {
  ModbeeMpptDebug debug(*this);
  debug.printComprehensiveBatteryStatus();
}

bool ModbeeMPPT::hasFaults() {
  return api.hasFaults();
}

String ModbeeMPPT::getChargeStateString() {
  return api.getChargeStateString();
}

void ModbeeMPPT::initializeLEDs(int numLeds, uint8_t brightness) {
  _numLeds = numLeds;
  _ledBrightness = brightness;
  
  // Allocate memory for LED array
  _leds = new CRGB[_numLeds];
  
  // Initialize FastLED with pin 10 (hardcoded for this application)
  FastLED.addLeds<WS2812, 10, GRB>(_leds, _numLeds);

  // Set initial state (orange faded)
  _leds[0] = powerSave.ledsSuppressed() ? CRGB::Black : CRGB::Orange;
  _leds[0].fadeToBlackBy(_ledBrightness);
  FastLED.show();
  
  _ledsInitialized = true;
  Serial.printf("LEDs initialized: brightness=%d\n", _ledBrightness);
}

void ModbeeMPPT::updateLEDs() {
  if (!_ledsInitialized || _leds == nullptr) {
    return;  // LEDs not initialized
  }
  if (!_chargerOnline) {
    showInitializationError();
    return;
  }
  if (powerSave.ledsSuppressed()) {
    _leds[0] = CRGB::Black;
    FastLED.show();
    return;
  }

  // Update LED based on status
  if (hasFaults()) {
    _leds[0] = CRGB::Red;  // Fault
    _leds[0].fadeToBlackBy(_ledBrightness);
  } else if (api.isCharging()) {
    _leds[0] = CRGB::Yellow;  // Charging
    _leds[0].fadeToBlackBy(_ledBrightness);
  } else {
    // Check if charge is complete by looking at charge state
    String state = getChargeStateString();
    if (state == "Charge Termination Done") {
      _leds[0] = CRGB::Green;   // Charge complete
      _leds[0].fadeToBlackBy(_ledBrightness);
    } else {
      _leds[0] = CRGB::Blue;    // Not charging
      _leds[0].fadeToBlackBy(_ledBrightness);
    }
  }
  
  FastLED.show();
}

void ModbeeMPPT::showInitializationError() {
  if (!_ledsInitialized || _leds == nullptr) {
    return;  // LEDs not initialized
  }
  
  // Non-blocking blink red to indicate initialization error
  unsigned long currentTime = millis();
  if (currentTime - _lastErrorBlink >= 500) {
    _lastErrorBlink = currentTime;
    _errorBlinkState = !_errorBlinkState;
    
    if (_errorBlinkState) {
      _leds[0] = CRGB::Red;
    } else {
      _leds[0] = CRGB::Black;
    }
    FastLED.show();
  }
}

// Web Server Management
void ModbeeMPPT::initWebServer() {
  if (!_webServer) {
    _webServer = new ModbeeMpptWebServer(*this);
    _webServer->begin();
  }
  // Start the access point at boot, except after a flat-battery boot or a scheduled
  // deep-sleep wake (the WIFI button still starts it in both cases)
  if (_lowPowerBootMode) {
    Serial.println("Web server ready; Wi-Fi kept off (low battery). Press WIFI to start it.");
  } else if (powerSave.isQuickWake()) {
    Serial.println("Deep-sleep check wake: Wi-Fi off");
  } else if (!powerSave.isApActive()) {
    powerSave.startAccessPoint();
  }
}

void ModbeeMPPT::applyCriticalSettings() {
  // **CRITICAL SYSTEM SETTINGS - NOT USER CONFIGURABLE**
  // These settings must be periodically re-applied because the BQ25798
  // may reset them due to faults, power cycles, or other conditions
  
  // Configure ADC for continuous operation with maximum resolution
  api.configureADC(MODBEE_ADC_RES_15BIT, MODBEE_ADC_AVG_1, MODBEE_ADC_CONTINUOUS);
  api.setWatchdogEnable(false);
  api.setHIZMode(false);
  api.setBackupMode(false); 
  api.setPWMFrequency(MODBEE_PWM_FREQ_1_5MHZ);
  // Disable ICO to allow MPPT to function
  api.setICOEnable(false);
  // Configure system settings (not user-configurable)
  api.setBatteryDischargeSenseEnable(true);  // Always enable discharge current sensing
}
