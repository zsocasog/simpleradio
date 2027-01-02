#include "wifi_manager.h"

#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <mdns.h>
#include <esp_mac.h>
#include "discovery_link.h"
#include "discovery_groups.h"
#include <LittleFS.h>
#include <WiFi.h>
#include <atomic>

#include "../storage/atomic_file.h"
#include "../storage/read_only_file.h"

#include "../display/display.h"
#include "../display/display_presenter.h"
#include "../config/app_config.h"
#include "../config/logging.h"
#include "../i18n/i18n.h"
#include "../state/player_state.h"

static const char* WIFI_FILE = "/wifi.json";

struct WifiCred {
  String ssid;
  String pass;
};

static WifiCred creds[5];
static size_t credCount = 0;
static unsigned long lastReconnect = 0;
// The Arduino network stack has a 32-byte hostname buffer including the NUL.
static char automaticName[32], savedName[32];
static portMUX_TYPE hostnameMux = portMUX_INITIALIZER_UNLOCKED;
static std::atomic<bool> mdnsStarted{false};
static std::atomic<bool> discoveryLinkLost{false}, discoveryAddressChanged{false};
static uint32_t discoveryAddress = 0;
static uint32_t lastMdnsAttempt = 0;

// Requests run on AsyncTCP. The main loop owns association, flash writes and
// the AP-to-station handoff. Publishing the phase transfers the pending data.
enum class PortalPhase { Off, Idle, Queued, Connecting, Connected, JoinFailed, SaveFailed };
static std::atomic<PortalPhase> portalPhase{PortalPhase::Off};
static std::atomic<uint32_t> portalAddress{0};
static std::atomic<uint32_t> acknowledgedAddress{0};
// One public, per-boot identifier for both the setup handoff and name checks.
static String probeId;
static WifiCred pendingNetwork;
static String pendingHostname;
static const I18n::Pack* pendingLanguage = nullptr;
static uint32_t phaseStarted = 0;

static bool acceptingNetwork(PortalPhase phase) {
  return phase == PortalPhase::Idle || phase == PortalPhase::JoinFailed || phase == PortalPhase::SaveFailed;
}

#if defined(SIMPLE_RADIO_FIXED_WIFI)
static const char* FIXED_WIFI_SSID = WIFI_TEST_SSID;
static const char* FIXED_WIFI_PASS = WIFI_TEST_PASS;
#endif

WifiManager& WifiManager::instance() {
  static WifiManager w;
  return w;
}

WifiRunMode WifiManager::mode() const {
  return _mode;
}

uint32_t WifiManager::setupLanAddress() const {
  return portalPhase.load() == PortalPhase::Connected ? portalAddress.load() : 0;
}

void WifiManager::acknowledgeSetupAddress(uint32_t address) {
  if (address && address == setupLanAddress()) acknowledgedAddress = address;
}

static bool setupApRequest(AsyncWebServerRequest* request) {
  return portalPhase.load() != PortalPhase::Off && request->client()->localIP() == WiFi.softAPIP();
}

bool WifiManager::validHostname(const String& name) {
  if (name.length() > 31 || name.startsWith("-") || name.endsWith("-")) return false;
  for (size_t i = 0; i < name.length(); ++i) {
    const char c = name[i];
    if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '-') return false;
  }
  return true; // Empty selects the device-specific default.
}

const char* WifiManager::defaultHostname() const { return automaticName; }
const String& WifiManager::addressProbeId() const { return probeId; }
bool WifiManager::discoveryReady() const { return mdnsStarted.load(); }

String WifiManager::hostname() const {
  char copy[sizeof(savedName)];
  portENTER_CRITICAL(&hostnameMux);
  memcpy(copy, savedName, sizeof(copy));
  portEXIT_CRITICAL(&hostnameMux);
  return String(copy);
}

static void rememberHostname(const String& name) {
  portENTER_CRITICAL(&hostnameMux);
  strlcpy(savedName, name.c_str(), sizeof(savedName));
  portEXIT_CRITICAL(&hostnameMux);
}

