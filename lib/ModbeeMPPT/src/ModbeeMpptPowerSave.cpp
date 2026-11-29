#include "ModbeeMpptPowerSave.h"
#include "ModbeeMPPT.h"
#include "ModbeeMpptWebServer.h"
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <soc/soc_caps.h>

// Kept in RTC memory so it survives deep sleep (cleared on power-on)
#define MODBEE_RTC_MAGIC 0x4D42504Eu
RTC_DATA_ATTR static uint32_t rtcMagic = 0;
RTC_DATA_ATTR static uint32_t rtcDeepSleepCount = 0;

ModbeeMpptPowerSave::ModbeeMpptPowerSave(ModbeeMPPT& mppt)
    : _mppt(mppt),
      _wakeReason(ModbeeWakeReason::PowerOn),
      _enabled(true),
      _socThreshold(20.0f),
      _awakeS(10),
      _lightSleepS(50),
      _deepSleepMin(10),
      _deepWakeS(10),
      _apActive(false),
      _apLastActivity(0),
      _awakeStart(0),
      _inDeepCycle(false) {}

void ModbeeMpptPowerSave::earlyInit() {
  switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_TIMER:     _wakeReason = ModbeeWakeReason::DeepSleepTimer; break;
    case ESP_SLEEP_WAKEUP_GPIO:      _wakeReason = ModbeeWakeReason::Button; break;
    case ESP_SLEEP_WAKEUP_UNDEFINED: _wakeReason = ModbeeWakeReason::PowerOn; break;
    default:                         _wakeReason = ModbeeWakeReason::Other; break;
  }
  if (rtcMagic != MODBEE_RTC_MAGIC || _wakeReason == ModbeeWakeReason::PowerOn) {
    rtcMagic = MODBEE_RTC_MAGIC;
    rtcDeepSleepCount = 0;
  }
  // Release the LED data-line hold applied before deep sleep
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
  gpio_deep_sleep_hold_dis();
#endif
  gpio_hold_dis((gpio_num_t)STATUS_LED_PIN);

  _inDeepCycle = (_wakeReason == ModbeeWakeReason::DeepSleepTimer);
}

void ModbeeMpptPowerSave::begin() {
  pinMode(WIFI_BUTTON_PIN, INPUT);   // external 10k pull-down (R16)
  _awakeStart = millis();
}

void ModbeeMpptPowerSave::configure(bool enable, float socThreshold, uint16_t awakeS,
                                    uint16_t lightSleepS, uint16_t deepSleepMin, uint16_t deepWakeS) {
  _enabled = enable;
  _socThreshold = socThreshold;
  _awakeS = awakeS;
  _lightSleepS = lightSleepS;
  _deepSleepMin = deepSleepMin;
  _deepWakeS = deepWakeS;
}

uint32_t ModbeeMpptPowerSave::deepSleepCount() const {
  return rtcDeepSleepCount;
}

const char* ModbeeMpptPowerSave::stateName() const {
  if (_apActive) return "Wi-Fi on";
  if (!_enabled) return "Power save off";
  return _inDeepCycle ? "Deep-sleep check" : "Light-sleep cycle";
}

void ModbeeMpptPowerSave::loop() {
  handleWiFiButton();
  unsigned long now = millis();

  // No sleeping while the access point is up. It times out 5 minutes after it started
  // or after the last sign of a connected client.
  if (_apActive) {
    if (_mppt._webServer && _mppt._webServer->isClientConnected()) {
      _apLastActivity = now;
    }
    if (now - _apLastActivity >= WIFI_AP_TIMEOUT_MS) {
      Serial.println("Power save: Wi-Fi timeout, access point off");
      stopAccessPoint();
    }
    return;
  }

  if (!_enabled) return;

  const uint32_t windowMs = (uint32_t)(_inDeepCycle ? _deepWakeS : _awakeS) * 1000UL;
  if (now - _awakeStart < windowMs) return;

  // Never sleep in the middle of a measurement that has FORCE_IBATDIS switched on
  if (!_mppt.api.isMeasurementIdle()) return;

  _mppt.api.refreshSnapshot();
  const float soc = _mppt.api.getActualBatterySOC();

  if (soc < _socThreshold) {
    Serial.printf("Power save: SOC %.1f%% < %.0f%%, deep sleep for %u min\n", soc, _socThreshold, _deepSleepMin);
    enterDeepSleep((uint32_t)_deepSleepMin * 60000UL);
  }

  _inDeepCycle = false;
  Serial.printf("Power save: SOC %.1f%%, light sleep for %u s\n", soc, _lightSleepS);
  enterLightSleep((uint32_t)_lightSleepS * 1000UL);
  _awakeStart = millis();
}

