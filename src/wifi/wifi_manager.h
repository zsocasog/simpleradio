#pragma once
#include <Arduino.h>
class AsyncWebServer;

enum class WifiRunMode {
  STA_OK,
  AP_CONFIG
};

class WifiManager {
public:
    static WifiManager& instance();
    void begin();
    bool loop();
    bool isConnected() const;
    WifiRunMode mode() const;
    void registerSetupRoutes(AsyncWebServer& server);
    uint32_t setupLanAddress() const;
    void acknowledgeSetupAddress(uint32_t address);
    bool matchesSetupHandoff(const String& id) const;
    const String& addressProbeId() const;
    String hostname() const;
    bool discoveryReady() const;
    const char* defaultHostname() const;
    static bool validHostname(const String& name);
    bool saveHostname(const String& name);

private:
    WifiManager() = default;
    bool loadCredentials();
    void startConfigPortal();
    void handleReconnect();

    WifiRunMode _mode = WifiRunMode::AP_CONFIG;
    bool _lastConnected = false;
    
};
