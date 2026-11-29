#include "ModbeeMpptGlobal.h"
#include "ModbeeMPPT.h"

ModbeeMPPT modbeeMPPT;

unsigned long lastReadTime = 0;
const unsigned long readInterval = 2000;

void setup() {
  Serial.begin(115200);

  // Find out why we started (power-on, deep-sleep timer or WIFI button) before anything else
  modbeeMPPT.powerSave.earlyInit();
  const bool quickWake = modbeeMPPT.powerSave.isQuickWake();
  if (!quickWake) {
    delay(500); // Allow time for the serial monitor to open (skipped on deep-sleep check wakes)
  }

  Serial.println(quickWake ? "=== ModBee MPPT Charger (deep-sleep check) ===" : "=== ModBee MPPT Charger ===");

  // Initialize LEDs
  modbeeMPPT.initializeLEDs();

  // Initialize ModbeeMPPT (handles I2C, BQ25798, and configuration)
  if (modbeeMPPT.begin()) {
    Serial.println("MPPT controller initialized");
  } else {
    Serial.println("ERROR: MPPT controller initialization failed, check the serial log above");
  }

  // Initialize the web server; the Wi-Fi AP starts unless this is a deep-sleep check wake
  // or a flat-battery boot (the WIFI button starts it in both cases)
  modbeeMPPT.initWebServer();
}

void loop() {
  unsigned long currentTime = millis();

  // Periodic battery detection, charger management, LED updates, web server and power save
  modbeeMPPT.loop();

  // Print status every 2 seconds
  if (currentTime - lastReadTime >= readInterval) {
    lastReadTime = currentTime;

    modbeeMPPT.printQuickStatus();          // Essential status only

    // Other serial output options:
    // modbeeMPPT.printStatus();            // Complete status
    // modbeeMPPT.printPowerMeasurements(); // Power readings only
    // modbeeMPPT.printConfiguration();     // Configuration only
    // modbeeMPPT.printFaults();            // Fault status only
    // modbeeMPPT.printRegisterDebug();     // Raw register analysis
  }
}