static void stopDiscovery() {
  DiscoveryGroups::reset(millis());
  if (mdnsStarted.exchange(false)) MDNS.end();
  discoveryAddress = 0;
  lastMdnsAttempt = 0;
}

static void startDiscovery() {
  const uint32_t address = uint32_t(WiFi.localIP());
  if (!WiFi.isConnected() || !address) return;
  lastMdnsAttempt = millis();
  DiscoveryGroups::reset(lastMdnsAttempt);
  DiscoveryLink::prepare();
  const String name = WifiManager::instance().hostname();
  mdnsStarted = MDNS.begin(name) && MDNS.addService("http", "tcp", 80);
  if (mdnsStarted) discoveryAddress = address;
  else MDNS.end();
}

bool WifiManager::saveHostname(const String& name) {
  if (!validHostname(name)) return false;
  String next = name.length() ? name : String(defaultHostname());
  next.toLowerCase();
  if (next == hostname()) {
    // Saving the same name is a deliberate retry. Rejoin the multicast
    // group without writing flash or reconnecting the Wi-Fi station.
    stopDiscovery();
    startDiscovery();
    return true;
  }
  JsonDocument stored, doc;
  if (readJsonWithBackup(WIFI_FILE, stored)) {
    JsonArrayConst networks = stored.is<JsonArray>() ? stored.as<JsonArrayConst>() : stored["networks"].as<JsonArrayConst>();
    if (networks.isNull() || !doc["networks"].set(networks)) return false;
  } else {
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), WIFI_FILE) || ReadOnlyStorage::exists(LittleFS.mountpoint(), "/wifi.json.bak")) return false;
    doc["networks"].to<JsonArray>();
  }
  doc["hostname"] = next;
  if (doc.overflowed() || !writeJsonAtomic(WIFI_FILE, doc)) return false;
  const bool running = mdnsStarted.exchange(false);
  rememberHostname(next);
  WiFi.setHostname(next.c_str());
  WiFi.STA.setHostname(next.c_str()); // Advertise to DHCP at its next negotiation.
  // Keep the existing multicast membership on rename. ESPmDNS has no
  // rename wrapper, but the underlying responder can update its records.
  if (running && WiFi.isConnected() && mdns_hostname_set(next.c_str()) == ESP_OK) {
    mdnsStarted = true;
  } else {
    if (running) MDNS.end();
    startDiscovery();
  }
  return true;
}

bool WifiManager::matchesSetupHandoff(const String& id) const {
  return probeId.length() && id == probeId;
}

bool WifiManager::loadCredentials() {
  JsonDocument doc;
  if (!readJsonWithBackup(WIFI_FILE, doc)) return false;
  JsonArray networks = doc.is<JsonArray>() ? doc.as<JsonArray>() : doc["networks"].as<JsonArray>();
  if (networks.isNull()) return false;
  if (doc.is<JsonObject>()) {
    String name = doc["hostname"] | "";
    if (name.length() && validHostname(name)) { name.toLowerCase(); rememberHostname(name); }
  }

  credCount = 0;
  for (JsonObject obj : networks) {
    if (credCount >= 5) break;
    creds[credCount++] = {
      obj["ssid"].as<String>(),
      obj["pass"].as<String>()
    };
  }

  Serial.printf("Loaded %u WiFi credential(s)\n", static_cast<unsigned>(credCount));
  return credCount > 0;
}

static bool tryNetwork(const char* ssid, const char* pass) {
  if (!ssid[0]) return false;
  Serial.printf("Connecting to WiFi: %s\n", ssid);
  WiFi.begin(ssid, pass);
  const unsigned long start = millis();
  while (millis() - start < 8000) {
    if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid && uint32_t(WiFi.localIP()) != 0) {
      WiFi.setAutoReconnect(true);
      Serial.print("WiFi connected, IP: ");
      Serial.println(WiFi.localIP());
      return true;
    }
    delay(200);
  }
  WiFi.disconnect(false);
  delay(200);
  return false;
}

