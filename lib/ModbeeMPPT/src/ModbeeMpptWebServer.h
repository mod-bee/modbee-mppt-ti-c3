/*!
 * @file ModbeeMpptWebServer.h
 *
 * @brief Web server interface for ModbeeMPPT (Wi-Fi AP, captive portal DNS, WebSocket)
 *
 * WebSocket events arrive on the AsyncTCP task. They are queued and handled from
 * ModbeeMPPT::loop(), so all charger (I2C) and LittleFS access happens on one task.
 */

#ifndef MODBEE_MPPT_WEBSERVER_H
#define MODBEE_MPPT_WEBSERVER_H

#include "ModbeeMpptGlobal.h"
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <DNSServer.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <deque>

// WiFi Configuration
#define WIFI_SSID "ModbeeMPPT"
#define WIFI_PASSWORD ""  // Open network

// DNS Configuration
#define DNS_PORT 53

// Most WebSocket clients kept open at once (oldest closed first)
#define MODBEE_WS_MAX_CLIENTS 4
// Most queued WebSocket commands; extra commands are dropped
#define MODBEE_WS_QUEUE_MAX 8

class ModbeeMpptWebServer {
public:
  ModbeeMpptWebServer(class ModbeeMPPT& mppt);

  // Server management
  bool begin();
  void loop();      // call from the main loop: handles queued commands, broadcasts data
  void stop();

  // WiFi management (called by the power-save module)
  bool startWiFi();
  void stopWiFi();
  bool isClientConnected() const { return _clientConnected; }
  bool isWiFiActive() const { return _wifiActive; }

  // Data broadcasting
  void broadcastData();
  void broadcastSettings();

private:
  class ModbeeMPPT& _mppt;

  // Server components
  AsyncWebServer _server;
  AsyncWebSocket _webSocket;
  DNSServer _dnsServer;

  // State management
  bool _wifiActive;
  bool _clientConnected;
  bool _serverStarted;
  unsigned long _lastBroadcast;

  // Commands queued from the AsyncTCP task
  struct PendingCommand {
    uint32_t clientId;
    String text;
  };
  std::deque<PendingCommand> _queue;
  SemaphoreHandle_t _queueMutex;
  void enqueue(uint32_t clientId, const String& text);
  bool dequeue(PendingCommand& out);

  void onWebSocketEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
                        AwsEventType type, void *arg, uint8_t *data, size_t len);

  // WebSocket command handlers (main loop only)
  void handleCommand(uint32_t clientId, const String& message);
  void sendTo(uint32_t clientId, const String& payload);
  void saveSettings(uint32_t clientId, JsonVariantConst settings);
  void resetDefaults(uint32_t clientId);
  void sendStatus(uint32_t clientId, bool success, const String& message);

  // Payload builders
  String getSystemData();
  String getSettingsData();
  String getDebugData();
};

#endif // MODBEE_MPPT_WEBSERVER_H
