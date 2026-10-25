#include "ModbeeMpptGlobal.h"
#include "ModbeeMPPT.h"

ModbeeMPPT modbeeMPPT;

unsigned long lastReadTime = 0;
const unsigned long readInterval = 2000;

void setup() {
  Serial.begin(115200);
  delay(500); // Allow time for the serial monitor to open

  Serial.println("=== ModBee MPPT Charger ===");

  // Initialize LEDs
  modbeeMPPT.initializeLEDs();

  // Initialize ModbeeMPPT (handles I2C, BQ25798, and configuration)
  if (modbeeMPPT.begin()) {
    Serial.println("MPPT controller initialized");
  } else {
    Serial.println("ERROR: MPPT controller initialization failed, check the serial log above");
  }

  // Initialize and enable web server (WiFi AP, DNS, WebSocket)
  modbeeMPPT.initWebServer();
}

void loop() {
  unsigned long currentTime = millis();

  // Periodic battery detection, charger management, LED updates and web server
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