void WifiManager::startConfigPortal() {
  WiFi.persistent(false);
  WiFi.disconnect(false);
  delay(100);
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_AP_STA);
  portalPhase = PortalPhase::Idle;
  WiFi.softAP("ESP32-WebRadio");

  IPAddress ip = WiFi.softAPIP();
  Serial.print("AP mode started, IP: ");
  Serial.println(ip);

  PlayerState& ps = PlayerState::instance();
  ps.playing = false;
  ps.station = I18n::current().WIFI_SETUP_TITLE;
  ps.artist = I18n::current().WIFI_NO_SAVED_NETWORK;
  ps.title = I18n::current().WIFI_CONNECT_PROMPT;
  ps.bitrate = ip.toString();
  Display::instance().render(DisplayPresenter::build(ps));
}

void WifiManager::registerSetupRoutes(AsyncWebServer& wifiServer) {
  if (_mode != WifiRunMode::AP_CONFIG) return;
  wifiServer.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    r->send(LittleFS, "/wifi.html", "text/html");
  }).setFilter(setupApRequest);

  wifiServer.on("/scan", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!acceptingNetwork(portalPhase.load())) { r->send(409); return; }
    const bool details = r->hasParam("details");
    int count = WiFi.scanComplete();
    if (!details) {
      // Keep the original array-of-names contract for older setup clients.
      count = WiFi.scanNetworks();
    } else if (r->hasParam("fresh") && count != WIFI_SCAN_RUNNING) {
      count = WiFi.scanNetworks(true);
    }
    if (count == WIFI_SCAN_RUNNING) { r->send(202, "application/json", "[]"); return; }
    if (count < 0) { r->send(503, "application/json", "[]"); return; }
    JsonDocument doc;
    JsonArray networks = doc.to<JsonArray>();
    for (int i = 0; i < count; ++i) {
      String ssid = WiFi.SSID(i);
      if (!ssid.length()) continue;
      if (details) {
        JsonObject network = networks.add<JsonObject>();
        network["ssid"] = ssid;
        network["rssi"] = WiFi.RSSI(i);
        network["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
      } else {
        networks.add(ssid);
      }
    }
    String out;
    serializeJson(doc, out);
    r->send(200, "application/json", out);
  }).setFilter(setupApRequest);

  wifiServer.on("/save", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!acceptingNetwork(portalPhase.load()) || WiFi.scanComplete() == WIFI_SCAN_RUNNING) {
      r->send(409); return;
    }
    String ssid = r->hasParam("ssid", true) ? r->getParam("ssid", true)->value() : "";
    String pass = r->hasParam("pass", true) ? r->getParam("pass", true)->value() : "";
    if (!ssid.length() || ssid.length() > 32 || pass.length() > 64) { r->send(400); return; }
    String name = r->hasParam("hostname", true) ? r->getParam("hostname", true)->value() : WifiManager::instance().hostname();
    if (!WifiManager::validHostname(name)) { r->send(400); return; }
    const auto* langParam = r->getParam("language", true);
    const auto* language = langParam ? I18n::find(langParam->value().c_str()) : nullptr;
    if (langParam && !language) { r->send(400); return; }
    name.toLowerCase();
    pendingLanguage = language;
    pendingHostname = name.length() ? name : String(automaticName);
    pendingNetwork = {ssid, pass};
    portalPhase = PortalPhase::Queued;
    r->send(202, "application/json", "{\"state\":\"connecting\"}");
  }).setFilter(setupApRequest);

  wifiServer.on("/setup/status", HTTP_GET, [](AsyncWebServerRequest* r) {
    JsonDocument doc;
    const AppConfig& config = AppConfig::instance();
    AppConfig::writeLanguageOptions(doc);
    doc["themeAccent"] = config.themeAccent;
    doc["hostname"] = WifiManager::instance().hostname();
    doc["defaultHostname"] = automaticName;
    if (config.themeAccent == "custom") doc["themeCustomColor"] = config.themeCustomColor;
    switch (portalPhase.load()) {
      case PortalPhase::Connected:
        doc["state"] = "connected";
        doc["ip"] = IPAddress(portalAddress.load()).toString();
        doc["ssid"] = WiFi.SSID();
        doc["id"] = probeId;
        break;
      case PortalPhase::Queued:
      case PortalPhase::Connecting: doc["state"] = "connecting"; break;
      case PortalPhase::JoinFailed: doc["state"] = "join_failed"; break;
      case PortalPhase::SaveFailed: doc["state"] = "save_failed"; break;
      default: doc["state"] = "idle"; break;
    }
    String body;
    serializeJson(doc, body);
    auto* response = r->beginResponse(200, "application/json", body);
    response->addHeader("Cache-Control", "no-store");
    r->send(response);
  }).setFilter(setupApRequest);
  wifiServer.on("/setup/finish", HTTP_POST, [](AsyncWebServerRequest* r) {
    IPAddress received;
    if (portalPhase != PortalPhase::Connected || !r->hasParam("ip", true) ||
        !received.fromString(r->getParam("ip", true)->value()) || uint32_t(received) != portalAddress.load()) {
      r->send(409); return;
    }
    acknowledgedAddress = uint32_t(received);
    r->send(204);
  }).setFilter(setupApRequest);

  wifiServer.on("/i18n.js", HTTP_GET, [](AsyncWebServerRequest* r) {
    const auto* langParam = r->getParam("lang");
    const auto* pack = langParam ? I18n::find(langParam->value().c_str()) : nullptr;
    if (langParam && !pack) { r->send(404); return; }
    auto* reply = r->beginResponse(LittleFS, pack ? pack->webPath : I18n::dictionaryPath(), "application/javascript");
    reply->addHeader("Cache-Control", "no-store");
    r->send(reply);
  }).setFilter(setupApRequest);
  for (const char* asset : {"/wifi.css", "/wifi.js", "/theme.js", "/i18n-catalog.js", "/favicon.svg", "/icons.svg"}) {
    wifiServer.serveStatic(asset, LittleFS, asset).setFilter(setupApRequest);
  }
}

