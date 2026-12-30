#include <Arduino.h>
#include <LittleFS.h>

#include "state/player_state.h"
#include "state/state_storage.h"
#include "storage/ota_access.h"
#include "storage/ota_progress.h"
#include "audio/audio_player.h"
#include "artwork/artwork_cache.h"
#include "config/app_config.h"
#include "display/display.h"
#include "web/web_server.h"
#include "wifi/wifi_manager.h"
#include "stations/station_manager.h"
#include "mqtt/mqtt_controller.h"
#include "input/input_controller.h"
#include "led/status_led.h"
#include "config/logging.h"
#include "diagnostics/runtime_probe.h"

#include <esp_system.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include <time.h>

AudioPlayer audioPlayer;

static void* mbedtlsPsramCalloc(size_t count, size_t size) {
  if (psramFound()) {
    void* ptr = heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ptr) return ptr;
  }
  return heap_caps_calloc(count, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void mbedtlsPsramFree(void* ptr) {
  heap_caps_free(ptr);
}

static void configureTlsMemory() {
  int result = mbedtls_platform_set_calloc_free(mbedtlsPsramCalloc, mbedtlsPsramFree);
  Serial.printf("[setup] TLS allocator: %s, PSRAM free=%u\n",
                result == 0 ? "PSRAM preferred" : "default",
                static_cast<unsigned>(ESP.getFreePsram()));
}

static void configureLocalTime() {
  static bool configured = false;
  if (configured) return;

  AppConfig& config = AppConfig::instance();
  config.applyTimeZone();
  configTzTime(config.timeZone.c_str(), "pool.ntp.org", "time.nist.gov");
  configured = true;
}

static void startRadioServices();

void setup() {
#if SIMPLE_RADIO_RUNTIME_DIAGNOSTICS
  RuntimeProbe::begin();
#endif
  Serial.begin(115200);
  delay(200);

  Serial.println("RESET REASON:");
  Serial.println(esp_reset_reason());

#if CONFIG_SPIRAM_USE_MALLOC && CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL > 512
  // The S3 framework prefers internal RAM for ordinary allocations up to
  // 4096 bytes. Route medium buffers to PSRAM first so TLS and the image
  // decoder can still obtain contiguous internal blocks during playback.
  // Explicit DMA/internal allocations and the album safety limits stay intact.
  if (psramFound()) heap_caps_malloc_extmem_enable(512);
#endif
  configureTlsMemory();

  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed!");
  }

  AppConfig::instance().load();
  StatusLed::instance().begin();
  Display& display = Display::instance();
  display.begin();
  display.showBootProgress(10);
  ArtworkCache::instance().begin();
  display.showBootProgress(20);

  WifiManager& wifi = WifiManager::instance();
  display.showBootProgress(30);
  wifi.begin();
  webServerBegin();

  if (wifi.mode() == WifiRunMode::STA_OK) startRadioServices();

  display.showBootProgress(100);
  display.finishBoot();
}

static void startRadioServices() {
  Display& display = Display::instance();
  Serial.println("[setup] STA ready");
  display.showBootProgress(55);
  configureLocalTime();
  Serial.println("[setup] time configured");
  display.showBootProgress(62);
  StationManager::instance().begin();
  Serial.println("[setup] stations loaded");
  display.showBootProgress(70);
  StateStorage::instance().load();
  Serial.println("[setup] state loaded");
  display.showBootProgress(84);
  MqttController::instance().begin();
  Serial.println("[setup] mqtt started");
  display.showBootProgress(89);
  InputController::instance().begin();
  Serial.println("[setup] input started");
  display.showBootProgress(94);
  audioPlayer.begin();
  Serial.println("[setup] audio started");
  display.showBootProgress(98);
  webServerRadioReady();
  broadcastState();
  Serial.println("[setup] initial state broadcast");
}

void loop() {
 if (OtaProgress::holding()) {
   // Keep the task-creation fallbacks working even while LittleFS is unmounted.
   audioPlayer.serviceUpdate();
   Display::instance().serviceUpdate();
   if (OtaProgress::current() == OtaProgress::Complete) processRebootRequest();
   vTaskDelay(pdMS_TO_TICKS(10));
   return;
 }
 OtaAccess::Session storage;
 if (!storage) { vTaskDelay(pdMS_TO_TICKS(10)); return; }
 SR_PERF_SPAN(MainLoop);
 WifiManager& wifi = WifiManager::instance();
 const bool configuring = wifi.mode() == WifiRunMode::AP_CONFIG;
 const bool wifiChanged = wifi.loop();
 if (wifi.mode() == WifiRunMode::STA_OK) {
    if (configuring) startRadioServices();
    audioPlayer.loop();
    webServerLoop();
    ArtworkCache::instance().loop();
    MqttController::instance().loop();
    InputController::instance().loop();
    if (playerStateDirty) {
      playerStateDirty = false;
      broadcastState();
    }
    if (wifiChanged) {
      broadcastState(true);
    }
  }
  Display::instance().tick();
  StatusLed::instance().loop();
  vTaskDelay(1);
}