void ModbeeMpptPowerSave::handleWiFiButton() {
  // Debounced press-and-release
  static unsigned long lastPressTime = 0;
  static bool lastButtonState = false;
  bool buttonState = digitalRead(WIFI_BUTTON_PIN) == HIGH;
  if (buttonState && !lastButtonState) {
    lastPressTime = millis();
  }
  if (!buttonState && lastButtonState && millis() - lastPressTime > 50) {
    Serial.println("WIFI button: starting access point");
    startAccessPoint();
  }
  lastButtonState = buttonState;
}

void ModbeeMpptPowerSave::startAccessPoint() {
  _apLastActivity = millis();
  _inDeepCycle = false;
  if (_apActive) return;
  setCpuFrequencyMhz(160);
  if (!_mppt._webServer) {
    _mppt.initWebServer();
  }
  if (_mppt._webServer) {
    _mppt._webServer->startWiFi();
  }
  _apActive = true;
}

void ModbeeMpptPowerSave::stopAccessPoint() {
  disableWiFi();
  _awakeStart = millis();   // the sleep cycle starts from here
}

void ModbeeMpptPowerSave::disableWiFi() {
  if (_mppt._webServer) {
    _mppt._webServer->stopWiFi();
  }
  WiFi.mode(WIFI_OFF);
  setCpuFrequencyMhz(80);
  _apActive = false;
}

void ModbeeMpptPowerSave::disableBluetooth() {
  btStop();
}

void ModbeeMpptPowerSave::ledOff() {
  if (_mppt._ledsInitialized && _mppt._leds) {
    _mppt._leds[0] = CRGB::Black;
    FastLED.show();
  }
}

void ModbeeMpptPowerSave::enterLightSleep(uint32_t ms) {
  ledOff();
  _mppt._bq25798.setForceBattDischarge(false);
  _mppt.api.adcSleep();
  Serial.flush();

  esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000ULL);
  gpio_wakeup_enable((gpio_num_t)WIFI_BUTTON_PIN, GPIO_INTR_HIGH_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_light_sleep_start();

  const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  gpio_wakeup_disable((gpio_num_t)WIFI_BUTTON_PIN);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);

  // Fresh readings before anything uses them
  _mppt.api.adcWake();
  _mppt.api.refreshSnapshot();

  if (cause == ESP_SLEEP_WAKEUP_GPIO) {
    Serial.println("Woken by WIFI button: starting access point");
    startAccessPoint();
  }
}

void ModbeeMpptPowerSave::enterDeepSleep(uint32_t ms) {
  ledOff();
  _mppt._bq25798.setForceBattDischarge(false);
  _mppt.statsLog.saveStatsFromAPI();   // RAM is lost in deep sleep
  _mppt.api.adcSleep();
  disableWiFi();
  rtcDeepSleepCount++;

  // Hold the WS2812B data line low so the LED cannot pick up noise and light up
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, LOW);
  gpio_hold_en((gpio_num_t)STATUS_LED_PIN);
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
  gpio_deep_sleep_hold_en();
#endif

  esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000ULL);
  if (esp_deep_sleep_enable_gpio_wakeup(1ULL << WIFI_BUTTON_PIN, ESP_GPIO_WAKEUP_GPIO_HIGH) != ESP_OK) {
    Serial.println("WARNING: WIFI button cannot wake deep sleep");
  }
  Serial.flush();
  esp_deep_sleep_start();
}