void WifiManager::begin() {
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(automaticName, sizeof(automaticName), "simpleradio-%02x%02x%02x", mac[3], mac[4], mac[5]);
  probeId = String(esp_random(), HEX);
  rememberHostname(automaticName);
  loadCredentials();
  WiFi.setHostname(hostname().c_str());
  WiFi.persistent(false);
  // A fast reconnect can happen entirely between loop() calls. The event
  // task only sets flags, all responder changes stay in the main loop.
  WiFi.onEvent([](arduino_event_id_t event) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED || event == ARDUINO_EVENT_WIFI_STA_LOST_IP)
      discoveryLinkLost = true;
    if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) discoveryAddressChanged = true;
  });
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(false);
  bool joined = false;
#if defined(SIMPLE_RADIO_FIXED_WIFI)
  joined = tryNetwork(FIXED_WIFI_SSID, FIXED_WIFI_PASS);
#endif
  for (size_t i = 0; !joined && i < credCount; ++i) {
#if defined(SIMPLE_RADIO_FIXED_WIFI)
    if (creds[i].ssid == FIXED_WIFI_SSID && creds[i].pass == FIXED_WIFI_PASS) continue;
#endif
    joined = tryNetwork(creds[i].ssid.c_str(), creds[i].pass.c_str());
  }
  if (joined) {
    _mode = WifiRunMode::STA_OK;
    _lastConnected = true;
    return;
  }

  _mode = WifiRunMode::AP_CONFIG;
  startConfigPortal();
}

bool WifiManager::isConnected() const {
  return WiFi.status() == WL_CONNECTED;
}

static bool saveJoinedNetwork() {
  JsonDocument doc;
  doc["hostname"] = pendingHostname;
  JsonArray networks = doc["networks"].to<JsonArray>();
  auto add = [&](const WifiCred& network) {
    auto entry = networks.add<JsonObject>();
    entry["ssid"] = network.ssid;
    entry["pass"] = network.pass;
  };
  add(pendingNetwork);
  for (size_t i = 0; i < credCount && networks.size() < 5; ++i) {
    if (creds[i].ssid != pendingNetwork.ssid) add(creds[i]);
  }
  return !doc.overflowed() && writeJsonAtomic(WIFI_FILE, doc);
}

static bool advancePortal() {
  const uint32_t now = millis();
  switch (portalPhase.load()) {
    case PortalPhase::Queued:
      phaseStarted = now;
      WiFi.setHostname(pendingHostname.c_str());
      WiFi.STA.setHostname(pendingHostname.c_str());
      WiFi.begin(pendingNetwork.ssid.c_str(), pendingNetwork.pass.c_str());
      portalPhase = PortalPhase::Connecting;
      break;
    case PortalPhase::Connecting: {
      const IPAddress address = WiFi.localIP();
      if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == pendingNetwork.ssid && uint32_t(address) != 0) {
        // Persist the language before credentials can make the next boot leave setup.
        const bool saved = (!pendingLanguage || AppConfig::instance().saveLanguage(*pendingLanguage)) && saveJoinedNetwork();
        pendingNetwork.pass = "";
        if (!saved) {
          WiFi.disconnect(false);
          portalPhase = PortalPhase::SaveFailed;
          break;
        }
        rememberHostname(pendingHostname);
        acknowledgedAddress = 0;
        portalAddress = uint32_t(address);
        phaseStarted = now;
        portalPhase = PortalPhase::Connected;
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      } else if (now - phaseStarted >= 25000) {
        WiFi.disconnect(false);
        pendingNetwork.pass = "";
        portalPhase = PortalPhase::JoinFailed;
      }
      break;
    }
    case PortalPhase::Connected: {
      const IPAddress current = WiFi.localIP();
      if (WiFi.status() != WL_CONNECTED || !uint32_t(current)) {
        portalPhase = PortalPhase::JoinFailed;
        acknowledgedAddress = 0;
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
        break;
      }
      if (uint32_t(current) != portalAddress.load()) {
        acknowledgedAddress = 0;
        portalAddress = uint32_t(current);
        phaseStarted = now;
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
      // Give the browser time to receive the LAN address. Continue unattended
      // too, in case the phone left the setup network during the channel change.
      if (acknowledgedAddress.load() != uint32_t(current) && now - phaseStarted < 75000) break;
      if (!WiFi.mode(WIFI_STA)) break;
      WiFi.setSleep(false);
      WiFi.setAutoReconnect(true);
      PlayerState::instance().clearStation(false);
      portalPhase = PortalPhase::Off;
      return true;
    }
    default: break;
  }
  return false;
}

bool WifiManager::loop() {
  if (_mode == WifiRunMode::AP_CONFIG) {
    if (!advancePortal()) return false;
    _mode = WifiRunMode::STA_OK;
    _lastConnected = isConnected();
    return true;
  }

  bool connected = isConnected();
  bool changed = connected != _lastConnected;
  if (changed) {
    _lastConnected = connected;
    if (connected) {
      Serial.printf("[wifi] reconnected: %s, IP=%s\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
    } else {
      Serial.println("[wifi] connection lost, automatic reconnect active");
    }
  }

  const bool lost = discoveryLinkLost.exchange(false);
  const bool newLease = discoveryAddressChanged.exchange(false);
  if (lost || (newLease && discoveryAddress != uint32_t(WiFi.localIP()))) stopDiscovery();
  if (connected && !mdnsStarted && (!lastMdnsAttempt || millis() - lastMdnsAttempt >= 30000)) startDiscovery();
  if (connected && mdnsStarted) DiscoveryGroups::poll(millis());
  if (!connected) {
    if (mdnsStarted) stopDiscovery();
    handleReconnect();
  }
  return changed;
}

void WifiManager::handleReconnect() {
  if (millis() - lastReconnect < 5000) return;
  lastReconnect = millis();

  Serial.println("[wifi] reconnect attempt");
  WiFi.reconnect();
}
