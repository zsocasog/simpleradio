#include "artwork_cache.h"
#include "artwork_http.h"
#include "artwork_release_rank.h"
#include "artwork_shared_single.h"
#include "album_art_store.h"
#include "artwork_memory_gate.h"
#include "artwork_revision.h"
#include "web_image.h"
#include "lcd_thumbnail_ram.h"
#include "station_logo_policy.h"
#include "lcd_image_policy.h"
#include "artwork_title_match.h"
#include "artwork_title_cleanup.h"
#include "wikipedia_artwork.h"
#include "artwork_soundtrack_match.h"
#include "artwork_track_parts.h"
#include "artwork_credit_policy.h"
#include "artwork_http_policy.h"
#include "ram_work_priority.h"
#include "artwork_json.h"
#include "artwork_json_reader.h"
#include "picker_logo_loader.h"
#include "../config/diagnostics.h"
#include "../storage/read_only_file.h"
#include "../diagnostics/runtime_probe.h"

#include <Arduino.h>
#include "../audio/spectrum_log.h"
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "../storage/ota_access.h"
#include <LovyanGFX.hpp>
#include <esp_heap_caps.h>
#include <freertos/queue.h>
#include <mbedtls/base64.h>
#include <algorithm>
#include <ctype.h>
#include <math.h>
#include <WiFi.h>
#include <new>
#include <stdarg.h>
#include <stdio.h>

#include "../display/display.h"
#include "../display/display_presenter.h"
#include "../state/player_state.h"
#include "../stations/station_manager.h"
#include "../config/app_config.h"
#include "../config/hardware_config.h"
// Preserve unconditional artwork diagnostics without letting USB stall main,
// image preparation or networking. Serial initialization is setup-only.
class ArtworkTraceSerial {
public:
  void begin(unsigned long baud) { Serial.begin(baud); SpectrumLog::begin(); }
  int printf(const char* format, ...) {
    char message[256];
    va_list args;
    va_start(args, format);
    const int length = vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    SpectrumLog::postEvent(message);
    return length;
  }
};
static ArtworkTraceSerial artworkTraceSerial;
#include "../config/logging.h"
#include "../web/web_server.h"

static constexpr size_t MAX_ARTWORK_BYTES = 384 * 1024;
static constexpr size_t MAX_EMBEDDED_SEGMENTS = 8;
static constexpr size_t MAX_CACHE_BYTES = 5632 * 1024;
static constexpr size_t TARGET_CACHE_BYTES = 5120 * 1024;
static constexpr size_t MIN_FS_FREE_BYTES = 384 * 1024;
static constexpr unsigned long RETRY_MS = 60000;
static constexpr unsigned long MISSING_ARTWORK_RETRY_MS = 30000;
static constexpr unsigned long THUMBNAIL_RETRY_MS = 60000;
static constexpr unsigned long PREWARM_IDLE_SPACING_MS = 3000;
static constexpr unsigned long ARTWORK_STARTUP_GRACE_MS = 20000;
static constexpr unsigned long PREWARM_FAILURE_RETRY_MS = 30000;
static constexpr unsigned long PENDING_PLAYBACK_TIMEOUT_MS = 5000;
static constexpr unsigned long CURRENT_ARTWORK_TLS_GRACE_MS = 5000;
static constexpr unsigned long ALBUM_ART_LOOKUP_BUDGET_MS = AlbumSearchPolicy::LOOKUP_BUDGET_MS;
static constexpr unsigned long ALBUM_ART_IMAGE_BUDGET_MS = AlbumSearchPolicy::IMAGE_BUDGET_MS;
static constexpr unsigned long ALBUM_ART_MISSING_RETRY_MS = 120000;
static constexpr unsigned long ALBUM_ART_START_RETRY_MS = 3000;
static constexpr const char* ALBUM_ART_CACHE_PREFIX = "album:v5:";
static constexpr size_t PREWARM_QUEUE_LIMIT = 160;
static constexpr uint32_t MIN_BUDGETED_HTTP_MS = 500;
// The sent-DMA bridge, FFT and LCD share core 1. An idle worker pinned there
// can run out of wall-clock budget while core 0 still has spare capacity.
// Let FreeRTOS use either core, keeping artwork below audio on BOTH cores.
static constexpr BaseType_t ARTWORK_TASK_CORE = tskNO_AFFINITY;
static constexpr UBaseType_t ARTWORK_TASK_PRIORITY = 0;
static constexpr uint32_t ARTWORK_TASK_STACK_BYTES = 12288;
static constexpr uint16_t LCD_THUMB_BASE_SIZE = 176;
static constexpr uint16_t LCD_THUMB_SIZE_X =
    (LCD_THUMB_BASE_SIZE * DISPLAY_WIDTH + 480 / 2) / 480;
static constexpr uint16_t LCD_THUMB_SIZE_Y =
    (LCD_THUMB_BASE_SIZE * DISPLAY_HEIGHT + 320 / 2) / 320;
static constexpr uint16_t LCD_THUMB_SIZE = LCD_THUMB_SIZE_X < LCD_THUMB_SIZE_Y ? LCD_THUMB_SIZE_X : LCD_THUMB_SIZE_Y;
static constexpr size_t LCD_THUMB_BYTES = 8 + static_cast<size_t>(LCD_THUMB_SIZE) * LCD_THUMB_SIZE * 2;
static constexpr const char* LCD_THUMB_EXT = ".sr565";

static void albumArtTrace(const char* format, ...) {
  if (!RadioDiagnostics::ALBUM_ART_DETAILS && !RadioDiagnostics::basicAlbumArtEvent(format)) return;
  char message[240];
  va_list args;
  va_start(args, format);
  vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  artworkTraceSerial.printf("[album-art] %s\n", message);
}

// The pinned framework already measures task CPU time in microseconds. Query
// only this worker (no task-list allocation or stack scan), once per phase.
// Unsigned subtraction also handles the 32-bit runtime counter wrapping.
static uint32_t artworkTaskCpuUs() {
#if configGENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER
  if (RadioDiagnostics::ALBUM_ART_DETAILS) {
    TaskStatus_t status{};
    vTaskGetInfo(nullptr, &status, pdFALSE, eInvalid);
    return static_cast<uint32_t>(status.ulRunTimeCounter);
  }
#endif
  return 0;
}

// Wall-clock timings include preemption by audio. Keep idle priority/yields;
// record CPU time separately instead of disguising scheduling delays. Each
// scope emits one line, including on failure/cancellation, not one per chunk.
class ArtworkPhaseTrace {
public:
  explicit ArtworkPhaseTrace(const char* phase, bool enabled = true)
      : phase_(phase), enabled_(enabled), startedMs_(millis()), startedCpuUs_(artworkTaskCpuUs()) {}
  ~ArtworkPhaseTrace() {
    if (enabled_) albumArtTrace("timing %s: %lums cpu=%lums%s", phase_,
                               static_cast<unsigned long>(millis() - startedMs_),
                               static_cast<unsigned long>((artworkTaskCpuUs() - startedCpuUs_) / 1000), result_);
  }
  void setResult(const char* result) { result_ = result; }
  ArtworkPhaseTrace(const ArtworkPhaseTrace&) = delete;
  ArtworkPhaseTrace& operator=(const ArtworkPhaseTrace&) = delete;

private:
  const char* phase_;
  const char* result_ = "";
  bool enabled_;
  unsigned long startedMs_;
  uint32_t startedCpuUs_;
};

enum class ArtworkJobKind {
  Url,
  AlbumSearch,
  PickerLogo,
  Embedded,
  Thumbnail,
  BrowserImport,
  CacheStats
};

struct ArtworkDownloadJob {
  ArtworkCache* cache = nullptr;
  ArtworkJobKind kind = ArtworkJobKind::Url;
  bool idlePrewarm = false;
  bool allowSecureFallback = true;
  bool fillFrame = false;
  uint32_t deadlineMs = 0;
  uint32_t albumSearchGeneration = 0;
  String key;
  String url;
  String artist;
  String title;
  std::vector<uint32_t> segments;
};

// One serialized image pipeline already admits only one job at a time. Keep its
// maximum stack in internal DRAM for the lifetime of the radio instead of
// repeatedly finding a 12KB heap block after WiFi/audio have fragmented it.
// Never put the stack in PSRAM: logo jobs can write flash with its cache off.
alignas(16) static StackType_t artworkWorkerStack[ARTWORK_TASK_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t artworkWorkerControl;
static StaticQueue_t artworkQueueControl;
static uint8_t artworkQueueStorage[sizeof(ArtworkDownloadJob*)];
static QueueHandle_t artworkJobQueue = nullptr;
static TaskHandle_t artworkWorkerHandle = nullptr;

struct CacheEntry {
  String path;
  size_t size = 0;
  time_t modified = 0;
};

struct CacheFamily {
  String stem;
  std::vector<CacheEntry> entries;
  size_t size = 0;
  time_t modified = 0;
};

struct IcoEntry {
  uint16_t width = 0;
  uint16_t height = 0;
  uint16_t bitCount = 0;
  uint32_t bytes = 0;
  uint32_t offset = 0;
  bool compressed = false;
};

struct ArtworkImageSize {
  uint16_t width = 0;
  uint16_t height = 0;
};

static uint32_t fnv1a(const String& value) {
  uint32_t hash = 2166136261UL;
  for (size_t i = 0; i < value.length(); ++i) {
    hash ^= static_cast<uint8_t>(value[i]);
    hash *= 16777619UL;
  }
  return hash;
}

static String imgurThumbnailFallbackUrl(const String& url) {
  String lower = url;
  lower.toLowerCase();

  int schemeEnd = lower.indexOf("://");
  if (schemeEnd < 0) return "";

  int hostStart = schemeEnd + 3;
  int pathStart = lower.indexOf('/', hostStart);
  if (pathStart < 0) return "";

  String host = lower.substring(hostStart, pathStart);
  if (host != "i.imgur.com") return "";

  int end = url.length();
  int queryStart = lower.indexOf('?', pathStart);
  if (queryStart >= 0 && queryStart < end) end = queryStart;
  int fragmentStart = lower.indexOf('#', pathStart);
  if (fragmentStart >= 0 && fragmentStart < end) end = fragmentStart;

  String path = url.substring(pathStart, end);
  int slash = path.lastIndexOf('/');
  int dot = path.lastIndexOf('.');
  if (dot <= slash) return "";

  String extension = path.substring(dot + 1);
  extension.toLowerCase();
  if (extension != "png" && extension != "jpg" && extension != "jpeg") return "";

  String stem = path.substring(slash + 1, dot);
  if (stem.length() < 5) return "";

  String normalizedPath = path;
  normalizedPath.toLowerCase();
  if (normalizedPath.endsWith("m.jpg") || normalizedPath.endsWith("m.jpeg")) return "";

  return url.substring(0, pathStart) + "/" + stem + "m.jpg";
}

ArtworkCache& ArtworkCache::instance() {
  static ArtworkCache cache;
  return cache;
}

void ArtworkCache::begin() {
  artworkTraceSerial.begin(115200);
  artworkStartedMs = millis();
  lastArtworkPlaying = false;
  audioConnectionReady = false;
  audioConnectionReadyMs = 0;
  if (!ReadOnlyStorage::directoryExists(LittleFS.mountpoint(), "/cache")) {
    LittleFS.mkdir("/cache");
  }
  if (!resultMutex) {
    resultMutex = xSemaphoreCreateMutex();
  }
  if (!pendingMutex) {
    pendingMutex = xSemaphoreCreateMutex();
  }
  if (!downloadMutex) {
    downloadMutex = xSemaphoreCreateMutex();
  }
  if (!thumbnailMutex) {
    thumbnailMutex = xSemaphoreCreateMutex();
  }
  if (!prewarmMutex) {
    prewarmMutex = xSemaphoreCreateMutex();
  }
  if (!startWorker()) albumArtTrace("search start deferred: image worker unavailable");
  enforceCacheBudget();
  refreshCacheStats(); // Initial value before WiFi, HTTP and playback start.
  Serial.println("[artwork] cache ready");
}

static bool deadlineReached(uint32_t deadlineMs) {
  return deadlineMs > 0 && static_cast<int32_t>(millis() - deadlineMs) >= 0;
}

static uint32_t deadlineRemaining(uint32_t deadlineMs) {
  if (!deadlineMs || deadlineReached(deadlineMs)) return 0;
  return deadlineMs - millis();
}

static uint32_t boundedTimeoutMs(uint32_t normalMs, uint32_t deadlineMs) {
  if (!deadlineMs) return normalMs;
  uint32_t remaining = deadlineRemaining(deadlineMs);
  if (remaining < MIN_BUDGETED_HTTP_MS) return 0;
  return remaining < normalMs ? remaining : normalMs;
}

static bool isRemoteArtworkSource(const String& source);

void ArtworkCache::loop() {
  lastServiceMs = millis();
  PlayerStateSnapshot state = PlayerState::instance().snapshot();

  auto serviceIdlePrewarmAndPendingPlayback = [this]() {
    PlayerStateSnapshot currentState = PlayerState::instance().snapshot();
    processPrewarmQueue(currentState);
    processPendingPlayback(currentState);
    processCacheStats(currentState);
  };

  if (state.playing != lastArtworkPlaying) {
    if (!state.playing) {
      lastIdlePrewarmStationId = -1;
      lastAttemptMs = 0;
      // The audio pump owns this flag. A stopped snapshot can already be stale
      // after a successful connection on the other task; never erase it here.
    }
    lastArtworkPlaying = state.playing;
  }

  if (deferredArtworkUrl.length() && deferredArtworkStationId != state.stationId) {
    deferredArtworkUrl = "";
    deferredArtworkStationId = -1;
  }

  String completedUrl;
  String completedPath;
  bool completedOk = false;
  bool completedCancelled = false;
  if (takeDownloadResult(completedUrl, completedPath, completedOk, completedCancelled)) {
    if (completedOk && !completedUrl.startsWith("album:")) notifyStationArtworkReady();
    if (completedCancelled) {
      // Cancellation says nothing about whether a cover exists. Leave cached
      // images alone and release only this attempt's retry suppression.
      if (lastAlbumLookupKey == completedUrl) {
        lastAlbumLookupKey = "";
        lastAlbumLookupMs = 0;
        lastAlbumStartFailed = false;
      }
    } else if (!completedOk) {
      if (completedUrl.startsWith("album:")) {
        String activeKey = String(ALBUM_ART_CACHE_PREFIX) + state.artist + "|" + state.title;
        if (state.playing && completedUrl == activeKey) {
          lastAlbumLookupKey = completedUrl;
          lastAlbumLookupMs = millis();
          String oldPath = previousAlbumArtworkPath;
          PlayerState::instance().setAlbumArtworkPath("");
          previousAlbumArtworkPath = "";
          if (oldPath.length()) removeCachedArtworkFamily(oldPath);
          Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
        }
      } else if (completedUrl.startsWith("thumbfill:")) {
        const String failedPath = completedUrl.substring(10);
        if (failedPath == state.albumArtworkPath && failedPath.startsWith("/cache/")) {
          // Repair covers left by older firmware that were web-readable but
          // never decodable on the LCD; otherwise the cache blocks a new lookup.
          PlayerState::instance().setAlbumArtworkPath("");
          removeCachedArtworkFamily(failedPath);
          lastAlbumLookupKey = "";
          lastAlbumLookupMs = 0;
          previousAlbumArtworkPath = "";
          Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
        }
      } else {
        state = PlayerState::instance().snapshot();
        String activeArtwork = currentArtworkUrl(state);
        if (!activeArtwork.length() &&
            state.stationId == deferredArtworkStationId &&
            deferredArtworkUrl.length()) {
          activeArtwork = deferredArtworkUrl;
        }
        if (state.playing &&
            completedUrl == activeArtwork &&
            completedUrl.startsWith("https://")) {
          deferredArtworkUrl = completedUrl;
          deferredArtworkStationId = state.stationId;
          Serial.printf("[artwork] secure artwork deferred for station %d: %s\n",
                        state.stationId,
                        completedUrl.c_str());
        }
        if (!completedUrl.startsWith("thumb")) notePrewarmFailure(completedUrl);
      }
    } else if (completedUrl.startsWith("album:")) {
      String activeKey = String(ALBUM_ART_CACHE_PREFIX) + state.artist + "|" + state.title;
      if (state.playing && completedUrl == activeKey) {
        String oldPath = previousAlbumArtworkPath;
        if (completedPath.length()) {
          PlayerState::instance().setAlbumArtworkPath(completedPath);
          previousAlbumArtworkPath = completedPath;
        }
        if (oldPath.length() && oldPath != completedPath) removeCachedArtworkFamily(oldPath);
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      } else if (completedPath.length()) {
        removeCachedArtworkFamily(completedPath);
      }
    } else if (completedUrl.startsWith("thumb:") || completedUrl.startsWith("thumbfill:")) {
      PlayerStateSnapshot currentState = PlayerState::instance().snapshot();
      refreshArtworkIfThumbnailReady(completedPath, currentState, completedUrl.startsWith("thumbfill:"));
    } else {
      state = PlayerState::instance().snapshot();
      String currentUrl = currentArtworkUrl(state);
      if (!currentUrl.length() &&
          state.stationId == deferredArtworkStationId &&
          deferredArtworkUrl.length()) {
        currentUrl = deferredArtworkUrl;
      }
      if ((completedUrl == currentUrl || completedUrl == state.embeddedArtworkKey) && completedPath.length()) {
        Serial.printf("[artwork] cached: %s\n", completedPath.c_str());
        PlayerState::instance().setCachedArtworkPath(completedPath);
        if (completedUrl == deferredArtworkUrl) {
          deferredArtworkUrl = "";
          deferredArtworkStationId = -1;
        }
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
        refreshArtworkIfThumbnailReady(completedPath, PlayerState::instance().snapshot());
      }
    }
  }

  processPendingPickerLogo();
  processPendingBrowserImport();

  // A failed cached-image conversion may retire its unsupported source.
  // Clear stale selection references so they cannot pin the loop to a missing
  // file forever. Probe at most twice a second, or immediately on a path change.
  state = PlayerState::instance().snapshot();
  if (state.cachedArtworkPath.length()) {
    const uint32_t now = millis();
    const uint32_t pathHash = fnv1a(state.cachedArtworkPath);
    if (pathHash != lastCachedArtworkProbeHash || now - lastCachedArtworkProbeMs >= 500) {
      lastCachedArtworkProbeHash = pathHash;
      lastCachedArtworkProbeMs = now;
      if (!artworkExists(state.cachedArtworkPath)) {
        artworkTraceSerial.printf("[artwork] stale LCD reference cleared: %s\n", state.cachedArtworkPath.c_str());
        PlayerState::instance().setCachedArtworkPath("");
        state = PlayerState::instance().snapshot();
        lastUrl = "";
        lastAttemptMs = 0;
        lastIdlePrewarmStationId = -1;
      }
    }
  }

  if (!WiFi.isConnected()) {
    processPendingPlayback(PlayerState::instance().snapshot());
    return;
  }

  // Idle preparation also runs during startup's audio/network grace period.
  // It is serial; the selected station can cancel unrelated idle network work.
  if (!state.playing) {
    if (state.stationId != lastIdlePrewarmStationId) {
      lastIdlePrewarmStationId = state.stationId;
      Station selected;
      if (state.stationId >= 0 && StationManager::instance().getStation(state.stationId, selected)) {
        String logo = selected.logo;
        logo.trim();
        if (logo.length() && !prewarmFailureBlocked(logo) && !artworkSourceReady(logo)) {
          const String activeLogo = activeDownloadLabel();
          if (isRemoteArtworkSource(activeLogo) && activeLogo != logo) cancelIdlePrewarm();
          requestPrewarm(logo, true);
        }
      }
    }
    processPrewarmQueue(PlayerState::instance().snapshot());
    if (isDownloadActive()) {
      processPendingPlayback(PlayerState::instance().snapshot());
      return;
    }
  }

  AppConfig& config = AppConfig::instance();
  const String requestedAlbumKey = String(ALBUM_ART_CACHE_PREFIX) + state.artist + "|" + state.title;
  String sourceUrl = currentArtworkUrl(state);
  if (!sourceUrl.length() &&
      state.stationId == deferredArtworkStationId &&
      deferredArtworkUrl.length()) {
    sourceUrl = deferredArtworkUrl;
  }

  // In album-art mode the station logo remains the visible fallback.  If it
  // only exists remotely, fetch it before launching a potentially slower
  // multi-provider album lookup so the LCD never has to show an empty frame.
  const unsigned long readySince = audioConnectionReadyMs;
  const unsigned long fallbackNow = millis();
  const bool fallbackDue = sourceUrl != lastUrl || (!state.cachedArtworkPath.length() &&
      fallbackNow - lastAttemptMs >= MISSING_ARTWORK_RETRY_MS);
  const bool fallbackNetworkReady = !sourceUrl.startsWith("https://") ||
      (audioConnectionReady && readySince && fallbackNow - readySince >= CURRENT_ARTWORK_TLS_GRACE_MS);
  if (config.displayArtworkMode == "album" && state.playing &&
      !state.hasStreamImage && sourceUrl.length() && fallbackDue && fallbackNetworkReady && !isDownloadActive() &&
      !AlbumArtStore::instance().acquire(state.albumArtworkPath)) {
    String cachedFallback;
    const bool hasLocalFallback = state.stationLogo.startsWith("/") && ReadOnlyStorage::exists(LittleFS.mountpoint(), state.stationLogo.c_str());
    if (!hasLocalFallback && !findExistingLcdArtworkPath(sourceUrl, cachedFallback) &&
        !findExistingCachePath(sourceUrl, cachedFallback)) {
      lastUrl = sourceUrl;
      lastAttemptMs = fallbackNow;
      albumArtTrace("station-logo fallback download start: %s", sourceUrl.c_str());
      if (startDownloadTask(sourceUrl, false, true)) return;
    }
  }

  if (config.displayArtworkMode == "album" && state.playing &&
      state.artist.length() && state.title.length() &&
      !state.hasStreamImage && activeAlbumArtworkKey != requestedAlbumKey) {
    activeAlbumArtworkKey = requestedAlbumKey;
    String existingAlbumPath;
    if (findExistingCachePath(requestedAlbumKey, existingAlbumPath)) {
      String oldPath = state.albumArtworkPath;
      previousAlbumArtworkPath = existingAlbumPath;
      if (state.albumArtworkPath != existingAlbumPath) {
        PlayerState::instance().setAlbumArtworkPath(existingAlbumPath);
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
      if (oldPath.length() && oldPath != existingAlbumPath) removeCachedArtworkFamily(oldPath);
      requestLcdThumbnail(existingAlbumPath, false, true);
      refreshArtworkIfThumbnailReady(existingAlbumPath, PlayerState::instance().snapshot(), true);
    } else {
      previousAlbumArtworkPath = state.albumArtworkPath;
      if (state.albumArtworkPath.length()) {
        PlayerState::instance().setAlbumArtworkPath("");
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
    }
  }

  bool cachedEmbeddedPathMatches = false;
  bool embeddedThumbnailReady = false;
  if (state.embeddedArtworkKey.length() && state.hasStreamImage) {
    const String embeddedStem = cachePath(state.embeddedArtworkKey, "");
    cachedEmbeddedPathMatches =
        state.cachedArtworkPath.startsWith(embeddedStem + ".") ||
        state.cachedArtworkPath.startsWith(embeddedStem + "_");
    if (cachedEmbeddedPathMatches && config.displayArtworkMode == "album") {
      embeddedThumbnailReady = lcdThumbnailReady(state.cachedArtworkPath, true);
      if (!embeddedThumbnailReady) {
        static unsigned long lastEmbeddedThumbnailProbeMs = 0;
        if (millis() - lastEmbeddedThumbnailProbeMs >= 1000) {
          lastEmbeddedThumbnailProbeMs = millis();
          requestLcdThumbnail(state.cachedArtworkPath, false, true);
        }
      }
    }
    if (cachedEmbeddedPathMatches && lastUrl == state.embeddedArtworkKey &&
        (config.displayArtworkMode != "album" || embeddedThumbnailReady)) {
      serviceIdlePrewarmAndPendingPlayback();
      return;
    }
  }

  if (state.embeddedArtworkKey.length() &&
      !(cachedEmbeddedPathMatches && lastUrl == state.embeddedArtworkKey)) {
    String existingEmbeddedPath;
    if (findExistingCachePath(state.embeddedArtworkKey, existingEmbeddedPath)) {
      if (state.cachedArtworkPath != existingEmbeddedPath) {
        Serial.printf("[artwork] embedded cached file reused: %s\n", existingEmbeddedPath.c_str());
        PlayerState::instance().setCachedArtworkPath(existingEmbeddedPath);
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
      requestLcdThumbnail(existingEmbeddedPath, false, config.displayArtworkMode == "album");
      lastUrl = state.embeddedArtworkKey;
      serviceIdlePrewarmAndPendingPlayback();
      return;
    }
  }

  if (isDownloadActive()) {
    processPendingPlayback(state);
    return;
  }

  if (config.displayArtworkMode == "album" && state.playing &&
      state.artist.length() && state.title.length() &&
      !state.hasStreamImage && activeAlbumArtworkKey == requestedAlbumKey &&
      !state.albumArtworkPath.length()) {
    String existingAlbumPath;
    if (findExistingCachePath(requestedAlbumKey, existingAlbumPath)) {
      if (state.albumArtworkPath != existingAlbumPath) {
        PlayerState::instance().setAlbumArtworkPath(existingAlbumPath);
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
      requestLcdThumbnail(existingAlbumPath, false, true);
      refreshArtworkIfThumbnailReady(existingAlbumPath, PlayerState::instance().snapshot(), true);
    } else if (audioConnectionReady && audioConnectionReadyMs > 0 &&
               millis() - audioConnectionReadyMs >= 1500 &&
               !(lastAlbumLookupKey == requestedAlbumKey &&
                 millis() - lastAlbumLookupMs < (lastAlbumStartFailed
                     ? ALBUM_ART_START_RETRY_MS : ALBUM_ART_MISSING_RETRY_MS))) {
      lastAlbumLookupKey = requestedAlbumKey;
      lastAlbumLookupMs = millis();
      lastAlbumStartFailed = !startAlbumArtworkTask(state.artist, state.title, requestedAlbumKey);
      if (!lastAlbumStartFailed) return;
    }
  }

  bool albumThumbnailReady = false;
  if (config.displayArtworkMode == "album" && state.playing &&
      !state.hasStreamImage && state.albumArtworkPath.length()) {
    albumThumbnailReady = lcdThumbnailReady(state.albumArtworkPath, true);
    if (!albumThumbnailReady) {
      static unsigned long lastAlbumThumbnailProbeMs = 0;
      if (millis() - lastAlbumThumbnailProbeMs >= 1000) {
        lastAlbumThumbnailProbeMs = millis();
        requestLcdThumbnail(state.albumArtworkPath, false, true);
      }
    }
  }

  if (sourceUrl.length()) {
    unsigned long now = millis();
    if (sourceUrl == lastUrl &&
        state.cachedArtworkPath.length()) {
      if (!albumThumbnailReady && !embeddedThumbnailReady) {
        requestLcdThumbnail(state.cachedArtworkPath);
        refreshArtworkIfThumbnailReady(state.cachedArtworkPath, state);
      }
      serviceIdlePrewarmAndPendingPlayback();
      return;
    }
    bool secureArtworkReadyForFirstRetry = false;
    bool allowSecureFallback = true;
    if (state.playing && sourceUrl.startsWith("https://")) {
      const unsigned long readyMs = audioConnectionReadyMs;
      allowSecureFallback = audioConnectionReady &&
          readyMs > 0 &&
          now - readyMs >= CURRENT_ARTWORK_TLS_GRACE_MS;
      if (allowSecureFallback) {
        const unsigned long secureReadyAt = readyMs + CURRENT_ARTWORK_TLS_GRACE_MS;
        secureArtworkReadyForFirstRetry =
            sourceUrl == deferredArtworkUrl &&
            static_cast<int32_t>(now - secureReadyAt) >= 0 &&
            static_cast<int32_t>(lastAttemptMs - secureReadyAt) < 0;
      }
    }

    if (sourceUrl == lastUrl &&
        !state.cachedArtworkPath.length() &&
        !secureArtworkReadyForFirstRetry &&
        now - lastAttemptMs < MISSING_ARTWORK_RETRY_MS) {
      processPendingPlayback(state);
      return;
    }

    String existingPath;
    if (findExistingLcdArtworkPath(sourceUrl, existingPath)) {
      // The worker already compacted this family. A retained small web image
      // must not trigger format probes/compaction on every main-loop pass.
      if (state.cachedArtworkPath != existingPath) {
        Serial.printf("[artwork] lcd-only cache reused: %s\n", existingPath.c_str());
        PlayerState::instance().setCachedArtworkPath(existingPath);
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
      requestLcdThumbnail(existingPath);
      refreshArtworkIfThumbnailReady(existingPath, PlayerState::instance().snapshot());
      lastUrl = sourceUrl;
      serviceIdlePrewarmAndPendingPlayback();
      return;
    }

    if (findExistingCachePath(sourceUrl, existingPath)) {
      if (state.cachedArtworkPath != existingPath) {
        Serial.printf("[artwork] cached file reused: %s\n", existingPath.c_str());
        PlayerState::instance().setCachedArtworkPath(existingPath);
        Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
      }
      requestLcdThumbnail(existingPath);
      refreshArtworkIfThumbnailReady(existingPath, PlayerState::instance().snapshot());
      lastUrl = sourceUrl;
      serviceIdlePrewarmAndPendingPlayback();
      return;
    }

    if (artworkStartedMs > 0 && millis() - artworkStartedMs < ARTWORK_STARTUP_GRACE_MS) {
      processPendingPlayback(PlayerState::instance().snapshot());
      return;
    }

    const bool hasCurrentCachedArtwork =
        state.cachedArtworkPath.length() && ReadOnlyStorage::exists(LittleFS.mountpoint(), state.cachedArtworkPath.c_str());
    const unsigned long retryMs = hasCurrentCachedArtwork ? RETRY_MS : MISSING_ARTWORK_RETRY_MS;
    if (!(sourceUrl == lastUrl && now - lastAttemptMs < retryMs)) {
      lastUrl = sourceUrl;
      lastAttemptMs = now;

      Serial.printf("[artwork] download start: %s\n", sourceUrl.c_str());
      if (!startDownloadTask(sourceUrl, false, allowSecureFallback)) {
        Serial.println("[artwork] download task start failed");
      }
      processPendingPlayback(PlayerState::instance().snapshot());
      return;
    }
  }

  String embeddedKeyValue;
  String embeddedUrlValue;
  std::vector<uint32_t> embeddedSegments;
  if (takePendingEmbedded(embeddedKeyValue, embeddedUrlValue, embeddedSegments)) {
    if (embeddedKeyValue == state.embeddedArtworkKey) {
      unsigned long now = millis();
      lastUrl = embeddedKeyValue;
      lastAttemptMs = now;
      Serial.printf("[artwork] embedded download start: %s segments=%u\n",
                    embeddedUrlValue.c_str(),
                    static_cast<unsigned>(embeddedSegments.size() / 2));
      if (!startEmbeddedDownloadTask(embeddedKeyValue, embeddedUrlValue, embeddedSegments)) {
        Serial.println("[artwork] embedded download task start failed");
      }
    }
  }

  const bool albumArtworkAlreadySelected =
      config.displayArtworkMode == "album" && state.playing &&
      ((state.hasStreamImage && embeddedThumbnailReady) || albumThumbnailReady);
  String localArtwork = state.cachedArtworkPath.length() ? state.cachedArtworkPath : state.stationLogo;
  if (config.displayArtworkMode == "album" && state.playing && !albumArtworkAlreadySelected) {
    localArtwork = state.stationLogo;
  }
  if (!albumArtworkAlreadySelected && localArtwork.length() &&
      localArtwork.startsWith("/")) {
    requestLcdThumbnail(localArtwork);
    refreshArtworkIfThumbnailReady(localArtwork, state);
  }

  serviceIdlePrewarmAndPendingPlayback();
}

bool ArtworkCache::writeBufferYielding(File& file, const uint8_t* data, size_t length) {
  if (!data) return false;

  static constexpr size_t CHUNK_BYTES = 4096;
  size_t written = 0;
  while (written < length) {
    if (idlePrewarmCancellationRequested()) return false;
    size_t chunk = min(audioReady() ? static_cast<size_t>(512) : CHUNK_BYTES, length - written);
    if (file.write(data + written, chunk) != chunk) {
      return false;
    }
    written += chunk;
    // Allow decoder/output refill between flash cache-disabled intervals.
    const uint32_t pauseMs = audioReady() ? 20U : 1U;
    vTaskDelay(max(static_cast<TickType_t>(1), pdMS_TO_TICKS(pauseMs)));
  }
  return true;
}

void ArtworkCache::requestEmbeddedImage(const String& streamUrl, const std::vector<uint32_t>& segments) {
  if (!streamUrl.length() || segments.size() < 2 || (segments.size() % 2) != 0) return;
  if (segments.size() / 2 > MAX_EMBEDDED_SEGMENTS) {
    Serial.printf("[artwork] embedded image has too many segments: %u\n", static_cast<unsigned>(segments.size() / 2));
    return;
  }

  size_t total = 0;
  for (size_t i = 0; i + 1 < segments.size(); i += 2) {
    if (segments[i + 1] == 0) return;
    total += segments[i + 1];
    if (total > MAX_ARTWORK_BYTES) {
      Serial.printf("[artwork] embedded image too large: %u\n", static_cast<unsigned>(total));
      return;
    }
  }

  String key = embeddedKey(streamUrl, segments);
  PlayerState::instance().setEmbeddedArtworkKey(key);

  if (!pendingMutex) return;
  if (xSemaphoreTake(pendingMutex, 0) == pdTRUE) {
    pendingEmbedded = true;
    pendingEmbeddedKey = key;
    pendingEmbeddedUrl = streamUrl;
    pendingEmbeddedSegments = segments;
    xSemaphoreGive(pendingMutex);
  }
}

bool ArtworkCache::takePendingEmbedded(String& key, String& url, std::vector<uint32_t>& segments) {
  if (!pendingMutex) return false;

  bool ready = false;
  if (xSemaphoreTake(pendingMutex, 0) == pdTRUE) {
    if (pendingEmbedded) {
      key = pendingEmbeddedKey;
      url = pendingEmbeddedUrl;
      segments = pendingEmbeddedSegments;
      pendingEmbedded = false;
      pendingEmbeddedKey = "";
      pendingEmbeddedUrl = "";
      pendingEmbeddedSegments.clear();
      ready = true;
    }
    xSemaphoreGive(pendingMutex);
  }

  return ready;
}

bool ArtworkCache::startWorker() {
  if (artworkWorkerHandle) return true;
  if (!artworkJobQueue) {
    artworkJobQueue = xQueueCreateStatic(1, sizeof(ArtworkDownloadJob*),
        artworkQueueStorage, &artworkQueueControl);
  }
  if (!artworkJobQueue) return false;
  artworkWorkerHandle = xTaskCreateStaticPinnedToCore(
      ArtworkCache::downloadTask, "artwork", ARTWORK_TASK_STACK_BYTES, this,
      ARTWORK_TASK_PRIORITY, artworkWorkerStack, &artworkWorkerControl, ARTWORK_TASK_CORE);
  if (!artworkWorkerHandle) return false;
  albumArtTrace("image worker ready: 12KB internal stack, shared album/logo jobs");
  return true;
}

bool ArtworkCache::queueDownloadJob(ArtworkDownloadJob* job) {
  // The caller retains ownership on failure. The single admission flag remains
  // busy until the worker has destroyed all per-job resources, not just posted
  // its result. Sending never waits on the UI/audio caller.
  return job && artworkWorkerHandle && artworkJobQueue &&
      xQueueSend(artworkJobQueue, &job, 0) == pdTRUE;
}

bool ArtworkCache::startDownloadTask(const String& url, bool idlePrewarm, bool allowSecureFallback,
                                    uint32_t deadlineMs) {
  if (!markDownloadStarted(url, idlePrewarm)) return false;

  ArtworkDownloadJob* job = new (std::nothrow) ArtworkDownloadJob();
  if (!job) {
    markDownloadFinished();
    return false;
  }

  job->cache = this;
  job->kind = ArtworkJobKind::Url;
  job->idlePrewarm = idlePrewarm;
  job->allowSecureFallback = allowSecureFallback;
  job->deadlineMs = deadlineMs;
  job->key = url;
  job->url = url;
  if (!queueDownloadJob(job)) {
    markDownloadFinished();
    delete job;
    return false;
  }

  return true;
}

bool ArtworkCache::startAlbumArtworkTask(const String& artist, const String& title, const String& key) {
  if (!markDownloadStarted(key)) return false;
  ArtworkDownloadJob* job = new (std::nothrow) ArtworkDownloadJob();
  if (!job) {
    markDownloadFinished();
    albumArtTrace("search start deferred: job memory unavailable; retry in 3s");
    return false;
  }
  job->cache = this;
  job->kind = ArtworkJobKind::AlbumSearch;
  job->albumSearchGeneration = albumSearchGeneration.load();
  job->key = key;
  job->artist = artist;
  job->title = title;
  if (!queueDownloadJob(job)) {
    markDownloadFinished();
    delete job;
    albumArtTrace("search start deferred: image worker unavailable; retry in 3s");
    return false;
  }
  return true;
}

bool ArtworkCache::startEmbeddedDownloadTask(const String& key, const String& url, const std::vector<uint32_t>& segments) {
  if (!markDownloadStarted(key.length() ? key : url)) return false;

  ArtworkDownloadJob* job = new (std::nothrow) ArtworkDownloadJob();
  if (!job) {
    markDownloadFinished();
    return false;
  }

  job->cache = this;
  job->kind = ArtworkJobKind::Embedded;
  job->key = key;
  job->url = url;
  job->segments = segments;
  if (!queueDownloadJob(job)) {
    markDownloadFinished();
    delete job;
    return false;
  }

  return true;
}

void ArtworkCache::processPendingPickerLogo() {
  if (!PickerLogoLoader::pending() || isDownloadActive()) return;
  static uint32_t lastFailedStartMs = 0;
  if (lastFailedStartMs && millis() - lastFailedStartMs < 1000) return;
  if (!markDownloadStarted("picker-logo")) return;
  ArtworkDownloadJob* job = new (std::nothrow) ArtworkDownloadJob();
  if (!job) {
    markDownloadFinished();
    lastFailedStartMs = millis();
    return;
  }
  job->cache = this;
  job->kind = ArtworkJobKind::PickerLogo;
  if (!queueDownloadJob(job)) {
    delete job;
    markDownloadFinished();
    lastFailedStartMs = millis();
    return;
  }
  lastFailedStartMs = 0;
}

bool ArtworkCache::startThumbnailTask(const String& imagePath, bool idlePrewarm, bool fillFrame) {
  if (!markDownloadStarted(String("thumb:") + imagePath, idlePrewarm)) return false;

  ArtworkDownloadJob* job = new (std::nothrow) ArtworkDownloadJob();
  if (!job) {
    markDownloadFinished();
    return false;
  }

  job->cache = this;
  job->kind = ArtworkJobKind::Thumbnail;
  job->idlePrewarm = idlePrewarm;
  job->fillFrame = fillFrame;
  job->key = String(fillFrame ? "thumbfill:" : "thumb:") + imagePath;
  job->url = imagePath;
  if (!queueDownloadJob(job)) {
    markDownloadFinished();
    delete job;
    return false;
  }

  return true;
}

bool ArtworkCache::queueBrowserArtworkImport(const String& url, const String& tempPath) {
  String source = url;
  String temp = tempPath;
  source.trim();
  temp.trim();

  if ((!source.startsWith("http://") && !source.startsWith("https://")) ||
      !temp.startsWith("/cache/") ||
      !pendingMutex) {
    return false;
  }

  bool queued = false;
  if (xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (pendingBrowserImport) {
      queued = pendingBrowserImportUrl == source && pendingBrowserImportPath == temp;
    } else {
      pendingBrowserImport = true;
      pendingBrowserImportUrl = source;
      pendingBrowserImportPath = temp;
      queued = true;
    }
    xSemaphoreGive(pendingMutex);
  }

  if (queued) {
    Serial.printf("[artwork] browser cache import queued: %s\n", source.c_str());
  }
  return queued;
}

bool ArtworkCache::startBrowserArtworkImportTask(const String& url, const String& tempPath) {
  if (!url.length() || !tempPath.length() || !markDownloadStarted(String("browser-art:") + url)) {
    return false;
  }

  ArtworkDownloadJob* job = new (std::nothrow) ArtworkDownloadJob();
  if (!job) {
    markDownloadFinished();
    return false;
  }

  job->cache = this;
  job->kind = ArtworkJobKind::BrowserImport;
  job->key = url;
  job->url = tempPath;
  if (!queueDownloadJob(job)) {
    markDownloadFinished();
    delete job;
    return false;
  }

  Serial.printf("[artwork] browser cache import start: %s\n", url.c_str());
  return true;
}

void ArtworkCache::processPendingBrowserImport() {
  if (!pendingMutex || isDownloadActive()) return;

  String source;
  String tempPath;
  bool ready = false;
  if (xSemaphoreTake(pendingMutex, 0) == pdTRUE) {
    if (pendingBrowserImport) {
      source = pendingBrowserImportUrl;
      tempPath = pendingBrowserImportPath;
      pendingBrowserImport = false;
      pendingBrowserImportUrl = "";
      pendingBrowserImportPath = "";
      ready = true;
    }
    xSemaphoreGive(pendingMutex);
  }

  if (!ready) return;

  String existingPath;
  if (findExistingLcdArtworkPath(source, existingPath)) {
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) LittleFS.remove(tempPath);
    noteDownloadStatus(String("browser cache skipped, lcd cache ready ") + existingPath);
    Serial.printf("[artwork] browser cache import skipped, lcd cache ready: %s\n",
                  existingPath.c_str());
    return;
  }

  if (!ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) {
    Serial.printf("[artwork] browser cache temp missing: %s\n", tempPath.c_str());
    return;
  }

  if (!startBrowserArtworkImportTask(source, tempPath)) {
    queueBrowserArtworkImport(source, tempPath);
  }
}

bool ArtworkCache::thumbnailKnownReady(const String& imagePath, const String& thumbPath) const {
  return imagePath.length() &&
         thumbPath.length() &&
         (LcdThumbnailRam::contains(thumbPath.c_str()) ||
          (readyThumbnailSource == imagePath && readyThumbnailPath == thumbPath));
}

void ArtworkCache::markThumbnailReady(const String& imagePath, const String& thumbPath) {
  if (!imagePath.length() || !thumbPath.length()) return;
  // A RAM entry can be evicted. Never leave an unconditional ready shortcut
  // pointing at pixels which only lived in that bounded pool.
  if (LcdThumbnailRam::contains(thumbPath.c_str())) {
    if (readyThumbnailSource == imagePath) {
      readyThumbnailSource = ""; readyThumbnailPath = "";
    }
  } else {
    readyThumbnailSource = imagePath;
    readyThumbnailPath = thumbPath;
  }
  if (lastThumbnailAttemptSource == imagePath ||
      lastThumbnailAttemptSource == imagePath + ":fill") {
    lastThumbnailAttemptSource = "";
    lastThumbnailAttemptMs = 0;
  }
}

void ArtworkCache::clearThumbnailReady(const String& imagePath) {
  if (!imagePath.length() || readyThumbnailSource == imagePath) {
    readyThumbnailSource = "";
    readyThumbnailPath = "";
  }
  if (!imagePath.length() || lastArtworkRefreshPath == imagePath ||
      lastArtworkRefreshPath == imagePath + ":fill") {
    lastArtworkRefreshPath = "";
  }
}

bool ArtworkCache::markDownloadStarted(const String& label, bool idlePrewarm) {
  if (!downloadMutex) return false;
  bool started = false;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    if (!downloadInProgress) {
      downloadInProgress = true;
      downloadIsIdlePrewarm = idlePrewarm;
      idlePrewarmCancelRequested = false;
      downloadStartedMs = millis();
      downloadLabel = label;
      started = true;
    }
    xSemaphoreGive(downloadMutex);
  }
  return started;
}

void ArtworkCache::markDownloadFinished() {
  if (!downloadMutex) return;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    downloadInProgress = false;
    downloadIsIdlePrewarm = false;
    idlePrewarmCancelRequested = false;
    downloadStartedMs = 0;
    downloadLabel = "";
    xSemaphoreGive(downloadMutex);
  }
}

void ArtworkCache::noteDownloadStatus(const String& status) {
  if (!downloadMutex) return;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    downloadStatus = status;
    downloadStatusMs = millis();
    xSemaphoreGive(downloadMutex);
  }
}

bool ArtworkCache::isDownloadActive() {
  return downloadActive();
}

bool ArtworkCache::downloadActive() {
  if (!downloadMutex) return false;
  bool active = false;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    active = downloadInProgress;
    xSemaphoreGive(downloadMutex);
  }
  return active;
}

unsigned long ArtworkCache::downloadElapsedMs() {
  if (!downloadMutex) return 0;
  unsigned long elapsed = 0;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (downloadInProgress && downloadStartedMs > 0) {
      elapsed = millis() - downloadStartedMs;
    }
    xSemaphoreGive(downloadMutex);
  }
  return elapsed;
}

String ArtworkCache::activeDownloadLabel() {
  if (!downloadMutex) return "";
  String label;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (downloadInProgress) label = downloadLabel;
    xSemaphoreGive(downloadMutex);
  }
  return label;
}

void ArtworkCache::cancelIdlePrewarm() {
  if (!downloadMutex) return;
  String label;
  bool requested = false;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (downloadInProgress && downloadIsIdlePrewarm) {
      idlePrewarmCancelRequested = true;
      label = downloadLabel;
      requested = true;
    }
    xSemaphoreGive(downloadMutex);
  }
  if (requested) {
    Serial.printf("[artwork] idle prewarm cancellation requested: %s\n", label.c_str());
  }
}

void ArtworkCache::notifyAudioConnectStarting() {
  albumSearchGeneration.fetch_add(1);
  audioConnectionReady = false;
  audioConnectionReadyMs = 0;
}

void ArtworkCache::notifyAudioConnectResult(bool connected) {
  audioConnectionReady = connected;
  audioConnectionReadyMs = connected ? millis() : 0;
  if (connected) {
    Serial.printf("[artwork] current HTTPS artwork allowed after %lums audio grace\n",
                  static_cast<unsigned long>(CURRENT_ARTWORK_TLS_GRACE_MS));
  }
}

bool ArtworkCache::idlePrewarmCancellationRequested() {
  if (OtaAccess::paused()) return true;
  if (!downloadMutex) return false;
  bool requested = false;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    requested = downloadInProgress && downloadIsIdlePrewarm && idlePrewarmCancelRequested;
    xSemaphoreGive(downloadMutex);
  }
  return requested;
}

String ArtworkCache::lastDownloadStatus() {
  if (!downloadMutex) return "";
  String status;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    status = downloadStatus;
    xSemaphoreGive(downloadMutex);
  }
  return status;
}

unsigned long ArtworkCache::lastDownloadStatusAgeMs() {
  if (!downloadMutex) return 0;
  unsigned long age = 0;
  if (xSemaphoreTake(downloadMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (downloadStatusMs > 0) age = millis() - downloadStatusMs;
    xSemaphoreGive(downloadMutex);
  }
  return age;
}

void ArtworkCache::storeDownloadResult(const String& url, const String& path, bool success, bool cancelled) {
  if (!resultMutex) return;

  if (xSemaphoreTake(resultMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
    resultUrl = url;
    resultPath = path;
    resultSuccess = success;
    resultCancelled = cancelled && !success;
    resultReady = true;
    xSemaphoreGive(resultMutex);
  }
}

bool ArtworkCache::takeDownloadResult(String& url, String& path, bool& success, bool& cancelled) {
  if (!resultMutex) return false;

  bool ready = false;
  if (xSemaphoreTake(resultMutex, 0) == pdTRUE) {
    if (resultReady) {
      url = resultUrl;
      path = resultPath;
      success = resultSuccess;
      cancelled = resultCancelled;
      resultUrl = "";
      resultPath = "";
      resultSuccess = false;
      resultCancelled = false;
      resultReady = false;
      ready = true;
    }
    xSemaphoreGive(resultMutex);
  }

  return ready;
}

void ArtworkCache::downloadTask(void* param) {
  ArtworkCache* cache = static_cast<ArtworkCache*>(param);
  ArtworkDownloadJob* job = nullptr;
  for (;;) {
    if (!job && xQueueReceive(artworkJobQueue, &job, portMAX_DELAY) != pdTRUE) continue;
    // Don't count a sleeping queue consumer as a reader. Retain the job if
    // the filesystem was reserved between enqueue and dequeue.
    OtaAccess::Session storage;
    if (!storage) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
    const bool diskJob = job && job->kind != ArtworkJobKind::AlbumSearch && job->kind != ArtworkJobKind::PickerLogo;
    const bool thumbnailJob = job && job->kind == ArtworkJobKind::Thumbnail;
    const bool statsJob = job && job->kind == ArtworkJobKind::CacheStats;
    const uint32_t diskWritesBefore = cache->lcdDiskWrites.load();
    runDownloadJob(job);
    job = nullptr;
    // runDownloadJob has returned: its Strings, vectors, HTTP clients and image
    // leases are gone before another caller may enter the image pipeline.
    // Metadata scanning stays below audio/network priority, on the existing
    // worker and within its existing busy lifetime. No periodic task/job/stack.
    // RAM-only and already-cached thumbnails change no cache files. A full
    // LittleFS usage walk here can hold the filesystem lock long enough to
    // starve audio when a high-priority HTTP reader waits for that same lock.
    // Record real changes now; maintenance statistics can wait until playback
    // stops. Budget enforcement before disk writes still measures real usage.
    const bool unchangedThumbnail = thumbnailJob && cache->lcdDiskWrites.load() == diskWritesBefore;
    if (diskJob && !statsJob && !unchangedThumbnail) cache->cacheStatsPending.store(true);
    if (!OtaAccess::paused() && cache->cacheStatsPending.load() && !PlayerState::instance().snapshot().playing) cache->refreshCacheStats();
    cache->markDownloadFinished();
  }
}

void ArtworkCache::runDownloadJob(ArtworkDownloadJob* job) {
  ArtworkCache* cache = job ? job->cache : nullptr;
  ArtworkJobKind kind = job ? job->kind : ArtworkJobKind::Url;
  bool idlePrewarm = job ? job->idlePrewarm : false;
  bool allowSecureFallback = job ? job->allowSecureFallback : true;
  bool fillFrame = job ? job->fillFrame : false;
  uint32_t deadlineMs = job ? job->deadlineMs : 0;
  const uint32_t searchGeneration = job ? job->albumSearchGeneration : 0;
  String key = job ? job->key : "";
  String url = job ? job->url : "";
  String artist = job ? job->artist : "";
  String title = job ? job->title : "";
  std::vector<uint32_t> segments = job ? job->segments : std::vector<uint32_t>();
  delete job;


  if (cache && kind == ArtworkJobKind::CacheStats) return; // Post-job maintenance below runs only while stopped.

  if (cache && kind == ArtworkJobKind::PickerLogo) {
    PickerLogoLoader::process();
    return; // A picker result never goes through the album/station result slot.
  }

  if (cache && (url.length() || kind == ArtworkJobKind::AlbumSearch)) {
    String path;
    bool ok = false;
    bool cancelled = idlePrewarm && cache->idlePrewarmCancellationRequested();
    const uint32_t settingsYieldsBefore = ArtworkHttp::settingsYieldCount();
    if (!cancelled && kind == ArtworkJobKind::Embedded) {
      ok = cache->downloadEmbedded(url, segments, key, path);
    } else if (!cancelled && kind == ArtworkJobKind::Thumbnail) {
      ok = cache->ensureLcdThumbnail(url, fillFrame);
      path = url;
    } else if (!cancelled && kind == ArtworkJobKind::BrowserImport) {
      ok = cache->importLocalImage(key, url, path);
      if (!ok && ReadOnlyStorage::exists(LittleFS.mountpoint(), url.c_str())) LittleFS.remove(url);
    } else if (!cancelled && kind == ArtworkJobKind::AlbumSearch) {
      SR_ACTIVITY(AlbumWork);
      ok = cache->resolveAndDownloadAlbumArtwork(artist, title, key, path);
    } else if (!cancelled) {
      ok = cache->download(url, path, deadlineMs, allowSecureFallback);
    }
    cancelled = idlePrewarm && cache->idlePrewarmCancellationRequested();
    if (!ok && kind == ArtworkJobKind::AlbumSearch) {
      const PlayerStateSnapshot current = PlayerState::instance().snapshot();
      const bool playbackChanged = searchGeneration != cache->albumSearchGeneration.load() ||
                                   !current.playing || current.artist != artist || current.title != title;
      const bool settingsYielded = settingsYieldsBefore != ArtworkHttp::settingsYieldCount();
      if (playbackChanged || settingsYielded) {
        cache->storeDownloadResult(key, "", false, true);
        albumArtTrace(playbackChanged ? "search cancelled: playback changed; retry available on return"
                                     : "search deferred: settings interrupted network; retry available");
        return;
      }
    }
    if (cancelled) {
      // A selected station/audio connection may interrupt another queued logo.
      // Keep that request for later; cancellation is not a missing-image failure.
      if (kind == ArtworkJobKind::Thumbnail) {
        const String cancelledAttempt = url + (fillFrame ? ":fill" : "");
        if (cache->lastThumbnailAttemptSource == cancelledAttempt) {
          cache->lastThumbnailAttemptSource = "";
          cache->lastThumbnailAttemptMs = 0;
        }
      }
      if (url.length()) cache->queuePrewarmItem(url, false);
      Serial.println("[artwork] idle prewarm cancelled");
    } else if (ok) {
      cache->storeDownloadResult(key.length() ? key : url, path, true);
    } else {
      cache->storeDownloadResult(key.length() ? key : url, "", false);
      if (kind == ArtworkJobKind::Thumbnail) {
        if (fillFrame) albumArtTrace("fill-cropped LCD thumbnail failed: %s", url.c_str());
        Serial.println("[artwork] lcd thumbnail task failed");
      } else if (kind == ArtworkJobKind::BrowserImport) {
        Serial.println("[artwork] browser cache import failed");
      } else {
        Serial.println("[artwork] download failed or unsupported image format");
      }
    }
  }
}

String ArtworkCache::currentArtworkUrl(const PlayerStateSnapshot& state) {
  if (state.streamLogoUrl.startsWith("http://") || state.streamLogoUrl.startsWith("https://")) {
    return state.streamLogoUrl;
  }

  if (state.stationLogo.startsWith("http://") || state.stationLogo.startsWith("https://")) {
    return state.stationLogo;
  }

  return "";
}

static String encodeArtworkQuery(const String& value) {
  String output;
  static const char hex[] = "0123456789ABCDEF";
  for (size_t i = 0; i < value.length(); ++i) {
    uint8_t c = static_cast<uint8_t>(value[i]);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      output += static_cast<char>(c);
    } else {
      output += '%';
      output += hex[c >> 4];
      output += hex[c & 0x0F];
    }
  }
  return output;
}

static String resizedStationLogoUrl(const String& url) {
  if (!StationLogoPolicy::canUsePublicResizer(url.c_str())) return "";
  // Request a baseline JPEG the existing LCD decoder already supports.
  // No logo cropping: retain the source aspect ratio and avoid enlargement.
  return "https://wsrv.nl/?url=" + encodeArtworkQuery(url) +
         "&w=176&h=176&fit=inside&output=jpg&q=85&we&bg=070909&page=-1";
}

static String preferredStationLogoUrl(const String& url) {
  const char* official = StationLogoPolicy::smallerOfficialUrl(url.c_str());
  if (official[0]) return String(official);
  const String nativeSmall = imgurThumbnailFallbackUrl(url);
  if (nativeSmall.length()) return ArtworkHttp::publicImageUrl(nativeSmall);
  return resizedStationLogoUrl(url);
}

// Only album pixels from the established public-image hosts enter the proxy.
// Keep station logos, API URLs, credentials and signed/query URLs untouched.
static String albumJpegRenditionUrl(const String& url) {
  if ((!url.startsWith("https://") && !url.startsWith("http://")) ||
      url.indexOf('?') >= 0 || url.indexOf('@') >= 0) return "";
  const String host = ArtworkHttp::host(url);
  if (host != "cdn-images.dzcdn.net" &&
      !host.endsWith(".mzstatic.com") && host != "i.imgur.com" &&
      host != "archive.org" && !host.endsWith(".archive.org")) return "";
  return "https://wsrv.nl/?url=" + encodeArtworkQuery(url) +
         "&w=250&h=250&fit=inside&output=jpg&q=85&we&bg=070909&page=-1";
}

static bool fetchArtworkJson(const String& url, JsonDocument& doc,
                             uint32_t deadlineMs = 0,
                             const std::function<bool()>& cancelled = {}, int* httpStatus = nullptr,
                             uint32_t requestDeadlineMs = 0, uint32_t* retryAfterMs = nullptr,
                             size_t limit = ArtworkHttpPolicy::MAX_METADATA_BYTES) {
  ArtworkHttp::Options options;
  options.deadlineMs = requestDeadlineMs ? requestDeadlineMs : deadlineMs;
  options.cancelled = cancelled;
  ArtworkHttp::Response response;
  // Both the HTTP body and the parsed document use PSRAM; many small default
  // ArduinoJson allocations would otherwise exhaust newlib/audio internal RAM.
  const uint32_t fetchStarted = millis();
  const uint32_t fetchCpuUs = artworkTaskCpuUs();
  const bool received = ArtworkHttp::get(url, limit, response, options);
  albumArtTrace("JSON fetch %s: %lums, %u bytes cpu=%lums", ArtworkHttp::host(url).c_str(),
                static_cast<unsigned long>(millis() - fetchStarted), static_cast<unsigned>(response.size),
                static_cast<unsigned long>((artworkTaskCpuUs() - fetchCpuUs) / 1000));
  if (httpStatus) *httpStatus = response.status;
  if (retryAfterMs) *retryAfterMs = response.retryAfterMs;
  if (!received) {
    albumArtTrace("JSON %s: %s", ArtworkHttp::host(url).c_str(), response.error.c_str());
    return false;
  }
  // Treat input as read-only: the document must own its strings after this
  // temporary response buffer is released.
  const size_t internalBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const uint32_t parseStarted = millis();
  const uint32_t parseCpuUs = artworkTaskCpuUs();
  uint32_t lastParseCancelCheck = parseStarted - 100;
  bool parseCancelled = false;
  auto parseStopped = [&]() {
    if (deadlineReached(deadlineMs)) return true;
    const uint32_t now = millis();
    // A PlayerState snapshot owns strings. Do not copy it per input byte or
    // per 128-byte check; network and parser cancellation share a 100ms cadence.
    if (now - lastParseCancelCheck >= 100) {
      lastParseCancelCheck = now;
      parseCancelled = cancelled && cancelled();
    }
    return parseCancelled;
  };
  ArtworkJson::BoundedReader<decltype(parseStopped)> reader(response.data, response.size, parseStopped);
  DeserializationError error;
  if (ArtworkHttp::host(url) == "musicbrainz.org") {
    JsonDocument filter(doc.allocator());
    if (!ArtworkJson::musicBrainzFilter(filter)) {
      albumArtTrace("JSON MusicBrainz filter: PSRAM unavailable; response discarded");
      return false;
    }
    error = deserializeJson(doc, reader, DeserializationOption::Filter(filter));
  } else {
    error = deserializeJson(doc, reader);
  }
  albumArtTrace("JSON parse %s: %lums%s cpu=%lums", ArtworkHttp::host(url).c_str(),
                static_cast<unsigned long>(millis() - parseStarted), reader.stopped() ? "; deadline/cancelled" : "",
                static_cast<unsigned long>((artworkTaskCpuUs() - parseCpuUs) / 1000));
  if (reader.stopped() || parseStopped()) {
    doc.clear(); // Never rank a partial or expired document.
    return false;
  }
  if (response.size >= 64 * 1024 || error == DeserializationError::NoMemory) {
    albumArtTrace("JSON memory: payload=%u internal=%u->%u PSRAM-free=%u",
                  static_cast<unsigned>(response.size), static_cast<unsigned>(internalBefore),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  }
  if (error != DeserializationError::Ok) {
    albumArtTrace("JSON parse failed: %s (%u bytes)", error.c_str(),
                  static_cast<unsigned>(response.size));
    doc.clear(); // Release a partial PSRAM document before the next provider.
  }
  return error == DeserializationError::Ok;
}
static String normalizeArtworkText(const String& input, bool keepSlash = false) {
    String mapped;
    mapped.reserve(input.length());
    for (size_t i = 0; i < input.length();) {
      uint8_t a = static_cast<uint8_t>(input[i]);
      uint8_t b = i + 1 < input.length() ? static_cast<uint8_t>(input[i + 1]) : 0;
      char replacement = 0;
      if (a == 0xC3) {
        switch (b) {
          case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85:
          case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: replacement = 'a'; break;
          case 0x87: case 0xA7: replacement = 'c'; break;
          case 0x88: case 0x89: case 0x8A: case 0x8B:
          case 0xA8: case 0xA9: case 0xAA: case 0xAB: replacement = 'e'; break;
          case 0x8C: case 0x8D: case 0x8E: case 0x8F:
          case 0xAC: case 0xAD: case 0xAE: case 0xAF: replacement = 'i'; break;
          case 0x91: case 0xB1: replacement = 'n'; break;
          case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x98:
          case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB8: replacement = 'o'; break;
          case 0x99: case 0x9A: case 0x9B: case 0x9C:
          case 0xB9: case 0xBA: case 0xBB: case 0xBC: replacement = 'u'; break;
          case 0x9D: case 0xBD: replacement = 'y'; break;
          case 0x9F: replacement = 's'; break;
          default: break;
        }
        if (replacement) i += 2;
      } else if (a == 0xC5) {
        switch (b) {
          case 0x90: case 0x91: replacement = 'o'; break; // Ő ő
          case 0xB0: case 0xB1: replacement = 'u'; break; // Ű ű
          case 0x98: case 0x99: replacement = 's'; break;
          case 0x9A: case 0x9B: replacement = 't'; break;
          case 0xBD: case 0xBE: replacement = 'z'; break;
          default: break;
        }
        if (replacement) i += 2;
      } else if (a == 0xC4) {
        switch (b) {
          case 0xB0: case 0xB1: replacement = 'i'; break;
          case 0x86: case 0x87: replacement = 'c'; break;
          case 0x8C: case 0x8D: replacement = 'c'; break;
          case 0x9E: case 0x9F: replacement = 'g'; break;
          case 0xB9: case 0xBA: replacement = 'l'; break;
          default: break;
        }
        if (replacement) i += 2;
      } else if (a == 0xC6 && (b == 0x92 || b == 0x93)) {
        replacement = 'a';
        i += 2;
      }
      if (replacement) {
        mapped += replacement;
      } else {
        char ch = static_cast<char>(a);
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        mapped += ch;
        ++i;
      }
    }
    String out;
    bool previousSpace = true;
    for (size_t i = 0; i < mapped.length(); ++i) {
      char ch = mapped[i];
      if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '&' || ch == ',' || (keepSlash && ch == '/')) {
        out += ch;
        previousSpace = false;
      } else if (!previousSpace) {
        out += ' ';
        previousSpace = true;
      }
    }
    out.trim();
    return out;
}

static bool artworkArtistsMatch(const String& foundArtist, const String& wantedArtist,
                                const std::vector<String>* verifiedAliases = nullptr,
                                bool allowSubset = false) {
  // Identity aliases are a fallback, not a reason to split a previously
  // matching credit differently (e.g. the corrected Mike/Mechanics metadata).
  if (verifiedAliases && !verifiedAliases->empty() && artworkArtistsMatch(foundArtist, wantedArtist, nullptr, allowSubset)) return true;
  auto artistCredits = [&](String value) {
    // Bind proven aliases before interpreting their punctuation as credits.
    // Stored aliases use the established text normalization, including '+'.
    if (verifiedAliases && !verifiedAliases->empty()) {
      const String aliasValue = normalizeArtworkText(value);
      for (const String& alias : *verifiedAliases) {
        if (aliasValue == alias) return std::vector<String>{(*verifiedAliases)[0]};
      }
    }
    // A standalone '+' is the same credit joiner as '&' or 'and'. Keep the
    // general title normalizer unchanged and do not rewrite names such as +44.
    value.replace(" + ", " & ");
    value = normalizeArtworkText(value);
    const char* separators[] = {
      " feat ", " ft ", " featuring ", " with ", " vs ", " versus ", " and ", "&", ","
    };
    for (const char* separator : separators) value.replace(separator, ",");

    std::vector<String> credits;
    int start = 0;
    while (start <= static_cast<int>(value.length())) {
      int separator = value.indexOf(',', start);
      String credit = separator < 0 ? value.substring(start) : value.substring(start, separator);
      credit.trim();
      // Correct a duplicated article after a joiner only, with a following
      // name: "Mike and the The Mechanics". The band "The The" stays intact.
      if (!credits.empty() && credit.startsWith("the the ") && credit.length() > 8) credit.remove(0, 4);
      if (credit.length()) credits.push_back(credit);
      if (separator < 0) break;
      start = separator + 1;
    }
    return credits;
  };

  auto sameArtistName = [&](String left, String right) {
    if (verifiedAliases && !verifiedAliases->empty()) {
      for (const String& alias : *verifiedAliases) {
        if (left == alias) left = (*verifiedAliases)[0];
        if (right == alias) right = (*verifiedAliases)[0];
      }
    }
    // A common broadcast alias uses the letter in place of P!nk's stylized !.
    // Keep this explicit: general fuzzy artist matching confused cover artists
    // with the original performer in earlier searches.
    if (left == "p nk") left = "pink";
    if (right == "p nk") right = "pink";
    std::vector<String> leftWords;
    std::vector<String> rightWords;
    auto splitWords = [](String value, std::vector<String>& words) {
      value.trim();
      int start = 0;
      while (start < static_cast<int>(value.length())) {
        while (start < static_cast<int>(value.length()) && value[start] == ' ') ++start;
        int end = value.indexOf(' ', start);
        String word = end < 0 ? value.substring(start) : value.substring(start, end);
        if (word.length()) words.push_back(word);
        if (end < 0) break;
        start = end + 1;
      }
      std::sort(words.begin(), words.end());
    };
    splitWords(left, leftWords);
    splitWords(right, rightWords);
    if (leftWords.empty() || leftWords.size() != rightWords.size()) return false;
    for (size_t i = 0; i < leftWords.size(); ++i) {
      if (leftWords[i] != rightWords[i]) return false;
    }
    return true;
  };

  auto artistsMatch = [&](const String& found, const String& wanted) {
    std::vector<String> foundCredits = artistCredits(found);
    std::vector<String> wantedCredits = artistCredits(wanted);
    if (foundCredits.empty() || wantedCredits.empty()) return false;

    // Unseparated names are accepted only when the other side supplies
    // explicit complete credits, and consuming those names leaves NO words.
    // A literal unspaced '+' remains part of a band's identity (R+R, +44).
    auto joinedCreditsMatch = [&](const std::vector<String>& credits, String joined) {
      for (const String& credit : credits) {
        int at = joined.indexOf(credit);
        while (at >= 0 && ((at > 0 && joined[at - 1] != ' ') ||
               (at + credit.length() < joined.length() && joined[at + credit.length()] != ' '))) {
          at = joined.indexOf(credit, at + 1);
        }
        if (at < 0) return false;
        for (size_t i = 0; i < credit.length(); ++i) joined.setCharAt(at + i, ' ');
      }
      joined.trim();
      return !joined.length();
    };
    if (foundCredits.size() > 1 && wantedCredits.size() == 1 && wanted.indexOf('+') < 0 &&
        joinedCreditsMatch(foundCredits, wantedCredits[0])) return true;
    if (wantedCredits.size() > 1 && foundCredits.size() == 1 && found.indexOf('+') < 0 &&
        joinedCreditsMatch(wantedCredits, foundCredits[0])) return true;

    // A single station artist may be credited alongside a guest on a provider;
    // for explicit duets, require every requested artist to be present.
    if (wantedCredits.size() == 1) {
      for (const String& credit : foundCredits) {
        if (sameArtistName(credit, wantedCredits[0])) return true;
      }
      return false;
    }
    if (allowSubset ? foundCredits.size() < wantedCredits.size() : foundCredits.size() != wantedCredits.size()) return false;
    std::vector<bool> matched(foundCredits.size(), false);
    for (const String& wantedCredit : wantedCredits) {
      bool foundMatch = false;
      for (size_t i = 0; i < foundCredits.size(); ++i) {
        if (!matched[i] && sameArtistName(foundCredits[i], wantedCredit)) {
          matched[i] = true;
          foundMatch = true;
          break;
        }
      }
      if (!foundMatch) return false;
    }
    return true;
  };

  if (artistsMatch(foundArtist, wantedArtist)) return true;
  if (foundArtist.indexOf('+') < 1 && wantedArtist.indexOf('+') < 1) return false;
  // Only after normal matching failed, accept a spelling such as C+C Music
  // Factory. Keep punctuation intact in all other artist and title fields.
  auto fullCredit = [](String value) {
    value.trim();
    value.toLowerCase();
    value.replace(" + ", "&");
    value.replace(" and ", "&");
    value.replace(" &", "&");
    value.replace("& ", "&");
    return value;
  };
  return ArtworkCreditPolicy::compactPlusMatch(fullCredit(foundArtist).c_str(), fullCredit(wantedArtist).c_str());
}

// Build a comparison title from the raw feature boundary. Only evidence
// already returned by providers may peel an unbracketed version off a name.
// The original/display metadata, task scheduling and network budget stay intact.
static bool prepareArtworkTitles(const String& foundArtist, const String& wantedArtist,
                                  String& foundTitle, String& wantedTitle,
                                  const std::vector<String>* verifiedAliases = nullptr) {
  auto found = ArtworkTrackParts::parse(foundTitle.c_str());
  auto wanted = ArtworkTrackParts::parse(wantedTitle.c_str());
  if (!found.feature && !wanted.feature) return true;
  auto copy = [](std::string_view text) { return String(text.data(), text.size()); };
  String foundGuest = copy(found.guest);
  String wantedGuest = copy(wanted.guest);
  String foundVersion;
  String wantedVersion;
  auto containsGuest = [&](const String& credits, const String& guest) {
    return credits.length() && guest.length() && artworkArtistsMatch(credits, guest, verifiedAliases, true);
  };
  // "with" can belong to a literal title. Only treat it as a credit when
  // real artist fields or an explicit feat/ft credit on the peer prove it.
  if (found.feature && !found.explicitCredit &&
      !containsGuest(foundArtist, foundGuest) && !containsGuest(wantedArtist, foundGuest) &&
      !(wanted.explicitCredit && containsGuest(wantedGuest, foundGuest))) {
    found = {std::string_view(foundTitle.c_str(), foundTitle.length()), {}, {}, {}, false, true, false};
    foundGuest = "";
  }
  if (wanted.feature && !wanted.explicitCredit &&
      !containsGuest(foundArtist, wantedGuest) && !containsGuest(wantedArtist, wantedGuest) &&
      !(found.explicitCredit && containsGuest(foundGuest, wantedGuest))) {
    wanted = {std::string_view(wantedTitle.c_str(), wantedTitle.length()), {}, {}, {}, false, true, false};
    wantedGuest = "";
  }
  if (!found.valid || !wanted.valid) return false;
  auto separateVersion = [&](String& guest, String& version, const String& peerGuest) {
    if (!guest.length() || containsGuest(foundArtist, guest) || containsGuest(wantedArtist, guest) ||
        containsGuest(peerGuest, guest)) return;
    // Longest proven complete artist name wins. A word such as "Mix" inside
    // Little Mix therefore survives; a following proven "Remix" does not.
    for (int at = guest.length() - 1; at > 0; --at) {
      if (guest[at] != ' ') continue;
      const String name = guest.substring(0, at);
      const String suffix = guest.substring(at + 1);
      if (!ArtworkTrackParts::versionText(suffix.c_str())) continue;
      if (containsGuest(foundArtist, name) || containsGuest(wantedArtist, name) || containsGuest(peerGuest, name)) {
        version = suffix;
        guest = name;
        return;
      }
    }
  };
  separateVersion(foundGuest, foundVersion, wantedGuest);
  separateVersion(wantedGuest, wantedVersion, foundGuest);
  // Repeat once so a guest proven on one side can resolve the other side too.
  separateVersion(foundGuest, foundVersion, wantedGuest);
  if (wantedGuest.length()) {
    const String actualCredits = foundArtist + " & " + foundGuest;
    const String requestedCredits = wantedArtist + " & " + wantedGuest;
    // Artist fields and title credits can distribute the same participants
    // differently. Check their union, and reject every unrequested credit.
    if (!containsGuest(actualCredits, wantedGuest) ||
        !containsGuest(requestedCredits, foundArtist) ||
        (foundGuest.length() && !containsGuest(requestedCredits, foundGuest))) return false;
  }
  auto comparisonTitle = [&](const ArtworkTrackParts::Parts& parts, const String& version) {
    String result = copy(parts.main);
    for (const auto piece : {parts.version, parts.tail, std::string_view(version.c_str(), version.length())}) {
      if (!piece.empty()) { result += ' '; result += copy(piece); }
    }
    return result;
  };
  // All views are consumed before either owning String is changed.
  const String cleanFound = comparisonTitle(found, foundVersion);
  const String cleanWanted = comparisonTitle(wanted, wantedVersion);
  foundTitle = cleanFound;
  wantedTitle = cleanWanted;
  return true;
}

static bool exactTrackMatch(String foundArtist, String foundTitle,
                            const String& wantedArtist, String wantedTitle,
                            bool allowStudioMix = false, bool allowTitleTypos = false,
                            const std::vector<String>* verifiedAliases = nullptr) {

  if (!prepareArtworkTitles(foundArtist, wantedArtist, foundTitle, wantedTitle, verifiedAliases)) return false;

  auto baseTitle = [&](String value) {
    // Stores often name the original studio mix in parentheses (California
    // (Tchad Blake Mix)). Only relax this subtitle, never the credited artist,
    // and never accept live/demo/remix/tribute versions for a plain title.
    if (allowStudioMix && !ArtworkTrackParts::versionText(wantedTitle.c_str()) && value.endsWith(")")) {
      const int at = value.lastIndexOf(" (");
      if (at > 0) {
        const String suffix = normalizeArtworkText(value.substring(at + 2, value.length() - 1));
        bool differentVersion = false;
        for (const char* marker : {"remix", "live", "acoustic", "demo", "karaoke", "tribute",
                                   "instrumental", "extended", "cover version", "club mix", "club edit",
                                   "club version", "dance mix", "festival mix", "dub mix", "sped", "slowed"}) {
          if (suffix.indexOf(marker) >= 0) differentVersion = true;
        }
        if (!differentVersion && (suffix.endsWith(" mix") || suffix == "stereo" || suffix == "mono")) {
          value.remove(at);
        }
      }
    }
    value = normalizeArtworkText(value);
    const char* versionSuffixes[] = {
      " country version", " radio version", " album version", " single version",
      " radio edit", " single edit", " album edit", " original mix",
      " remastered", " remaster", " clean version", " explicit version"
    };
    for (const char* suffix : versionSuffixes) {
      size_t valueLength = value.length();
      size_t suffixLength = strlen(suffix);
      if (valueLength > suffixLength && value.endsWith(suffix)) {
        value.remove(valueLength - suffixLength);
        value.trim();
        break;
      }
    }
    return value;
  };

  String expectedTitle = baseTitle(wantedTitle);
  String actualTitle = baseTitle(foundTitle);
  auto sameVersion = [&]() {
    const auto expectedParts = ArtworkTitleMatch::splitSubtitle(wantedTitle.c_str());
    const auto actualParts = ArtworkTitleMatch::splitSubtitle(foundTitle.c_str());
    if (!expectedParts.valid || !actualParts.valid) return false;
    const String expectedNote = normalizeArtworkText(String(expectedParts.subtitle.data(), expectedParts.subtitle.size()));
    const String actualNote = normalizeArtworkText(String(actualParts.subtitle.data(), actualParts.subtitle.size()));
    const bool expectedProtected = ArtworkTitleMatch::protectedSubtitle(expectedNote.c_str());
    const bool actualProtected = ArtworkTitleMatch::protectedSubtitle(actualNote.c_str());
    if (expectedProtected || actualProtected) return expectedNote == actualNote;
    // Without an explicit boundary a typo allowance must not rename a remixer.
    return !ArtworkTrackParts::versionText(expectedTitle.c_str()) &&
           !ArtworkTrackParts::versionText(actualTitle.c_str());
  };
  return artworkArtistsMatch(foundArtist, wantedArtist, verifiedAliases) &&
         expectedTitle.length() && (expectedTitle == actualTitle ||
           ArtworkTitleMatch::dottedInitialism(foundTitle.c_str(), wantedTitle.c_str()) ||
           ArtworkTitleMatch::dottedInitialism(wantedTitle.c_str(), foundTitle.c_str()) ||
           (allowTitleTypos && sameVersion() && ArtworkTitleMatch::minorTypo(expectedTitle.c_str(), actualTitle.c_str())));
}

static bool subtitleTrackMatch(const String& foundArtist, String foundTitle,
                                const String& wantedArtist, String wantedTitle,
                                const std::vector<String>* verifiedAliases = nullptr) {
  if (!artworkArtistsMatch(foundArtist, wantedArtist, verifiedAliases)) return false;
  if (!prepareArtworkTitles(foundArtist, wantedArtist, foundTitle, wantedTitle, verifiedAliases)) return false;
  const auto found = ArtworkTitleMatch::splitSubtitle(std::string_view(foundTitle.c_str(), foundTitle.length()));
  const auto wanted = ArtworkTitleMatch::splitSubtitle(std::string_view(wantedTitle.c_str(), wantedTitle.length()));
  if (!found.valid || !wanted.valid || found.main.empty() || wanted.main.empty()) return false;
  // One missing subtitle is acceptable; two different explicit subtitles are
  // not assumed equivalent. Exact/typo full-title matching already ran first.
  if (found.subtitle.empty() == wanted.subtitle.empty()) return false;
  const auto annotation = found.subtitle.empty() ? wanted.subtitle : found.subtitle;
  const String normalizedAnnotation = normalizeArtworkText(String(annotation.data(), annotation.size()));
  if (ArtworkTitleMatch::protectedSubtitle(normalizedAnnotation.c_str())) return false;
  const String foundMain = normalizeArtworkText(String(found.main.data(), found.main.size()));
  const String wantedMain = normalizeArtworkText(String(wanted.main.data(), wanted.main.size()));
  return foundMain == wantedMain || ArtworkTitleMatch::minorTypo(wantedMain.c_str(), foundMain.c_str());
}

// A parenthetical containing ONLY the complete, confirmed performer credit is
// metadata, not a guessed subtitle. This also works for a verified Single/EP.
static bool artistCreditTitleMatch(const String& foundArtist, String foundTitle,
                                   const String& wantedArtist, String wantedTitle,
                                const std::vector<String>* verifiedAliases = nullptr) {
  if (!artworkArtistsMatch(foundArtist, wantedArtist, verifiedAliases)) return false;
  if (!prepareArtworkTitles(foundArtist, wantedArtist, foundTitle, wantedTitle, verifiedAliases)) return false;
  const auto found = ArtworkTitleMatch::splitSubtitle(foundTitle.c_str());
  const auto wanted = ArtworkTitleMatch::splitSubtitle(wantedTitle.c_str());
  if (!found.valid || !wanted.valid || found.subtitle.empty() || !wanted.subtitle.empty()) return false;
  const String annotation = normalizeArtworkText(String(found.subtitle.data(), found.subtitle.size()));
  if (!artworkArtistsMatch(annotation, foundArtist, verifiedAliases) || !artworkArtistsMatch(foundArtist, annotation, verifiedAliases)) return false;
  const String foundMain = normalizeArtworkText(String(found.main.data(), found.main.size()));
  const String wantedMain = normalizeArtworkText(String(wanted.main.data(), wanted.main.size()));
  if (foundMain != wantedMain) return false;
  return true;
}

// Only evidence from this result row can qualify its own release for recovery.
struct CreditEvidence {
  bool swapped = false;
  bool recoveryOnly = false;
};

// Reconcile explicit featured credits across artist/title fields only after
// the established exact matcher failed. This never changes displayed metadata.
static bool contextualCreditTrackMatch(const String& foundArtist, const String& foundTitle,
                                      const String& wantedArtist, const String& wantedTitle,
                                      const std::vector<String>* verifiedAliases = nullptr,
                                      const char** reason = nullptr, CreditEvidence* evidence = nullptr) {
  auto reject = [&](const char* message) { if (reason) *reason = message; return false; };
  if (foundArtist.length() > 384 || wantedArtist.length() > 384 ||
      foundTitle.length() > 384 || wantedTitle.length() > 384) return reject("credit/title too long");
  const auto fa = ArtworkTrackParts::parse(foundArtist.c_str());
  const auto wa = ArtworkTrackParts::parse(wantedArtist.c_str());
  const auto ft = ArtworkTrackParts::parse(foundTitle.c_str());
  const auto wt = ArtworkTrackParts::parse(wantedTitle.c_str());
  if (!fa.valid || !wa.valid || !ft.valid || !wt.valid) return reject("malformed feature credit");
  if ((fa.feature && !fa.explicitCredit) || (wa.feature && !wa.explicitCredit) ||
      (ft.feature && !ft.explicitCredit) || (wt.feature && !wt.explicitCredit))
    return reject("ambiguous with credit");
  auto copy = [](std::string_view value) { return String(value.data(), value.size()); };
  // The old matcher resolves unbracketed remix/name ambiguity. This fallback
  // deliberately needs explicit version boundaries or a proven full guest name.
  for (const auto* parts : {&ft, &wt}) {
    if (parts->feature && ArtworkTrackParts::versionText(parts->guest) &&
        !artworkArtistsMatch(foundArtist, copy(parts->guest), verifiedAliases, true) &&
        !artworkArtistsMatch(wantedArtist, copy(parts->guest), verifiedAliases, true))
      return reject("ambiguous guest/version boundary");
  }
  auto titleOnly = [&](const ArtworkTrackParts::Parts& parts) {
    String value = copy(parts.main);
    for (const auto piece : {parts.version, parts.tail}) {
      if (!piece.empty()) { value += ' '; value += copy(piece); }
    }
    return value;
  };
  const String cleanFound = titleOnly(ft), cleanWanted = titleOnly(wt);
  // Reuse the exact title/version rules, with identical artist identity.
  // Never combine this extra credit tolerance with typo or subtitle tolerance.
  if (!exactTrackMatch(foundArtist, cleanFound, foundArtist, cleanWanted))
    return reject("title or recording version differs");
  auto credits = [&](std::string_view first, std::string_view second = {}, bool keepSlash = false) {
    String value = copy(first);
    if (!second.empty()) { value += " & "; value += copy(second); }
    value.replace(" + ", " & ");
    return normalizeArtworkText(value, keepSlash);
  };
  const String foundMain = credits(fa.main), wantedMain = credits(wa.main);
  const String foundGuests = credits(fa.guest, ft.guest), wantedGuests = credits(wa.guest, wt.guest);
  const auto verdict = ArtworkCreditPolicy::compare(
      ArtworkCreditPolicy::split(foundMain.c_str()), ArtworkCreditPolicy::split(foundGuests.c_str()),
      ArtworkCreditPolicy::split(wantedMain.c_str()), ArtworkCreditPolicy::split(wantedGuests.c_str()),
      [&](std::string_view left, std::string_view right) {
        return left == right || artworkArtistsMatch(copy(left), copy(right), verifiedAliases);
      });
  if (evidence) {
    evidence->swapped = verdict.swapped;
    if (!verdict.matched() && (fa.feature || ft.feature) && (wa.feature || wt.feature) &&
        normalizeArtworkText(cleanFound) == normalizeArtworkText(cleanWanted) &&
        ArtworkCreditPolicy::reciprocalDuo(
            ArtworkCreditPolicy::split(foundMain.c_str()), ArtworkCreditPolicy::split(foundGuests.c_str()),
            ArtworkCreditPolicy::split(wantedMain.c_str()), ArtworkCreditPolicy::split(wantedGuests.c_str()))) {
      evidence->recoveryOnly = true;
      return true;
    }
    // Keep literal slashes only on a second pass after the ordinary checks.
    if (!verdict.matched() && (foundArtist.indexOf('/') >= 0 || foundTitle.indexOf('/') >= 0 ||
                               wantedArtist.indexOf('/') >= 0 || wantedTitle.indexOf('/') >= 0)) {
      evidence->recoveryOnly = ArtworkCreditPolicy::slashGuest(
          ArtworkCreditPolicy::split(credits(fa.main, {}, true).c_str()),
          ArtworkCreditPolicy::split(credits(fa.guest, ft.guest, true).c_str()),
          ArtworkCreditPolicy::split(credits(wa.main, {}, true).c_str()),
          ArtworkCreditPolicy::split(credits(wa.guest, wt.guest, true).c_str()));
      if (evidence->recoveryOnly) return true;
    }
  }
  if (reason) *reason = ArtworkCreditPolicy::label(verdict.reason);
  return verdict.matched();
}

static String confirmedPrimaryArtist(const String& artist, bool confirmed) {
  if (!confirmed || artist.length() > 384) return artist;
  const auto parts = ArtworkTrackParts::parse(artist.c_str());
  if (!parts.valid || !parts.feature || !parts.explicitCredit ||
      !parts.version.empty() || !parts.tail.empty() || ArtworkTrackParts::versionText(parts.guest)) return artist;
  return String(parts.main.data(), parts.main.size());
}

// MusicBrainz may confirm the requested full feature credit without an album image,
// while a store credits the SAME original recording only to its main artist.
// The caller must have that exact, per-search proof. Never use a fuzzy title,
// inferred alias, conflicting explicit guest, or additional primary artist.
static bool confirmedGuestTrackMatch(const String& foundArtist, const String& foundTitle,
                                     const String& wantedArtist, const String& wantedTitle) {
  if (foundArtist.length() > 384 || foundTitle.length() > 384 || wantedTitle.length() > 384) return false;
  const String primary = confirmedPrimaryArtist(wantedArtist, true);
  if (primary == wantedArtist || ArtworkTrackParts::parse(foundArtist.c_str()).feature ||
      ArtworkTrackParts::parse(foundTitle.c_str()).feature || ArtworkTrackParts::parse(wantedTitle.c_str()).feature) return false;
  return artworkArtistsMatch(foundArtist, primary) && artworkArtistsMatch(primary, foundArtist) &&
         exactTrackMatch(foundArtist, foundTitle, primary, wantedTitle);
}

static bool artworkMatchNeedsVerifiedAlbum(int quality) {
  return quality <= 2; // Studio-mix and optional-subtitle matches require ownership proof.
}

static const char* artworkMatchLabel(int quality) {
  return quality == -2 ? "soundtrack-context" : quality == -1 ? "contextual-credit" : quality == 4 ? "exact" : quality == 3 ? "minor-title-typo" :
         quality == 2 ? "studio-title" : "subtitle";
}

static void addUniqueArtworkCandidate(std::vector<String>& urls, const String& url) {
  if (!url.length()) return;
  for (const String& existing : urls) {
    if (existing == url) return;
  }
  urls.push_back(url);
}

static bool isMusicBrainzMbid(const String& value) {
  if (value.length() != 36) return false;
  for (size_t i = 0; i < value.length(); ++i) {
    const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
    const char character = value[i];
    if ((separator && character != '-') ||
        (!separator && !isxdigit(static_cast<unsigned char>(character)))) {
      return false;
    }
  }
  return true;
}

static bool isCompilationArtist(String artist) {
  artist.trim();
  artist.toLowerCase();
  return artist == "various artists" || artist == "various" || artist == "v/a" ||
         artist == "va" || artist == "v.a." || artist == "various performers" ||
         artist == "[various artists]";
}

enum class AlbumArtworkKind { Album, Single, ArtistCollection, Unverified, Compilation, Soundtrack, SubtitleSingle, CreditRecovery };

static bool artworkMatchAllowsRelease(int quality, AlbumArtworkKind kind) {
  if (!quality) return false; // A shared cover alone never identifies the recording.
  // Movie context is admitted only after the SAME collection ID confirms both
  // its soundtrack type and the title relationship. No generic VA fallback.
  if (quality == -2) return kind == AlbumArtworkKind::Soundtrack;
  // A recording-context match can use a verified own Single/EP too, but never
  // gains an unverified, compilation or live/collection fallback.
  if (kind == AlbumArtworkKind::CreditRecovery) return quality == -1;
  if (quality == -1) return kind == AlbumArtworkKind::Album || kind == AlbumArtworkKind::Single;
  return !artworkMatchNeedsVerifiedAlbum(quality) || kind == AlbumArtworkKind::Album;
}

static bool compilationAlbumTitle(const String& title) {
  return ArtworkReleaseRank::collectionTitle(std::string_view(title.c_str(), title.length()));
}

static bool albumArtistOwnsTrack(const String& albumArtist, const String& trackArtist,
                                 const std::vector<String>* verifiedAliases = nullptr) {
  // An album by one participant in a duet is still an artist-owned release.
  return albumArtist.length() && !isCompilationArtist(albumArtist) &&
         artworkArtistsMatch(trackArtist, albumArtist, verifiedAliases);
}

static bool musicBrainzSecondaryType(JsonObject group, const char* wanted) {
  JsonArray types = group["secondary-types"].as<JsonArray>();
  for (JsonVariant type : types) {
    if (type.as<String>() == wanted) return true;
  }
  return false;
}

static String musicBrainzArtistCredit(JsonArray credits) {
  String result;
  for (JsonVariant credit : credits) {
    if (credit.is<JsonObject>()) {
      String name = credit["name"] | "";
      if (!name.length()) name = credit["artist"]["name"] | "";
      result += name;
      result += credit["joinphrase"] | "";
    } else if (credit.is<const char*>()) result += credit.as<String>();
  }
  return result;
}

static AlbumArtworkKind albumArtworkKind(const String& albumArtist, const String& trackArtist,
                                         const String& albumTitle, const String& primaryType = "",
                                         bool collection = false,
                                         const std::vector<String>* verifiedAliases = nullptr) {
  if (isCompilationArtist(albumArtist) ||
      (albumArtist.length() && !albumArtistOwnsTrack(albumArtist, trackArtist, verifiedAliases))) {
    return AlbumArtworkKind::Compilation;
  }
  if (!albumArtist.length()) return AlbumArtworkKind::Unverified;
  if (collection || compilationAlbumTitle(albumTitle) ||
      ArtworkReleaseRank::collectionMetadata("", "", primaryType.c_str())) return AlbumArtworkKind::ArtistCollection;
  String lower = albumTitle;
  lower.toLowerCase();
  if (primaryType == "Single" || primaryType == "EP" || primaryType == "single" || primaryType == "ep" ||
      lower.endsWith(" - single") || lower.endsWith(" - ep")) return AlbumArtworkKind::Single;
  return AlbumArtworkKind::Album;
}

static String albumTitleForSearch(String title) {
  const auto parts = ArtworkTrackParts::parse(title.c_str());
  if (parts.feature && parts.valid && parts.explicitCredit) {
    String query(parts.main.data(), parts.main.size());
    for (const auto piece : {parts.version, parts.tail}) {
      if (!piece.empty()) { query += ' '; query += String(piece.data(), piece.size()); }
    }
    title = query;
  }
  String lower = title;
  lower.toLowerCase();

  const char* versionSuffixes[] = {
    " (country version)", " country version", " (acoustic version)", " acoustic version",
    " (radio version)", " radio version", " (radio edit)", " radio edit",
    " (live version)", " live version", " (album version)", " album version",
    " (single version)", " single version"
  };
  for (const char* suffix : versionSuffixes) {
    size_t length = strlen(suffix);
    if (lower.length() > length && lower.endsWith(suffix)) {
      title.remove(title.length() - length);
      break;
    }
  }
  title.trim();
  return title;
}

static String soundtrackAnnotation(const String& title) {
  const auto parts = ArtworkTitleMatch::splitSubtitle(title.c_str());
  if (!parts.valid || parts.main.empty() || parts.subtitle.size() < 3) return "";
  const auto note = parts.subtitle;
  // One complete trailing group only; another version/feature group must not
  // disappear behind the movie name, even if it is separately well balanced.
  if (!((note.front() == '(' && note.back() == ')') || (note.front() == '[' && note.back() == ']'))) return "";
  const auto inner = note.substr(1, note.size() - 2);
  if (inner.find_first_of("()[]") != std::string_view::npos) return "";
  return normalizeArtworkText(String(inner.data(), inner.size()));
}

static bool soundtrackReleaseMatches(const String& wantedTitle, const String& albumTitle,
                                     const String& genre = "", bool requireType = false) {
  if (wantedTitle.length() > 384 || albumTitle.length() > ArtworkSoundtrackMatch::MAX_TEXT) return false;
  const String note = soundtrackAnnotation(albumTitleForSearch(wantedTitle));
  if (!note.length()) return false;
  const String release = normalizeArtworkText(albumTitle);
  if (!ArtworkSoundtrackMatch::relatedRelease(note.c_str(), release.c_str())) return false;
  const String normalizedGenre = normalizeArtworkText(genre);
  return !requireType || ArtworkSoundtrackMatch::soundtrackMetadata(normalizedGenre.c_str(), release.c_str());
}

static bool soundtrackTrackMatch(const String& foundArtist, String foundTitle,
                                 const String& wantedArtist, String wantedTitle, const String& albumTitle,
                                 const std::vector<String>* verifiedAliases = nullptr) {
  if (foundTitle.length() > 384 || wantedTitle.length() > 384 ||
      foundArtist.length() > 384 || wantedArtist.length() > 384) return false;
  if (!artworkArtistsMatch(foundArtist, wantedArtist, verifiedAliases) ||
      !prepareArtworkTitles(foundArtist, wantedArtist, foundTitle, wantedTitle, verifiedAliases)) return false;
  const auto found = ArtworkTitleMatch::splitSubtitle(foundTitle.c_str());
  const auto wanted = ArtworkTitleMatch::splitSubtitle(wantedTitle.c_str());
  if (!found.valid || !wanted.valid || !found.subtitle.empty() || wanted.subtitle.empty()) return false;
  const String foundMain = normalizeArtworkText(String(found.main.data(), found.main.size()));
  const String wantedMain = normalizeArtworkText(String(wanted.main.data(), wanted.main.size()));
  // Never combine soundtrack tolerance with a misspelled title, missing guest,
  // shortened artist or a different recording version.
  return foundMain.length() && foundMain == wantedMain && soundtrackReleaseMatches(wantedTitle, albumTitle);
}

struct StoreArtworkAlbum {
  String id;
  String title;
  String cover;
  String trackArtist;
  int quality;
  String releaseDate;
  AlbumArtworkKind kind = AlbumArtworkKind::Unverified;
  bool sharedVersions = false;
  bool subtitleEvidence = false;
  CreditEvidence evidence{};
};

// Called only after looking up this exact store album ID. An ordinary owner
// keeps its original rank. A different owner needs proof of a reciprocal swap,
// not merely a guest credit, a similar name or an artist alias.
static AlbumArtworkKind storeArtworkKind(const StoreArtworkAlbum& album, const String& requestedArtist,
                                          const String& owner, const String& title, const String& type,
                                          bool collection, const std::vector<String>* aliases) {
  AlbumArtworkKind kind = albumArtworkKind(owner, album.trackArtist, title, type, collection, aliases);
  if (album.quality != -1) return kind;
  if (kind == AlbumArtworkKind::Compilation && album.evidence.swapped) {
    const auto primary = ArtworkTrackParts::parse(requestedArtist.c_str()).main;
    const String name = normalizeArtworkText(String(primary.data(), primary.size()));
    if (!name.length() || normalizeArtworkText(owner) != name) return kind;
    // Keep the release-type, compilation, VA and collection checks intact.
    kind = albumArtworkKind(owner, owner, title, type, collection);
  } else if (!album.evidence.recoveryOnly) return kind;
  if (kind == AlbumArtworkKind::Album || kind == AlbumArtworkKind::Single)
    return AlbumArtworkKind::CreditRecovery;
  return kind;
}

static bool isStoreAlbumId(const String& id) {
  if (!id.length() || id.length() > 20 || id == "0") return false;
  for (size_t i = 0; i < id.length(); ++i) {
    if (id[i] < '0' || id[i] > '9') return false;
  }
  return true;
}

// Only inspect results already in the document. Reuse an existing weak match
// (Deezer) or submit one ID to the normal lookup if no track matched (iTunes).
static void findSharedSingle(JsonArray tracks, bool itunes, const String& artist, const String& title,
                             std::vector<StoreArtworkAlbum>& albums) {
  for (const auto& album : albums) if (album.quality > 2 || album.quality < 0) return;
  ArtworkSharedSingle::Evidence evidence;
  for (JsonObject row : tracks) {
    const char* owner = itunes ? (row["artistName"] | "") : (row["artist"]["name"] | "");
    const char* release = itunes ? (row["collectionName"] | "") : (row["album"]["title"] | "");
    if (!ArtworkSharedSingle::releaseMatches(artist.c_str(), title.c_str(), owner, release)) continue;
    const char* track = itunes ? (row["trackName"] | "") : (row["title"] | "");
    const uint64_t number = itunes ? row["collectionId"].as<uint64_t>() : row["album"]["id"].as<uint64_t>();
    if (!evidence.observe(number, ArtworkSharedSingle::variant(title.c_str(), track))) continue;
    const String id = itunes ? row["collectionId"].as<String>() : row["album"]["id"].as<String>();
    if (!isStoreAlbumId(id)) continue;
    if (albums.empty()) {
      String cover = itunes ? (row["artworkUrl100"] | "") : (row["album"]["cover_medium"] | "");
      if (!cover.length()) continue;
      if (itunes) cover.replace("100x100bb", "250x250bb");
      albums.push_back({id, release, cover, owner, 0, ""});
    }
    for (auto& album : albums) {
      if (album.id != id) continue;
      album.sharedVersions = true;
      return;
    }
  }
}

// Some Deezer rows list just the primary artist and put the full duet in
// parentheses. Use this only to request proof, never to accept artwork.
static bool deezerCreditHint(const String& foundTitle, const String& wantedArtist, const String& wantedTitle) {
  const auto parts = ArtworkTrackParts::parse(wantedTitle.c_str());
  if (!parts.valid || !parts.explicitCredit || parts.guest.empty()) return false;
  const String expected = wantedArtist + " & " + String(parts.guest.data(), parts.guest.size());
  return artistCreditTitleMatch(expected, foundTitle, wantedArtist, wantedTitle);
}

// Bind detailed credits to the SAME track, album and primary artist IDs. A
// search row's single artist.name is not the complete recording credit.
static String verifiedDeezerCredits(JsonObject detail, JsonObject searchTrack) {
  const String trackId = searchTrack["id"].as<String>();
  const String albumId = searchTrack["album"]["id"].as<String>();
  const String artistId = searchTrack["artist"]["id"].as<String>();
  const String primary = searchTrack["artist"]["name"] | "";
  if (!isStoreAlbumId(trackId) || !isStoreAlbumId(albumId) || !isStoreAlbumId(artistId) ||
      detail["id"].as<String>() != trackId || detail["album"]["id"].as<String>() != albumId ||
      detail["artist"]["id"].as<String>() != artistId ||
      !artworkArtistsMatch(detail["artist"]["name"] | "", primary) ||
      !exactTrackMatch(primary, detail["title"] | "", primary, searchTrack["title"] | "")) return "";
  JsonArray contributors = detail["contributors"].as<JsonArray>();
  if (contributors.size() < 2 || contributors.size() > ArtworkCreditPolicy::MAX_CREDITS) return "";
  bool primaryPresent = false;
  String main, guests;
  for (JsonObject contributor : contributors) {
    const String id = contributor["id"].as<String>();
    const String name = contributor["name"] | "";
    const String role = contributor["role"] | "";
    if (!isStoreAlbumId(id) || !name.length() || name.length() > 96) return "";
    if (role != "Main" && role != "Featured") continue;
    if (id == artistId && role == "Main" && artworkArtistsMatch(name, primary)) primaryPresent = true;
    String& target = role == "Main" ? main : guests;
    if (target.length()) target += " & ";
    target += name;
    if (main.length() + guests.length() > ArtworkCreditPolicy::MAX_CREDIT_BYTES) return "";
  }
  if (!primaryPresent) return "";
  if (guests.length()) main += " feat. " + guests;
  return main;
}

static void rankStoreArtworkAlbums(std::vector<StoreArtworkAlbum>& albums) {
  auto release = [](const StoreArtworkAlbum& album) -> ArtworkReleaseRank::Release {
    return {std::string_view(album.title.c_str(), album.title.length()),
            std::string_view(album.releaseDate.c_str(), album.releaseDate.length()), album.quality,
            album.kind == AlbumArtworkKind::Compilation || album.kind == AlbumArtworkKind::ArtistCollection,
            album.kind == AlbumArtworkKind::Single};
  };
  std::stable_sort(albums.begin(), albums.end(), [&](const StoreArtworkAlbum& a, const StoreArtworkAlbum& b) {
    return ArtworkReleaseRank::prefer(release(a), release(b));
  });
}

// Shared across songs on the single artwork worker, including retry scheduling.
static AlbumSearchPolicy::MusicBrainzPause musicBrainzPause;

std::vector<String> ArtworkCache::resolveAlbumArtworkUrls(const String& artist, const String& title,
                                                           AlbumArtworkProvider provider, uint32_t deadlineMs,
                                                           AlbumArtworkFallbacks& fallbacks,
                                                           AlbumArtworkSearch& search) {
  std::vector<String> urls;
  const ArtworkPhaseTrace providerWork("provider-work");
  // The provider cap limits NEW network work, not ranking an already parsed
  // document. Ranking owns the shared metadata window, preserving late albums.
  const uint32_t requestStartedMs = millis();
  const uint32_t requestDeadlineMs = deadlineRemaining(deadlineMs) > AlbumSearchPolicy::PROVIDER_BUDGET_MS
      ? requestStartedMs + AlbumSearchPolicy::PROVIDER_BUDGET_MS : deadlineMs;
  const auto titleView = ArtworkTitleMatch::withoutBroadcastYear(std::string_view(title.c_str(), title.length()));
  const auto lookupView = ArtworkTitleMatch::withoutBiographicalNote(titleView);
  const auto cleanedTitle = ArtworkTitleCleanup::normalize(lookupView);
  const auto annotatedTitle = cleanedTitle.changed ? cleanedTitle.view() : lookupView;
  const auto providerTitle = ArtworkTitleCleanup::withoutBroadcastFilmNote(annotatedTitle);
  const String lookupTitle(providerTitle.data(), providerTitle.size());
  const String artistQuery = encodeArtworkQuery(confirmedPrimaryArtist(artist, search.confirmedRecordingCredits));
  const String titleQuery = encodeArtworkQuery(albumTitleForSearch(lookupTitle));
  ArtworkJson::Allocator jsonAllocator;
  JsonDocument doc(&jsonAllocator);
  auto cancelled = [&]() {
    if (OtaAccess::paused()) return true;
    PlayerStateSnapshot current = PlayerState::instance().snapshot();
    return !audioConnectionReady || !current.playing || current.artist != artist || current.title != title;
  };
  auto titleQuality = [&](const String& foundArtist, const String& foundTitle, const std::vector<String>* verifiedAliases = nullptr) {
    if (exactTrackMatch(foundArtist, foundTitle, artist, title, false, false, verifiedAliases)) return 4;
    if (lookupTitle != title && exactTrackMatch(foundArtist, foundTitle, artist, lookupTitle, false, false, verifiedAliases)) return 4;
    if (artistCreditTitleMatch(foundArtist, foundTitle, artist, lookupTitle, verifiedAliases)) return 4;
    if (exactTrackMatch(foundArtist, foundTitle, artist, lookupTitle, false, true, verifiedAliases)) return 3;
    if (exactTrackMatch(foundArtist, foundTitle, artist, lookupTitle, true, true, verifiedAliases)) return 2;
    return subtitleTrackMatch(foundArtist, foundTitle, artist, lookupTitle, verifiedAliases) ? 1 : 0;
  };
  auto addCandidate = [&](const String& url, AlbumArtworkKind kind, const String& albumTitle) {
    std::vector<String>* target = &urls;
    const char* label = "verified artist album";
    switch (kind) {
      case AlbumArtworkKind::Single: target = &fallbacks.singles; label = "artist single/EP fallback"; break;
      case AlbumArtworkKind::SubtitleSingle:
        target = &fallbacks.subtitleSingles; label = "verified subtitled single"; break;
      case AlbumArtworkKind::ArtistCollection:
        target = &fallbacks.artistCollections; label = "artist collection fallback"; break;
      case AlbumArtworkKind::Unverified: target = &fallbacks.unverified; label = "unverified album fallback"; break;
      case AlbumArtworkKind::Compilation: target = &fallbacks.compilations; label = "compilation fallback"; break;
      case AlbumArtworkKind::Soundtrack: label = "verified soundtrack"; break;
      case AlbumArtworkKind::CreditRecovery:
        target = &search.creditCovers; label = "verified recording credit fallback"; break;
      case AlbumArtworkKind::Album: break;
    }
    if (!url.length()) return;
    for (const String& existing : *target) if (existing == url) return;
    const size_t before = target->size();
    const bool directFallback = kind != AlbumArtworkKind::Album && url.indexOf("coverartarchive.org/") < 0;
    auto archiveCandidate = std::find_if(target->begin(), target->end(), [](const String& candidate) {
      return candidate.indexOf("coverartarchive.org/") >= 0;
    });
    if (before >= 4) {
      // A long list of MB compilation releases must not crowd out a small,
      // directly downloadable store image for the same fallback category.
      if (!directFallback || archiveCandidate == target->end()) return;
      target->erase(archiveCandidate);
      archiveCandidate = std::find_if(target->begin(), target->end(), [](const String& candidate) {
        return candidate.indexOf("coverartarchive.org/") >= 0;
      });
    }
    if (directFallback) target->insert(archiveCandidate, url);
    else target->push_back(url);
    albumArtTrace("%s: %s", label, albumTitle.c_str());
  };

  static unsigned long lastMusicBrainzRequestMs = 0;
  auto waitForMusicBrainz = [&]() {
    // Also covers artist alias requests.
    if (musicBrainzPause.remaining(millis())) return false;
    while (lastMusicBrainzRequestMs && millis() - lastMusicBrainzRequestMs < 1100) {
      if (cancelled() || deadlineReached(requestDeadlineMs)) return false;
      vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (cancelled() || deadlineReached(requestDeadlineMs)) return false;
    lastMusicBrainzRequestMs = millis();
    return true;
  };
  auto fetchMusicBrainz = [&](const String& url, JsonDocument* target = nullptr) {
    if (!search.musicBrainz.canRequest() || !waitForMusicBrainz()) return false;
    search.musicBrainz.requestStarted();
    if (search.musicBrainz.retrying()) albumArtTrace("MusicBrainz retry: starting one API request");
    int status = 0;
    uint32_t retryAfterMs = 0;
    const bool ok = fetchArtworkJson(url, target ? *target : doc, deadlineMs, cancelled, &status, requestDeadlineMs, &retryAfterMs);
    musicBrainzPause.response(millis(), status, retryAfterMs);
    if (status == 503) {
      if (!search.musicBrainz.deferred()) search.retryReleaseGroup = url.indexOf("/release-group/?") >= 0;
      search.musicBrainz.serviceUnavailable();
    }
    if (status == 503 && musicBrainzPause.failures == 1 && musicBrainzPause.durationMs <= 1000)
      albumArtTrace("MusicBrainz HTTP 503: deferred until other providers finish");
    else if (status == 429 || status == 503)
      albumArtTrace("MusicBrainz HTTP %d: pausing requests for %lus", status,
                    static_cast<unsigned long>(musicBrainzPause.durationMs / 1000));
    return ok;
  };
  auto rememberArtistIdentity = [&](JsonArray credits) {
    if (search.artistIdentityAmbiguous) return;
    for (JsonObject credit : credits) {
      const String name = credit["name"] | "";
      const String canonical = credit["artist"]["name"] | "";
      const String mbid = credit["artist"]["id"] | "";
      const bool sameCredit = artworkArtistsMatch(name, artist) && artworkArtistsMatch(artist, name);
      const bool sameCanonical = artworkArtistsMatch(canonical, artist) && artworkArtistsMatch(artist, canonical);
      if (!isMusicBrainzMbid(mbid) || (!sameCredit && !sameCanonical)) continue;
      if (search.artistMbid.length() && search.artistMbid != mbid) {
        search.artistMbid = "";
        search.artistAliases.clear();
        search.artistIdentityAmbiguous = true;
        albumArtTrace("artist alias verification skipped: ambiguous artist identity");
        return;
      }
      search.artistMbid = mbid;
    }
  };
  auto loadArtistAliases = [&]() {
    // Only spend an extra request when a later result has the right title but
    // a different artist spelling. Bind aliases to an ID from a matching song,
    // and retain the same deadline, rate limit, 503 deferral and cancellation.
    if (provider == AlbumArtworkProvider::MusicBrainz ||
        search.artistAliasLookupAttempted || search.artistIdentityAmbiguous ||
        !isMusicBrainzMbid(search.artistMbid) || !search.musicBrainz.canRequest() ||
        search.musicBrainz.retrying() || cancelled() || deadlineReached(deadlineMs)) return;
    search.artistAliasLookupAttempted = true;
    ArtworkPhaseTrace phase("artist-alias-verification");
    // Keep the current provider's result list intact while checking identity.
    JsonDocument identity(doc.allocator());
    if (!fetchMusicBrainz("https://musicbrainz.org/ws/2/artist/" + search.artistMbid +
                          "?fmt=json&inc=aliases", &identity) ||
        identity["id"].as<String>() != search.artistMbid) return;
    const String canonical = identity["name"] | "";
    if (!canonical.length() || canonical.length() > 96 || isCompilationArtist(canonical)) return;
    auto isRequestedName = [&](const String& name) {
      return artworkArtistsMatch(name, artist) && artworkArtistsMatch(artist, name);
    };
    bool requestedNameVerified = isRequestedName(canonical);
    JsonArray aliases = identity["aliases"].as<JsonArray>();
    for (JsonObject alias : aliases) {
      const String type = alias["type"] | "";
      if ((type.length() && type != "Artist name") || isCompilationArtist(alias["name"] | "")) continue;
      if (isRequestedName(alias["name"] | "")) requestedNameVerified = true;
    }
    if (!requestedNameVerified) return;
    auto keepAlias = [&](const String& name) {
      if (!name.length() || name.length() > 96 || search.artistAliases.size() >= 8 ||
          isCompilationArtist(name)) return;
      addUniqueArtworkCandidate(search.artistAliases, normalizeArtworkText(name));
    };
    keepAlias(canonical);
    keepAlias(artist);
    for (JsonObject alias : aliases) {
      const String type = alias["type"] | "";
      if (!type.length() || type == "Artist name") keepAlias(alias["name"] | "");
    }
    albumArtTrace("verified artist aliases: %s (%u names, MBID %s)", canonical.c_str(),
                  static_cast<unsigned>(search.artistAliases.size()), search.artistMbid.c_str());
  };
  auto matchQuality = [&](const String& foundArtist, const String& foundTitle) {
    const int strictQuality = titleQuality(foundArtist, foundTitle);
    if (strictQuality) return strictQuality;
    if (search.confirmedRecordingCredits && confirmedGuestTrackMatch(foundArtist, foundTitle, artist, lookupTitle))
      return -1; // Verified own Album/Single only; no extra artist-alias request.
    // Test the title independently before any identity request. Never accept
    // the acronym of an arbitrary artist name, a search rank or a title alone.
    int aliasQuality = titleQuality(artist, foundTitle);
    // A title feature may need the provider's real credit to prove its guest.
    // Use the same query title only as ELIGIBILITY for identity verification;
    // acceptance below repeats full matching with the verified aliases.
    if (!aliasQuality && ArtworkTrackParts::parse(lookupTitle.c_str()).feature &&
        normalizeArtworkText(albumTitleForSearch(foundTitle)) == normalizeArtworkText(albumTitleForSearch(lookupTitle))) {
      aliasQuality = 1;
    }
    if (!aliasQuality || artworkArtistsMatch(foundArtist, artist)) return 0;
    if (search.artistAliases.empty()) loadArtistAliases();
    if (!artworkArtistsMatch(foundArtist, artist, &search.artistAliases)) return 0;
    albumArtTrace("verified artist alias match: %s = %s", foundArtist.c_str(), artist.c_str());
    return titleQuality(foundArtist, foundTitle, &search.artistAliases);
  };
  const char* rejectionReason = "artist or title differs";
  auto matchCandidate = [&](const String& foundArtist, const String& foundTitle, CreditEvidence* evidence = nullptr) {
    const int quality = matchQuality(foundArtist, foundTitle);
    if (quality) return quality; // Preserve every established fast-path decision.
    if (contextualCreditTrackMatch(foundArtist, foundTitle, artist, lookupTitle,
                                  &search.artistAliases, &rejectionReason, evidence)) return -1;
    return 0;
  };
  auto mbKind = [&](JsonObject release, const String& recordingArtist) {
    JsonObject group = release["release-group"].as<JsonObject>();
    String albumArtist = musicBrainzArtistCredit(release["artist-credit"].as<JsonArray>());
    // MusicBrainz search omits the release credit when it is identical to the
    // recording credit; an explicit Various Artists credit must override it.
    if (!albumArtist.length()) albumArtist = recordingArtist;
    const bool collection = musicBrainzSecondaryType(group, "Compilation") ||
                            musicBrainzSecondaryType(group, "Soundtrack") ||
                            musicBrainzSecondaryType(group, "DJ-mix") ||
                            musicBrainzSecondaryType(group, "Live") ||
                            musicBrainzSecondaryType(group, "Remix") ||
                            musicBrainzSecondaryType(group, "Demo");
    const String type = group["primary-type"] | "";
    AlbumArtworkKind kind = albumArtworkKind(albumArtist, recordingArtist,
                                             release["title"] | "", type, collection, &search.artistAliases);
    const String status = release["status"] | "";
    if (kind == AlbumArtworkKind::Album &&
        (type != "Album" || (status.length() && status != "Official"))) {
      kind = AlbumArtworkKind::Unverified;
    }
    return kind;
  };
  if (provider == AlbumArtworkProvider::MusicBrainz) {
    const uint32_t pausedMs = musicBrainzPause.remaining(millis());
    if (pausedMs) {
      albumArtTrace("MusicBrainz paused: %lus remaining", static_cast<unsigned long>((pausedMs + 999) / 1000));
      return urls;
    }
    if (!search.musicBrainz.canRequest()) return urls;
    // Constrain the artist at the server too. A title-only search for common
    // titles (California, Believe, ...) can omit the desired recording entirely.
    // Unquoted artist terms retain reversed-name/duet matching; the complete
    // credit is still checked strictly below before accepting any cover.
    String primaryArtist = artist;
    for (const char* separator : {",", " & ", " feat.", " featuring "}) {
      const int at = primaryArtist.indexOf(separator);
      if (at > 0) primaryArtist.remove(at);
    }
    primaryArtist = normalizeArtworkText(primaryArtist);
    primaryArtist.replace('&', ' ');
    primaryArtist.replace(',', ' ');
    if (primaryArtist == "p nk") primaryArtist = "pink";
    String ownTitle = albumTitleForSearch(lookupTitle);
    ownTitle.replace('"', ' ');
    const String recordingQuery = "recording:\"" + ownTitle + "\" AND artist:(" + primaryArtist + ")";
    const String mbUrl = "https://musicbrainz.org/ws/2/recording/?fmt=json&limit=16&query=" +
                         encodeArtworkQuery(recordingQuery);
    bool mbOk = false;
    if (!search.musicBrainz.retrying() || !search.retryReleaseGroup) {
    albumArtTrace("MusicBrainz query: %s - %s", artist.c_str(), lookupTitle.c_str());
      unsigned long requestStartedMs = millis();
      mbOk = fetchMusicBrainz(mbUrl);
      albumArtTrace("MusicBrainz response: %s (%lums)", mbOk ? "ok" : "failed",
                    static_cast<unsigned long>(millis() - requestStartedMs));
    }
    if (mbOk) {
      struct RankedAlbum {
        String groupId;
        String releaseId;
        String title;
        String date;
        int quality;
        bool cd;
      };
      std::vector<RankedAlbum> albums;
      JsonArray recordings = doc["recordings"].as<JsonArray>();
      albumArtTrace("MusicBrainz returned %u recording(s)", static_cast<unsigned>(recordings.size()));
      for (JsonObject recording : recordings) {
        if (cancelled() || deadlineReached(deadlineMs)) break;
        int score = recording["score"] | 0;
        if (score < 80 || recording["video"] == true) continue;
        String foundArtist = musicBrainzArtistCredit(recording["artist-credit"].as<JsonArray>());
        String foundTitle = recording["title"] | "";
        const int quality = matchCandidate(foundArtist, foundTitle);
        if (!quality) {
          albumArtTrace("MusicBrainz reject: %s - %s (score %d; %s)", foundArtist.c_str(),
                        foundTitle.c_str(), score, rejectionReason);
          continue;
        }
        albumArtTrace("MusicBrainz %s match: %s - %s", artworkMatchLabel(quality),
                      foundArtist.c_str(), foundTitle.c_str());
        if (quality == 4 && confirmedPrimaryArtist(artist, true) != artist &&
            exactTrackMatch(foundArtist, foundTitle, artist, lookupTitle)) {
          search.confirmedRecordingCredits = true;
        }
        rememberArtistIdentity(recording["artist-credit"].as<JsonArray>());

        JsonArray releases = recording["releases"].as<JsonArray>();
        for (JsonObject release : releases) {
          if (cancelled() || deadlineReached(deadlineMs)) break;
          const String releaseId = release["id"] | "";
          const String groupId = release["release-group"]["id"] | "";
          if (!isMusicBrainzMbid(releaseId)) continue;
          const String albumTitle = release["title"] | "";
          const AlbumArtworkKind kind = mbKind(release, foundArtist);
          if (quality == 1 && kind == AlbumArtworkKind::Single && release["status"] == "Official" &&
              release["release-group"]["primary-type"] == "Single" &&
              ArtworkSharedSingle::subtitleEvidence(artist.c_str(), lookupTitle.c_str(), foundArtist.c_str(),
                                                     foundTitle.c_str(), albumTitle.c_str())) {
            const String owner = musicBrainzArtistCredit(release["artist-credit"].as<JsonArray>());
            if (!owner.length() || ArtworkSharedSingle::same(owner.c_str(), artist.c_str()))
              addCandidate("https://coverartarchive.org/release/" + releaseId + "/front-250",
                           AlbumArtworkKind::SubtitleSingle, albumTitle);
          }
          if (!artworkMatchAllowsRelease(quality, kind)) continue;
          if (kind != AlbumArtworkKind::Album) {
            addCandidate("https://coverartarchive.org/release/" + releaseId + "/front-250", kind, albumTitle);
            continue;
          }
          String date = release["date"] | "";
          if (date.length() < 4) date = "9999";
          bool cd = false;
          JsonArray media = release["media"].as<JsonArray>();
          for (JsonObject medium : media) {
            if (medium["format"] == "CD") cd = true;
          }
          bool duplicate = false;
          for (RankedAlbum& existing : albums) {
            if (isMusicBrainzMbid(groupId) && existing.groupId == groupId) {
              if (quality > existing.quality ||
                  (quality == existing.quality && (date < existing.date ||
                   (date == existing.date && cd && !existing.cd)))) {
                existing = {groupId, releaseId, albumTitle, date, quality, cd};
              }
              duplicate = true;
              break;
            }
          }
          if (!duplicate && albums.size() < 16) albums.push_back({groupId, releaseId, albumTitle, date, quality, cd});
        }
      }
      std::stable_sort(albums.begin(), albums.end(), [](const RankedAlbum& a, const RankedAlbum& b) {
        if (a.quality != b.quality) return a.quality > b.quality;
        if (a.date != b.date) return a.date < b.date;
        return a.cd && !b.cd;
      });
      for (const RankedAlbum& album : albums) {
        if (urls.size() >= 2) break;
        addCandidate("https://coverartarchive.org/" +
                     String(isMusicBrainzMbid(album.groupId) ? "release-group/" : "release/") +
                     (isMusicBrainzMbid(album.groupId) ? album.groupId : album.releaseId) + "/front-250",
                     AlbumArtworkKind::Album, album.title);
      }
      if (!albums.empty()) addCandidate("https://coverartarchive.org/release/" + albums[0].releaseId +
                                        "/front-250", AlbumArtworkKind::Album, albums[0].title);
      albumArtTrace("MusicBrainz Cover Art Archive candidates: %u", static_cast<unsigned>(urls.size()));
    }
    doc.clear();
    if (!urls.empty()) return urls;
    // If there is no artist album, retain the named Single/EP, but give later
    // providers a chance to identify the original album before downloading it.
    if (search.musicBrainz.canRequest() && (fallbacks.singles.empty() || search.musicBrainz.retrying())) {
      const String groupQuery = "releasegroup:\"" + ownTitle + "\" AND artist:(" + primaryArtist + ")";
      if (fetchMusicBrainz("https://musicbrainz.org/ws/2/release-group/?fmt=json&limit=8&query=" +
                           encodeArtworkQuery(groupQuery))) {
        JsonArray groups = doc["release-groups"].as<JsonArray>();
        for (JsonObject group : groups) {
        if (cancelled() || deadlineReached(deadlineMs)) break;
          const String foundArtist = musicBrainzArtistCredit(group["artist-credit"].as<JsonArray>());
          const String groupId = group["id"] | "";
          const int quality = matchCandidate(foundArtist, group["title"] | "");
          if ((group["score"] | 0) < 80 || !isMusicBrainzMbid(groupId) ||
              !quality) continue;
          rememberArtistIdentity(group["artist-credit"].as<JsonArray>());
          const bool collection = musicBrainzSecondaryType(group, "Compilation") ||
                                  musicBrainzSecondaryType(group, "Soundtrack") ||
                                  musicBrainzSecondaryType(group, "Live") ||
                                  musicBrainzSecondaryType(group, "Remix");
          AlbumArtworkKind kind = albumArtworkKind(foundArtist, artist, group["title"] | "",
                                                   group["primary-type"] | "", collection, &search.artistAliases);
          const String type = group["primary-type"] | "";
          if (!type.length()) kind = AlbumArtworkKind::Unverified;
          if (!artworkMatchAllowsRelease(quality, kind)) continue;
          addCandidate("https://coverartarchive.org/release-group/" + groupId + "/front-250",
                       kind, group["title"] | "");
        }
      }
      doc.clear();
    }
  }

  if (provider == AlbumArtworkProvider::Wikipedia) {
    // One bounded request for the plain and two common disambiguated titles.
    // The full broadcast credit and recording version are still checked below.
    static AlbumSearchPolicy::ProviderPause pause;
    if (pause.remaining(millis()) || cancelled() || deadlineReached(requestDeadlineMs) ||
        !WikipediaArtwork::safeTerm(lookupTitle.c_str()) || !WikipediaArtwork::safeTerm(artist.c_str())) return urls;
    String url = "https://en.wikipedia.org/w/api.php?action=query&format=json&formatversion=2&redirects=1"
                 "&prop=description%7Cpageimages&piprop=name%7Cthumbnail&pithumbsize=250&pilicense=any&titles=";
    url += titleQuery + "%7C" + titleQuery + "%20%28song%29%7C" + titleQuery + "%20%28" + artistQuery + "%20song%29";
    int status = 0;
    uint32_t retryAfterMs = 0;
    if (!fetchArtworkJson(url, doc, deadlineMs, cancelled, &status, requestDeadlineMs, &retryAfterMs, 16384)) {
      if (status == 429 || status == 503) pause.start(millis(), 300000, retryAfterMs);
      return urls;
    }
    JsonArray pages = doc["query"]["pages"].as<JsonArray>();
    for (JsonObject page : pages) {
      if (cancelled() || deadlineReached(deadlineMs)) break;
      if ((page["ns"] | -1) != 0 || page["missing"] == true) continue;
      const auto credit = WikipediaArtwork::credit(page["description"] | "");
      if (credit.empty()) continue;
      const auto song = WikipediaArtwork::songTitle(page["title"] | "", credit);
      const String foundArtist(credit.data(), credit.size());
      const String foundTitle(song.data(), song.size());
      if (!exactTrackMatch(foundArtist, foundTitle, artist, lookupTitle, false, false, &search.artistAliases)) continue;
      JsonObject thumb = page["thumbnail"].as<JsonObject>();
      const char* cover = thumb["source"] | "";
      if (!WikipediaArtwork::thumbnail(cover, thumb["width"] | 0, thumb["height"] | 0)) continue;
      String filename = page["pageimage"] | "";
      const int dot = filename.lastIndexOf('.');
      if (dot <= 0) continue;
      filename = normalizeArtworkText(filename.substring(0, dot));
      const auto mainTitle = WikipediaArtwork::filenameTitle(song);
      if (mainTitle.empty()) continue;
      String label = normalizeArtworkText(String(mainTitle.data(), mainTitle.size()));
      filename.replace(" ", "");
      label.replace(" ", "");
      if (label.length() < 4 || filename.indexOf(label) < 0) continue;
      albumArtTrace("Wikipedia song cover: %s - %s", foundArtist.c_str(), foundTitle.c_str());
      urls.emplace_back(cover);
      break;
    }
    return urls;
  }

  if (provider == AlbumArtworkProvider::Deezer) {
    String deezerUrl = "https://api.deezer.com/search/track?q=" + artistQuery + "%20" + titleQuery + "&limit=8";
    unsigned long requestStartedMs = millis();
    bool deezerOk = fetchArtworkJson(deezerUrl, doc, deadlineMs, cancelled, nullptr, requestDeadlineMs);
    albumArtTrace("Deezer response: %s (%lums)", deezerOk ? "ok" : "failed",
                  static_cast<unsigned long>(millis() - requestStartedMs));
    if (deezerOk) {
      // Recovery rows must never consume a regular album verification slot.
      std::vector<StoreArtworkAlbum> albums, recoveryAlbums;
      JsonObject incompleteTrack, creditHint;
      JsonArray tracks = doc["data"].as<JsonArray>();
      albumArtTrace("Deezer returned %u track(s)", static_cast<unsigned>(tracks.size()));
      for (JsonObject track : tracks) {
        if (cancelled() || deadlineReached(deadlineMs)) break;
        String foundArtist = track["artist"]["name"] | "";
        String foundTitle = track["title"] | "";
        CreditEvidence evidence;
        int quality = matchCandidate(foundArtist, foundTitle, &evidence);
        if (!quality && track["contributors"].is<JsonArray>()) {
          const String credits = verifiedDeezerCredits(track, track);
          if (credits.length()) {
            quality = matchCandidate(credits, foundTitle, &evidence);
            if (quality) foundArtist = credits;
          }
        }
        // Prefer a plain title over a parenthetical credit. Both are only
        // hints for the single detail lookup after all ordinary rows failed.
        if (!quality && incompleteTrack.isNull() &&
            isStoreAlbumId(track["id"].as<String>()) && foundArtist.length() &&
            artworkArtistsMatch(artist, foundArtist, &search.artistAliases)) {
          if (exactTrackMatch(foundArtist, foundTitle, foundArtist, albumTitleForSearch(lookupTitle)))
            incompleteTrack = track;
          else if (creditHint.isNull() && deezerCreditHint(foundTitle, artist, lookupTitle))
            creditHint = track;
        }
        if (quality) {
          albumArtTrace("Deezer %s match: %s - %s", artworkMatchLabel(quality),
                        foundArtist.c_str(), foundTitle.c_str());
          const String id = track["album"]["id"].as<String>();
          if (evidence.recoveryOnly && (!albums.empty() || !fallbacks.empty() || !search.creditCovers.empty())) continue;
          auto& target = evidence.recoveryOnly ? recoveryAlbums : albums;
          bool duplicate = false;
          for (StoreArtworkAlbum& existing : target) {
            if (existing.id == id) {
              existing.quality = max(existing.quality, quality);
              duplicate = true;
            }
          }
          if (!duplicate && isStoreAlbumId(id) && target.size() < 8) {
            target.push_back({id, track["album"]["title"] | "", track["album"]["cover_medium"] | "",
                              foundArtist, quality, track["release_date"] | ""});
            target.back().evidence = evidence;
            target.back().subtitleEvidence = quality == 1 && ArtworkSharedSingle::subtitleEvidence(
                artist.c_str(), lookupTitle.c_str(), foundArtist.c_str(), foundTitle.c_str(), target.back().title.c_str());
          }
        } else albumArtTrace("Deezer reject: %s - %s (%s)", foundArtist.c_str(), foundTitle.c_str(), rejectionReason);
      }
      // Existing successful searches issue exactly the same requests as before.
      if (albums.empty() && incompleteTrack.isNull()) incompleteTrack = creditHint;
      if (albums.empty() && !incompleteTrack.isNull() &&
          deadlineRemaining(requestDeadlineMs) > 1500 && !cancelled()) {
        albumArtTrace("Deezer verifying recording credits: %s", incompleteTrack["title"] | "");
        JsonDocument detail(doc.allocator()); // PSRAM; keep the search row intact.
        if (fetchArtworkJson("https://api.deezer.com/track/" + incompleteTrack["id"].as<String>(), detail,
                             deadlineMs, cancelled, nullptr, requestDeadlineMs)) {
          const String credits = verifiedDeezerCredits(detail.as<JsonObject>(), incompleteTrack);
          const String foundTitle = incompleteTrack["title"] | "";
          CreditEvidence evidence;
          const int quality = credits.length() ? matchCandidate(credits, foundTitle, &evidence) : 0;
          if (quality) {
            albumArtTrace("Deezer detailed recording credits: %s", credits.c_str());
            auto& target = evidence.recoveryOnly ? recoveryAlbums : albums;
            target.push_back({incompleteTrack["album"]["id"].as<String>(),
                              incompleteTrack["album"]["title"] | "", incompleteTrack["album"]["cover_medium"] | "",
                              credits, quality, detail["release_date"] | ""});
            target.back().evidence = evidence;
          } else albumArtTrace("Deezer detailed credits rejected: %s", credits.length()
                                ? rejectionReason : "recording identity/credits not verified");
        }
      }
      findSharedSingle(tracks, false, artist, lookupTitle, albums);
      if (albums.empty() && fallbacks.empty() && search.creditCovers.empty()) albums.swap(recoveryAlbums);
      doc.clear();
      rankStoreArtworkAlbums(albums);
      // Search results normally omit album.artist. Verify ownership once on
      // the album endpoint, not by assuming the song artist owns the album.
      const size_t verifyCount = min<size_t>(albums.size(), 2);
      bool verificationUnavailable = false;
      for (size_t i = 0; i < verifyCount && !cancelled() && !deadlineReached(deadlineMs); ++i) {
        const StoreArtworkAlbum& album = albums[i];
        AlbumArtworkKind kind = AlbumArtworkKind::Unverified;
        String cover = album.cover;
        int lookupStatus = 0;
        const bool lookupOk = !verificationUnavailable &&
            fetchArtworkJson("https://api.deezer.com/album/" + album.id, doc, deadlineMs, cancelled, &lookupStatus, requestDeadlineMs);
        if (!lookupOk && (lookupStatus <= 0 || lookupStatus == 503)) {
          if (!verificationUnavailable) albumArtTrace("Deezer album verification unavailable; retaining remaining exact-match covers as unverified fallbacks");
          verificationUnavailable = true;
        }
        if (lookupOk &&
            doc["id"].as<String>() == album.id) {
          const String albumArtist = doc["artist"]["name"] | "";
          const String albumTitle = doc["title"] | album.title;
          kind = storeArtworkKind(album, artist, albumArtist, albumTitle, doc["record_type"] | "", false,
                                  &search.artistAliases);
          const String verifiedCover = doc["cover_medium"] | "";
          if (verifiedCover.length()) cover = verifiedCover;
          if (album.quality == 1 && album.subtitleEvidence && kind == AlbumArtworkKind::Single &&
              ArtworkSharedSingle::confirmsSingle(artist.c_str(), album.title.c_str(), albumArtist.c_str(),
                                                  doc["title"] | "", doc["record_type"] | ""))
            addCandidate(cover, AlbumArtworkKind::SubtitleSingle, albumTitle);
          if (album.sharedVersions && kind == AlbumArtworkKind::Single &&
              ArtworkSharedSingle::releaseMatches(artist.c_str(), lookupTitle.c_str(), albumArtist.c_str(), doc["title"] | "")) {
            addUniqueArtworkCandidate(fallbacks.sharedSingles, cover);
            albumArtTrace("Deezer verified shared single/EP: %s", albumTitle.c_str());
          }
          albumArtTrace("Deezer album owner: %s - %s", albumArtist.c_str(), albumTitle.c_str());
        }
        doc.clear();
        if (!artworkMatchAllowsRelease(album.quality, kind)) continue;
        addCandidate(cover, kind, album.title);
        if (!urls.empty()) break;
      }
    }
    doc.clear();
  }

  const bool alternate = provider == AlbumArtworkProvider::ITunesAlternate;
  if (!alternate && provider != AlbumArtworkProvider::ITunes) return urls;
  // Only after every normal source missed. Two searches share one provider
  // deadline and stop at the first usable cover, including singles and VA.
  const auto word = alternate && providerTitle.size() < annotatedTitle.size()
      ? ArtworkTitleCleanup::filmSearchWord(providerTitle) : std::string_view{};
  for (unsigned attempt = 0; attempt < (alternate ? 2u : 1u); ++attempt) {
    if (alternate && (cancelled() || idlePrewarmCancellationRequested() ||
        deadlineRemaining(requestDeadlineMs) < AlbumSearchPolicy::MIN_PROVIDER_BUDGET_MS)) break;
    const char* store = "";
    String itunesUrl = "https://itunes.apple.com/search?term=" + artistQuery + "%20";
    if (attempt == 0 && !word.empty()) {
      albumArtTrace("iTunes alternate search: artist + film song keyword");
      itunesUrl += encodeArtworkQuery(String(word.data(), word.size()));
    } else {
      itunesUrl += titleQuery;
      if (alternate) {
        store = attempt == 0 ? "&country=HU" : "&country=CA";
        albumArtTrace("iTunes alternate search: %s", store + 1);
      }
    }
    itunesUrl += "&entity=song&limit=16";
    itunesUrl += store;
    unsigned long requestStartedMs = millis();
    bool itunesOk = fetchArtworkJson(itunesUrl, doc, deadlineMs, cancelled, nullptr, requestDeadlineMs);
    albumArtTrace("iTunes response: %s (%lums)", itunesOk ? "ok" : "failed",
                  static_cast<unsigned long>(millis() - requestStartedMs));
    if (itunesOk && doc["results"].is<JsonArray>()) {
      // Recovery rows must never consume a regular album verification slot.
      std::vector<StoreArtworkAlbum> albums, recoveryAlbums;
      JsonArray results = doc["results"].as<JsonArray>();
      albumArtTrace("iTunes returned %u result(s)", static_cast<unsigned>(results.size()));
      for (JsonObject result : results) {
        if (cancelled() || deadlineReached(deadlineMs)) break;
        String foundArtist = result["artistName"] | "";
        String foundTitle = result["trackName"] | "";
        // A shorter query or a different storefront must never relax the
        // recording check or start further alias/context searches.
        CreditEvidence evidence;
        int quality = alternate
            ? (exactTrackMatch(foundArtist, foundTitle, artist, lookupTitle, false, false, &search.artistAliases) ? 4 : 0)
            : matchCandidate(foundArtist, foundTitle, &evidence);
        if (!quality && !alternate && !search.artistIdentityAmbiguous && result["artistId"] == ArtworkCreditPolicy::ATC_ITUNES_ID &&
            ArtworkCreditPolicy::itunesArtistAlias(result["artistId"].as<unsigned long>(),
                normalizeArtworkText(foundArtist).c_str(), normalizeArtworkText(artist).c_str()) &&
            normalizeArtworkText(foundTitle) == normalizeArtworkText(lookupTitle) &&
            exactTrackMatch(foundArtist, foundTitle, foundArtist, lookupTitle)) {
          evidence.recoveryOnly = true;
          quality = -1;
          albumArtTrace("iTunes artist identity confirmed by catalogue ID: %s", foundArtist.c_str());
        }
        if (quality) {
          albumArtTrace("iTunes %s match: %s - %s", artworkMatchLabel(quality),
                        foundArtist.c_str(), foundTitle.c_str());
          String cover = result["artworkUrl100"] | "";
          if (cover.length()) {
            cover.replace("100x100bb", "250x250bb");
            const String albumTitle = result["collectionName"] | "";
            const String albumArtist = result["collectionArtistName"] | "";
            const String id = result["collectionId"].as<String>();
            if (isCompilationArtist(albumArtist)) {
              if (!artworkMatchNeedsVerifiedAlbum(quality)) addCandidate(cover, AlbumArtworkKind::Compilation, albumTitle);
              continue;
            }
            if (evidence.recoveryOnly && (!albums.empty() || !fallbacks.empty())) continue;
            auto& target = evidence.recoveryOnly ? recoveryAlbums : albums;
            bool duplicate = false;
            for (StoreArtworkAlbum& existing : target) {
              if (existing.id == id) {
                existing.quality = max(existing.quality, quality);
                duplicate = true;
              }
            }
            if (!duplicate && isStoreAlbumId(id) && target.size() < 8) {
              target.push_back({id, albumTitle, cover, foundArtist, quality, result["releaseDate"] | ""});
              target.back().evidence = evidence;
              target.back().subtitleEvidence = quality == 1 && ArtworkSharedSingle::subtitleEvidence(
                  artist.c_str(), lookupTitle.c_str(), foundArtist.c_str(), foundTitle.c_str(), albumTitle.c_str());
            }
          }
        } else albumArtTrace("iTunes reject: %s - %s (%s)", foundArtist.c_str(), foundTitle.c_str(),
                             alternate ? "alternate search requires exact match" : rejectionReason);
      }
      // Keep established successful searches entirely on their original path.
      // Only after ALL ordinary rows failed, consider a movie annotation using
      // metadata already returned by this search, then the existing batch lookup.
      if (!alternate && albums.empty() && urls.empty()) {
        for (JsonObject result : results) {
          if (cancelled() || deadlineReached(deadlineMs) || albums.size() >= 2) break;
          const String foundArtist = result["artistName"] | "";
          const String foundTitle = result["trackName"] | "";
          const String albumTitle = result["collectionName"] | "";
          if (!soundtrackTrackMatch(foundArtist, foundTitle, artist, lookupTitle, albumTitle, &search.artistAliases)) continue;
          const String id = result["collectionId"].as<String>();
          String cover = result["artworkUrl100"] | "";
          if (!isStoreAlbumId(id) || !cover.length()) continue;
          bool duplicate = false;
          for (const StoreArtworkAlbum& existing : albums) if (existing.id == id) duplicate = true;
          if (duplicate) continue;
          cover.replace("100x100bb", "250x250bb");
          albums.push_back({id, albumTitle, cover, foundArtist, -2, result["releaseDate"] | ""});
          albumArtTrace("iTunes soundtrack-context candidate: %s - %s; verifying %s", foundArtist.c_str(),
                        foundTitle.c_str(), albumTitle.c_str());
        }
      }
      if (!alternate) findSharedSingle(results, true, artist, lookupTitle, albums);
      if (albums.empty() && urls.empty() && fallbacks.empty()) albums.swap(recoveryAlbums);
      doc.clear();
      rankStoreArtworkAlbums(albums);
      // A single batched lookup provides the real album artists. A missing
      // collectionArtistName on a song result is not ownership evidence.
      if (albums.size() > 3) albums.resize(3);
      String albumIds;
      for (const StoreArtworkAlbum& album : albums) {
        if (albumIds.length()) albumIds += ',';
        albumIds += album.id;
      }
      bool lookupOk = false;
      if (albumIds.length()) {
        ArtworkPhaseTrace phase("iTunes album-verification");
        lookupOk = fetchArtworkJson("https://itunes.apple.com/lookup?id=" + albumIds + "&entity=album" + store,
                                    doc, deadlineMs, cancelled, nullptr, requestDeadlineMs);
      }
      for (StoreArtworkAlbum& album : albums) {
        if (lookupOk) {
          JsonArray lookupResults = doc["results"].as<JsonArray>();
          for (JsonObject result : lookupResults) {
            if (result["wrapperType"] != "collection" || result["collectionId"].as<String>() != album.id) continue;
            const String albumArtist = result["artistName"] | "";
            const String albumTitle = result["collectionName"] | album.title;
            const int tracks = result["trackCount"] | 0;
            const String copyright = result["copyright"] | "";
            const String genre = result["primaryGenreName"] | "";
            const bool collection = ArtworkReleaseRank::collectionMetadata(copyright.c_str(), genre.c_str());
            album.kind = storeArtworkKind(album, artist, albumArtist, albumTitle,
                                           tracks > 0 && tracks <= 4 ? "Single" : "Album", collection,
                                           &search.artistAliases);
            if (album.quality == -2 && soundtrackReleaseMatches(lookupTitle, albumTitle, genre, true))
              album.kind = AlbumArtworkKind::Soundtrack;
            if (album.quality == 1 && album.subtitleEvidence && album.kind == AlbumArtworkKind::Single &&
                ArtworkSharedSingle::confirmsSingle(artist.c_str(), album.title.c_str(), albumArtist.c_str(),
                                                    result["collectionName"] | "", ""))
              addCandidate(album.cover, AlbumArtworkKind::SubtitleSingle, albumTitle);
            if (album.sharedVersions && album.kind == AlbumArtworkKind::Single &&
                ArtworkSharedSingle::releaseMatches(artist.c_str(), lookupTitle.c_str(), albumArtist.c_str(), result["collectionName"] | "")) {
              addUniqueArtworkCandidate(fallbacks.sharedSingles, album.cover);
              albumArtTrace("iTunes verified shared single/EP: %s", albumTitle.c_str());
            }
            album.title = albumTitle;
            const String releaseDate = result["releaseDate"] | "";
            if (releaseDate.length()) album.releaseDate = releaseDate;
            albumArtTrace("iTunes album owner: %s - %s (%s%s)", albumArtist.c_str(), albumTitle.c_str(),
                          album.releaseDate.c_str(), collection ? "; collection metadata" : "");
            break;
          }
        }
      }
      doc.clear();
      // The lookup may reveal a soundtrack/compilation or a parent box set
      // whose title differs from the song search. Rank AGAIN using that data.
      rankStoreArtworkAlbums(albums);
      for (const StoreArtworkAlbum& album : albums) {
        if (!artworkMatchAllowsRelease(album.quality, album.kind)) continue;
        addCandidate(album.cover, album.kind, album.title);
      }
    } else break;
    if (!urls.empty() || !fallbacks.empty()) break;
    if (!alternate) search.itunesMiss = true;
  }
  return urls;
}

bool ArtworkCache::resolveAndDownloadAlbumArtwork(const String& artist, const String& title,
                                                   const String& key, String& outPath) {
  // This path only publishes album pixels in PSRAM; it never writes flash.
  // Cover lookup, JSON ranking and RAM decode all need a runnable CPU share.
  const ArtworkRamWorkPriority priority;
  const unsigned long searchStartedMs = millis();
  const AlbumSearchPolicy::Budget budget(searchStartedMs);
  AlbumArtworkFallbacks fallbacks;
  AlbumArtworkSearch search;
  albumArtTrace("search start: %s - %s", artist.c_str(), title.c_str());
  const AlbumArtworkProvider providers[] = {
    AlbumArtworkProvider::MusicBrainz,
    AlbumArtworkProvider::ITunes,
    AlbumArtworkProvider::Deezer
  };
  const size_t providerCount = sizeof(providers) / sizeof(providers[0]);
  const size_t retryStage = providerCount;
  const size_t alternateStage = retryStage + 1;
  const size_t wikiStage = alternateStage + 1;
  const size_t fallbackStart = wikiStage + 1;
  const char* providerNames[] = { "MusicBrainz/CAA", "iTunes", "Deezer",
                                "MusicBrainz retry", "iTunes alternate", "Wikipedia",
                                "artist single/EP fallback", "shared single/EP fallback", "artist collection fallback",
                                "unverified album fallback", "compilation fallback", "subtitled single fallback",
                                "verified recording credit fallback" };
  const size_t stageCount = sizeof(providerNames) / sizeof(providerNames[0]);
  for (size_t providerIndex = 0; providerIndex < stageCount; ++providerIndex) {
    if (!budget.imageRemaining(millis())) {
      albumArtTrace("search budget reached after %lums", static_cast<unsigned long>(millis() - searchStartedMs));
      return false;
    }
    // Reserve time to display an already known fallback rather than spending
    // the entire lookup budget on more metadata with nothing left to download.
    const bool hasFallback = !fallbacks.empty();
    if (providerIndex == alternateStage && (hasFallback || !search.itunesMiss)) continue;
    if (providerIndex == wikiStage && hasFallback) continue;
    if (providerIndex <= wikiStage && !budget.canStartProvider(millis())) {
      albumArtTrace(hasFallback || !search.creditCovers.empty()
                    ? "metadata budget reached; reserving 12s for known artwork"
                    : "metadata budget reached; no verified artwork available");
      providerIndex = fallbackStart;
    }
    PlayerStateSnapshot current = PlayerState::instance().snapshot();
    if (!current.playing || current.artist != artist || current.title != title) {
      albumArtTrace("search cancelled: track changed before %s", providerNames[providerIndex]);
      return false;
    }
    unsigned long providerStartedMs = millis();
    const uint32_t providerDeadlineMs = budget.metadataDeadline(providerStartedMs);
    std::vector<String> candidates;
    if (providerIndex < providerCount) {
      candidates = resolveAlbumArtworkUrls(artist, title, providers[providerIndex], providerDeadlineMs, fallbacks, search);
    } else if (providerIndex == retryStage) {
      if (!search.musicBrainz.deferred()) continue;
      const uint32_t remainingMs = musicBrainzPause.remaining(providerStartedMs);
      if (remainingMs) {
        albumArtTrace("MusicBrainz retry skipped: paused for %lus more",
                      static_cast<unsigned long>((remainingMs + 999) / 1000));
        continue;
      }
      if (!search.musicBrainz.beginRetry()) continue;
      candidates = resolveAlbumArtworkUrls(artist, title, AlbumArtworkProvider::MusicBrainz,
                                           providerDeadlineMs, fallbacks, search);
    } else if (providerIndex == alternateStage) {
      candidates = resolveAlbumArtworkUrls(artist, title, AlbumArtworkProvider::ITunesAlternate,
                                           providerDeadlineMs, fallbacks, search);
    } else if (providerIndex == wikiStage) {
      candidates = resolveAlbumArtworkUrls(artist, title, AlbumArtworkProvider::Wikipedia,
                                           providerDeadlineMs, fallbacks, search);
    } else {
      const std::vector<String>* fallbackStages[] = {&fallbacks.singles, &fallbacks.sharedSingles, &fallbacks.artistCollections,
                                                    &fallbacks.unverified, &fallbacks.compilations, &fallbacks.subtitleSingles,
                                                    &search.creditCovers};
      candidates = *fallbackStages[providerIndex - fallbackStart];
      if (candidates.size() > 2) candidates.resize(2);
    }
    albumArtTrace("%s: %u image candidate(s), %lums", providerNames[providerIndex],
                  static_cast<unsigned>(candidates.size()),
                  static_cast<unsigned long>(millis() - providerStartedMs));
    if (providerIndex <= alternateStage && !fallbacks.empty()) {
      albumArtTrace("fallback images retained: single/EP=%u, artist-collection=%u, unverified=%u, compilation=%u, shared=%u, subtitled=%u",
                    static_cast<unsigned>(fallbacks.singles.size()),
                    static_cast<unsigned>(fallbacks.artistCollections.size()),
                    static_cast<unsigned>(fallbacks.unverified.size()),
                    static_cast<unsigned>(fallbacks.compilations.size()),
                    static_cast<unsigned>(fallbacks.sharedSingles.size()),
                    static_cast<unsigned>(fallbacks.subtitleSingles.size()));
    }
    for (const String& candidate : candidates) {
      if (!budget.imageRemaining(millis())) {
        albumArtTrace("search budget reached before image download");
        return false;
      }
      if (idlePrewarmCancellationRequested()) {
        albumArtTrace("search cancelled: idle prewarm requested");
        return false;
      }
      current = PlayerState::instance().snapshot();
      if (!current.playing || current.artist != artist || current.title != title) {
        albumArtTrace("search cancelled: track changed before image download");
        return false;
      }
      unsigned long downloadStartedMs = millis();
      albumArtTrace("trying image from %s: %s", providerNames[providerIndex], candidate.c_str());
      const uint32_t imageBudgetMs = min<uint32_t>(
          ALBUM_ART_IMAGE_BUDGET_MS, budget.imageRemaining(millis()));
      bool memoryUnavailable = false;
      if (download(candidate, outPath, imageBudgetMs, true, key, &memoryUnavailable)) {
        albumArtTrace("image ready: %s (%lums; total %lums)", outPath.c_str(),
                      static_cast<unsigned long>(millis() - downloadStartedMs),
                      static_cast<unsigned long>(millis() - searchStartedMs));
        return true;
      }
      albumArtTrace("image failed after %lums: %s",
                    static_cast<unsigned long>(millis() - downloadStartedMs),
                    lastDownloadStatus().c_str());
      if (memoryUnavailable) {
        albumArtTrace("search stopped: album RAM unavailable; using station-logo fallback");
        return false;
      }
    }
  }
  albumArtTrace("no cover found for %s - %s (%lums)", artist.c_str(), title.c_str(),
                static_cast<unsigned long>(millis() - searchStartedMs));
  return false;
}

String ArtworkCache::embeddedKey(const String& streamUrl, const std::vector<uint32_t>& segments) const {
  String key = "embedded:";
  key += streamUrl;
  for (size_t i = 0; i + 1 < segments.size(); i += 2) {
    key += ':';
    key += String(segments[i]);
    key += '+';
    key += String(segments[i + 1]);
  }
  return key;
}

String ArtworkCache::cachePath(const String& url, const String& extension) const {
  char path[40];
  snprintf(path, sizeof(path), "/cache/art_%08lx%s", static_cast<unsigned long>(fnv1a(url)), extension.c_str());
  return String(path);
}

static bool artworkFileExists(const String& path) {
  return LcdThumbnailRam::contains(path.c_str()) || ReadOnlyStorage::exists(LittleFS.mountpoint(), path.c_str());
}

bool ArtworkCache::findExistingCachePath(const String& url, String& outPath) const {
  if (url.startsWith(ALBUM_ART_CACHE_PREFIX)) {
    const auto frame = AlbumArtStore::instance().find(url);
    if (frame) outPath = frame->path;
    return static_cast<bool>(frame); // Album art never probes the flash cache.
  }
  const char* extensions[] = { ".png", ".jpg", ".jpeg", ".bmp" };
  for (const char* extension : extensions) {
    String path = cachePath(url, extension);
    if (artworkFileExists(path)) {
      outPath = path;
      return true;
    }
  }
  return false;
}

static bool validLcdThumbnailFile(const String& path);

static String fileStem(const String& path) {
  int slash = path.lastIndexOf('/');
  int dot = path.lastIndexOf('.');
  if (dot <= slash) return path;
  return path.substring(0, dot);
}

static String lcdThumbnailSizedSuffix() {
  return "_" + String(LCD_THUMB_SIZE) + LCD_THUMB_EXT;
}

static String lcdThumbnailFillSuffix() {
  return "_" + String(LCD_THUMB_SIZE) + "_fill2" + LCD_THUMB_EXT;
}

static String lcdThumbnailLegacyFillSuffix() {
  return "_" + String(LCD_THUMB_SIZE) + "_fill" + LCD_THUMB_EXT;
}

static bool isPairedCacheThumbnailPath(const String& path) {
  if (!path.startsWith("/cache/")) return false;
  String lower = path;
  lower.toLowerCase();
  return lower.endsWith(lcdThumbnailSizedSuffix()) || lower.endsWith(lcdThumbnailFillSuffix()) ||
         lower.endsWith(lcdThumbnailLegacyFillSuffix());
}

static String cacheFamilyStemForPath(const String& path) {
  if (isPairedCacheThumbnailPath(path)) {
    String suffix = path.endsWith(lcdThumbnailFillSuffix()) ? lcdThumbnailFillSuffix() :
                    path.endsWith(lcdThumbnailLegacyFillSuffix()) ? lcdThumbnailLegacyFillSuffix() :
                    lcdThumbnailSizedSuffix();
    return path.substring(0, path.length() - suffix.length());
  }
  return fileStem(path);
}

void ArtworkCache::removeCachedArtworkFamily(const String& imagePath) {
  if (AlbumArtStore::isPath(imagePath)) {
    AlbumArtStore::instance().retire(imagePath);
    return;
  }
  if (!imagePath.startsWith("/cache/")) return;
  const String stem = cacheFamilyStemForPath(imagePath);
  std::vector<String> removePaths;
  if (!ReadOnlyStorage::visitFiles(LittleFS.mountpoint(), "/cache", [&](const char* name, size_t, time_t) {
    String path = String("/cache/") + name;
    if (cacheFamilyStemForPath(path) == stem) removePaths.push_back(path);
  })) return;
  for (const String& path : removePaths) LittleFS.remove(path);
}

static String fileNameOnly(const String& path) {
  int slash = path.lastIndexOf('/');
  if (slash < 0) return path;
  return path.substring(slash + 1);
}

static bool isRemoteArtworkSource(const String& source) {
  return source.startsWith("http://") || source.startsWith("https://");
}

bool ArtworkCache::findExistingLcdArtworkPath(const String& source, String& outPath) const {
  outPath = "";
  String item = source;
  item.trim();
  if (!item.length()) return false;

  String thumbPath;
  if (isRemoteArtworkSource(item)) {
    thumbPath = cachePath(item, "") + lcdThumbnailSizedSuffix();
  } else {
    item = preferredLocalArtworkPath(item);
    String lower = item;
    lower.toLowerCase();
    thumbPath = lower.endsWith(LCD_THUMB_EXT) ? item : lcdThumbnailPath(item);
  }

  if (!validLcdThumbnailFile(thumbPath)) return false;
  outPath = thumbPath;
  return true;
}

bool ArtworkCache::compactRemoteArtwork(const String& source, const String& imagePath, String& outPath, bool fillFrame) {
  outPath = imagePath;
  if (!isRemoteArtworkSource(source) || !imagePath.startsWith("/cache/")) return false;

  String thumbPath = lcdThumbnailPath(imagePath, fillFrame);
  String expectedStem = cachePath(source, "");
  if (cacheFamilyStemForPath(thumbPath) != expectedStem || !validLcdThumbnailFile(thumbPath)) {
    return false;
  }

  // RAM pixels are disposable. Keep their source on disk for eviction/reboot.
  if (LcdThumbnailRam::contains(thumbPath.c_str())) {
    outPath = thumbPath;
    markThumbnailReady(thumbPath, thumbPath);
    return true;
  }

  size_t removedBytes = 0;
  const char* extensions[] = { ".png", ".jpg", ".jpeg", ".bmp" };
  for (const char* extension : extensions) {
    String originalPath = cachePath(source, extension);
    ReadOnlyStorage::File original(LittleFS.mountpoint(), originalPath.c_str());
    if (!original) continue;
    const size_t originalBytes = original.size();
    const bool keepWebImage = originalPath == imagePath && WebArtwork::inspect(original) != WebArtwork::Format::None;
    original.close();
    if (keepWebImage) continue; // Bounded pair, managed by the existing family LRU.
    ArtworkRevision::Publication publication;
    if (LittleFS.remove(originalPath)) removedBytes += originalBytes;
  }

  outPath = thumbPath;
  markThumbnailReady(thumbPath, thumbPath);
  if (removedBytes > 0) {
    Serial.printf("[artwork] cache compacted: %s, large/unsupported sources removed (%u bytes)\n",
                  thumbPath.c_str(),
                  static_cast<unsigned>(removedBytes));
  }
  return true;
}

static bool supportedArtworkFile(const String& path) {
  String lower = path;
  lower.toLowerCase();
  return lower.endsWith(".png") ||
         lower.endsWith(".jpg") ||
         lower.endsWith(".jpeg") ||
         lower.endsWith(".bmp") ||
         lower.endsWith(LCD_THUMB_EXT);
}

static bool cacheKeepProtects(const String& entryPath, const String& keepPath) {
  if (!keepPath.length()) return false;
  if (entryPath == keepPath) return true;
  if (!entryPath.startsWith("/cache/") || !keepPath.startsWith("/cache/")) return false;
  return cacheFamilyStemForPath(entryPath) == cacheFamilyStemForPath(keepPath);
}

String ArtworkCache::preferredLocalArtworkPath(String source) const {
  source.trim();
  if (!source.length() || isRemoteArtworkSource(source)) return source;

  String localPath = source;
  if (!localPath.startsWith("/")) {
    String rooted = "/" + localPath;
    String logosRooted = "/logos/" + localPath;
    if (artworkFileExists(rooted)) {
      localPath = rooted;
    } else if (artworkFileExists(logosRooted)) {
      localPath = logosRooted;
    } else {
      localPath = rooted;
    }
  }

  String lower = localPath;
  lower.toLowerCase();
  if (!lower.endsWith(".jpg") && !lower.endsWith(".jpeg")) return localPath;

  String pngPath = fileStem(localPath) + ".png";
  if (artworkFileExists(pngPath)) return pngPath;

  String bmpPath = fileStem(localPath) + ".bmp";
  if (artworkFileExists(bmpPath)) return bmpPath;

  String baseName = fileNameOnly(localPath);
  String logoPngPath = "/logos/" + fileStem(baseName) + ".png";
  if (artworkFileExists(logoPngPath)) return logoPngPath;

  String logoBmpPath = "/logos/" + fileStem(baseName) + ".bmp";
  if (artworkFileExists(logoBmpPath)) return logoBmpPath;

  return localPath;
}

bool ArtworkCache::queuePrewarmItem(const String& source, bool highPriority) {
  if (!prewarmMutex || !source.length()) return false;

  bool queued = false;
  if (xSemaphoreTake(prewarmMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    for (const String& item : prewarmQueue) {
      if (item == source) {
        xSemaphoreGive(prewarmMutex);
        return true;
      }
    }

    if (prewarmQueue.size() >= PREWARM_QUEUE_LIMIT) {
      if (highPriority && !prewarmQueue.empty()) {
        prewarmQueue.pop_back();
      } else {
        xSemaphoreGive(prewarmMutex);
        return false;
      }
    }

    if (highPriority) {
      prewarmQueue.insert(prewarmQueue.begin(), source);
    } else {
      prewarmQueue.push_back(source);
    }
    queued = true;
    xSemaphoreGive(prewarmMutex);
  }

  if (queued) {
    if (highPriority) lastPrewarmWorkMs = 0;
    Serial.printf("[artwork] prewarm queued: %s\n", source.c_str());
  }
  return queued;
}

bool ArtworkCache::requestPrewarm(const String& source, bool highPriority) {
  String item = source;
  item.trim();
  if (!item.length()) return false;
  // This entry point also runs in AsyncTCP handlers. Cache probes can wait on
  // LittleFS while another image is being written; only enqueue here. The
  // existing scheduler validates sources and reuses ready images afterwards.
  return queuePrewarmItem(item, highPriority);
}

bool ArtworkCache::artworkSourceReady(const String& source) const {
  String item = source;
  item.trim();
  if (!item.length()) return true;

  if (isRemoteArtworkSource(item)) {
    String lcdPath;
    if (findExistingLcdArtworkPath(item, lcdPath)) return true;
    String existingPath;
    if (!findExistingCachePath(item, existingPath)) return false;
    item = existingPath;
  } else {
    item = preferredLocalArtworkPath(item);
  }

  if (!supportedArtworkFile(item) || !artworkFileExists(item)) return false;

  String lower = item;
  lower.toLowerCase();
  if (lower.endsWith(LCD_THUMB_EXT)) return validLcdThumbnailFile(item);

  String thumbPath = lcdThumbnailPath(item);
  return thumbnailKnownReady(item, thumbPath) || validLcdThumbnailFile(thumbPath);
}

bool ArtworkCache::takePrewarmItem(String& source) {
  if (!prewarmMutex) return false;

  bool hasItem = false;
  if (xSemaphoreTake(prewarmMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (!prewarmQueue.empty()) {
      source = prewarmQueue.front();
      prewarmQueue.erase(prewarmQueue.begin());
      hasItem = true;
    }
    xSemaphoreGive(prewarmMutex);
  }
  return hasItem;
}

bool ArtworkCache::queueNextStationPrewarmCandidate() {
  StationManager& stations = StationManager::instance();
  const size_t stationCount = stations.count();
  if (!stationCount) {
    stationPrewarmIndex = 0;
    stationPrewarmRevision = stations.revision();
    return false;
  }

  const uint32_t revision = stations.revision();
  if (revision != stationPrewarmRevision || stationPrewarmIndex >= stationCount) {
    stationPrewarmRevision = revision;
    stationPrewarmIndex = 0;
  }

  const size_t scanLimit = stationCount < 8 ? stationCount : 8;
  for (size_t scanned = 0; scanned < scanLimit; ++scanned) {
    const size_t index = stationPrewarmIndex;
    stationPrewarmIndex = (stationPrewarmIndex + 1) % stationCount;

    Station station;
    if (!stations.stationAtIndex(index, station)) continue;

    String logo = station.logo;
    logo.trim();
    if (!logo.length() || prewarmFailureBlocked(logo) || artworkSourceReady(logo)) continue;

    artworkTraceSerial.printf("[artwork] idle station prewarm queued: #%u %s\n",
                  static_cast<unsigned>(index + 1),
                  logo.c_str());
    return requestPrewarm(logo, false);
  }

  return false;
}

void ArtworkCache::processPrewarmQueue(const PlayerStateSnapshot& state) {
  if (isDownloadActive()) return;

  unsigned long now = millis();
  if (state.playing && (!audioConnectionReady || !audioConnectionReadyMs ||
      static_cast<uint32_t>(now - audioConnectionReadyMs) < CURRENT_ARTWORK_TLS_GRACE_MS)) return;
  if (lastPrewarmWorkMs > 0 && now - lastPrewarmWorkMs < PREWARM_IDLE_SPACING_MS) return;

  // Throttle empty/all-ready scans too; never walk the filesystem every loop.
  lastPrewarmWorkMs = now;
  String source;
  if (!takePrewarmItem(source)) {
    // Saved/uploaded logo requests may run during stable playback. Automatic
    // discovery of the other saved stations remains idle-only.
    if (state.playing) return;
    if (!queueNextStationPrewarmCandidate() || !takePrewarmItem(source)) return;
  }

  if (prewarmFailureBlocked(source)) {
    Serial.printf("[artwork] prewarm retry delayed: %s\n", source.c_str());
    return;
  }

  if (isRemoteArtworkSource(source)) {
    String lcdPath;
    if (findExistingLcdArtworkPath(source, lcdPath)) return;
    String existingPath;
    if (findExistingCachePath(source, existingPath)) {
      requestPrewarm(existingPath, true);
      return;
    }

    artworkTraceSerial.printf("[artwork] prewarm download start: %s\n", source.c_str());
    const uint32_t deadlineMs = state.playing ? now + ALBUM_ART_IMAGE_BUDGET_MS : 0;
    if (!startDownloadTask(source, true, true, deadlineMs)) {
      queuePrewarmItem(source, true);
    }
    return;
  }

  String localPath = preferredLocalArtworkPath(source);
  if (!supportedArtworkFile(localPath) || !ReadOnlyStorage::exists(LittleFS.mountpoint(), localPath.c_str())) return;

  artworkTraceSerial.printf("[artwork] prewarm thumbnail start: %s\n", localPath.c_str());
  requestLcdThumbnail(localPath, true);
}

bool ArtworkCache::prewarmFailureBlocked(const String& source) const {
  if (!source.length()) return false;

  unsigned long now = millis();
  for (const PrewarmFailure& failure : prewarmFailures) {
    if (failure.source == source && now - failure.failedMs < PREWARM_FAILURE_RETRY_MS) {
      return true;
    }
  }
  return false;
}

void ArtworkCache::notePrewarmFailure(const String& source) {
  if (!source.length() || source.startsWith("thumb:")) return;

  const unsigned long now = millis();
  for (PrewarmFailure& failure : prewarmFailures) {
    if (failure.source == source) {
      failure.failedMs = now;
      return;
    }
  }

  static constexpr size_t MAX_PREWARM_FAILURES = 32;
  if (prewarmFailures.size() >= MAX_PREWARM_FAILURES) {
    prewarmFailures.erase(prewarmFailures.begin());
  }
  PrewarmFailure failure;
  failure.source = source;
  failure.failedMs = now;
  prewarmFailures.push_back(failure);
}

size_t ArtworkCache::cacheBytes() const {
  return cacheBytesSnapshot.load();
}

void ArtworkCache::processCacheStats(const PlayerStateSnapshot& state) {
  if (state.playing || !cacheStatsPending.load() || isDownloadActive()) return;
  if (!markDownloadStarted("cache-stats", true)) return;
  auto* job = new (std::nothrow) ArtworkDownloadJob;
  if (job) { job->cache = this; job->kind = ArtworkJobKind::CacheStats; job->idlePrewarm = true; }
  if (!job || !queueDownloadJob(job)) { delete job; markDownloadFinished(); }
}

void ArtworkCache::refreshCacheStats() {
  SR_ACTIVITY(CacheScan);
  cacheBytesSnapshot.store(ReadOnlyStorage::directoryBytes(LittleFS.mountpoint(), "/cache"));
  // Capacity is fixed by the mounted partition. totalBytes() also traverses
  // used blocks in this core, so do not repeat that scan to reread capacity.
  if (!filesystemTotalSnapshot.load()) filesystemTotalSnapshot.store(LittleFS.totalBytes());
  filesystemUsedSnapshot.store(LittleFS.usedBytes());
  cacheStatsAtMs.store(millis());
  cacheStatsPending.store(false);
}

size_t ArtworkCache::cacheLimitBytes() const {
  return MAX_CACHE_BYTES;
}

size_t ArtworkCache::cacheTargetBytes() const {
  return TARGET_CACHE_BYTES;
}

void ArtworkCache::enforceCacheBudget(size_t incomingBytes, const String& keepPath) {
  if (!ReadOnlyStorage::directoryExists(LittleFS.mountpoint(), "/cache")) return;

  // Cache usage cannot exceed total filesystem usage. On a mostly empty
  // filesystem this avoids walking/opening every cached thumbnail for each
  // received image, while retaining full eviction checks near the limit.
  size_t totalBytes = filesystemTotalSnapshot.load();
  if (!totalBytes) {
    totalBytes = LittleFS.totalBytes();
    filesystemTotalSnapshot.store(totalBytes);
  }
  const size_t usedBytes = LittleFS.usedBytes();
  size_t freeBytes = totalBytes > usedBytes ? totalBytes - usedBytes : 0;
  if (usedBytes + incomingBytes <= MAX_CACHE_BYTES &&
      freeBytes >= incomingBytes + MIN_FS_FREE_BYTES) return;

  std::vector<CacheEntry> entries;
  size_t cacheTotal = 0;

  if (!ReadOnlyStorage::visitFiles(LittleFS.mountpoint(), "/cache", [&](const char* name, size_t bytes, time_t modified) {
      CacheEntry entry;
      entry.path = String("/cache/") + name;
      entry.size = bytes;
      entry.modified = modified;
      cacheTotal += entry.size;
      entries.push_back(entry);
  })) return;

  for (size_t i = 0; i < entries.size();) {
    const CacheEntry& entry = entries[i];
    if (isPairedCacheThumbnailPath(entry.path) &&
        !validLcdThumbnailFile(entry.path)) {
      if (LittleFS.remove(entry.path)) {
        cacheTotal = entry.size > cacheTotal ? 0 : cacheTotal - entry.size;
        freeBytes += entry.size;
        Serial.printf("[artwork] invalid lcd thumbnail evicted: %s (%u bytes)\n",
                      entry.path.c_str(),
                      static_cast<unsigned>(entry.size));
        entries.erase(entries.begin() + i);
        continue;
      }
    }
    ++i;
  }

  if (cacheTotal + incomingBytes <= MAX_CACHE_BYTES &&
      freeBytes >= incomingBytes + MIN_FS_FREE_BYTES) {
    return;
  }

  std::vector<CacheFamily> families;
  for (const CacheEntry& entry : entries) {
    String stem = cacheFamilyStemForPath(entry.path);
    CacheFamily* family = nullptr;
    for (CacheFamily& existing : families) {
      if (existing.stem == stem) {
        family = &existing;
        break;
      }
    }
    if (!family) {
      CacheFamily next;
      next.stem = stem;
      families.push_back(next);
      family = &families.back();
    }

    family->entries.push_back(entry);
    family->size += entry.size;
    if (family->modified == 0 || entry.modified < family->modified) {
      family->modified = entry.modified;
    }
  }

  std::sort(families.begin(), families.end(), [](const CacheFamily& a, const CacheFamily& b) {
    if (a.modified == b.modified) return a.stem < b.stem;
    return a.modified < b.modified;
  });

  const PlayerStateSnapshot current = PlayerState::instance().snapshot();
  for (const CacheFamily& family : families) {
    bool protectedFamily = false;
    for (const CacheEntry& entry : family.entries) {
      if (cacheKeepProtects(entry.path, keepPath) ||
          cacheKeepProtects(entry.path, current.cachedArtworkPath) ||
          cacheKeepProtects(entry.path, current.albumArtworkPath)) {
        protectedFamily = true;
        break;
      }
    }
    if (protectedFamily) continue;

    size_t removedBytes = 0;
    for (const CacheEntry& entry : family.entries) {
      if (!LittleFS.remove(entry.path)) continue;
      removedBytes += entry.size;
      Serial.printf("[artwork] cache evicted: %s (%u bytes)\n",
                    entry.path.c_str(),
                    static_cast<unsigned>(entry.size));
    }

    if (!removedBytes) continue;
    cacheTotal = removedBytes > cacheTotal ? 0 : cacheTotal - removedBytes;
    freeBytes += removedBytes;

    if (cacheTotal + incomingBytes <= TARGET_CACHE_BYTES &&
        freeBytes >= incomingBytes + MIN_FS_FREE_BYTES) {
      break;
    }
  }
}

String ArtworkCache::detectDownloadedExtension(const String& tempPath) const {
  File file = LittleFS.open(tempPath, "r");
  if (!file) return "";

  size_t fileSize = file.size();
  uint8_t header[12] = {0};
  size_t readLen = file.read(header, sizeof(header));

  uint8_t tail[16] = {0};
  size_t tailLen = 0;
  if (fileSize > 0) {
    size_t tailStart = fileSize > sizeof(tail) ? fileSize - sizeof(tail) : 0;
    file.seek(tailStart);
    tailLen = file.read(tail, sizeof(tail));
  }

  if (readLen >= 8 &&
      header[0] == 0x89 &&
      header[1] == 'P' &&
      header[2] == 'N' &&
      header[3] == 'G') {
    bool hasIend = false;
    for (size_t i = 0; i + 3 < tailLen; ++i) {
      if (tail[i] == 'I' && tail[i + 1] == 'E' && tail[i + 2] == 'N' && tail[i + 3] == 'D') {
        hasIend = true;
        break;
      }
    }
    file.close();
    if (hasIend) return ".png";
    Serial.println("[artwork] png missing IEND marker");
    return "";
  }

  if (readLen >= 3 &&
      header[0] == 0xFF &&
      header[1] == 0xD8 &&
      header[2] == 0xFF) {
    file.close();
    if (tailLen >= 2 && tail[tailLen - 2] == 0xFF && tail[tailLen - 1] == 0xD9) return ".jpg";
    Serial.println("[artwork] jpg missing EOI marker");
    return "";
  }

  if (readLen >= 2 && header[0] == 'B' && header[1] == 'M') {
    file.close();
    return ".bmp";
  }

  file.close();
  Serial.printf("[artwork] unsupported header: %02X %02X %02X %02X\n", header[0], header[1], header[2], header[3]);
  return "";
}

static bool readBe32(File& file, uint32_t& value) {
  uint8_t bytes[4] = {0};
  if (file.read(bytes, sizeof(bytes)) != sizeof(bytes)) return false;
  value = (static_cast<uint32_t>(bytes[0]) << 24) |
          (static_cast<uint32_t>(bytes[1]) << 16) |
          (static_cast<uint32_t>(bytes[2]) << 8) |
          static_cast<uint32_t>(bytes[3]);
  return true;
}

static uint16_t readLe16At(const uint8_t* data) {
  return static_cast<uint16_t>(data[0]) |
         (static_cast<uint16_t>(data[1]) << 8);
}

static uint32_t readLe32At(const uint8_t* data) {
  return static_cast<uint32_t>(data[0]) |
         (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) |
         (static_cast<uint32_t>(data[3]) << 24);
}

static int32_t readLe32SignedAt(const uint8_t* data) {
  return static_cast<int32_t>(readLe32At(data));
}

static void writeLe16(File& file, uint16_t value) {
  uint8_t bytes[2] = {
    static_cast<uint8_t>(value & 0xFF),
    static_cast<uint8_t>((value >> 8) & 0xFF)
  };
  file.write(bytes, sizeof(bytes));
}

static void writeLe32(File& file, uint32_t value) {
  uint8_t bytes[4] = {
    static_cast<uint8_t>(value & 0xFF),
    static_cast<uint8_t>((value >> 8) & 0xFF),
    static_cast<uint8_t>((value >> 16) & 0xFF),
    static_cast<uint8_t>((value >> 24) & 0xFF)
  };
  file.write(bytes, sizeof(bytes));
}

static uint16_t readBe16Value(File& file) {
  uint8_t bytes[2] = {0};
  if (file.read(bytes, sizeof(bytes)) != sizeof(bytes)) return 0;
  return (static_cast<uint16_t>(bytes[0]) << 8) | bytes[1];
}

static bool readPngImageSize(const String& path, ArtworkImageSize& size) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  uint8_t signature[24] = {0};
  bool ok = file.read(signature, sizeof(signature)) == sizeof(signature) &&
            signature[0] == 0x89 &&
            signature[1] == 'P' &&
            signature[2] == 'N' &&
            signature[3] == 'G';

  if (ok) {
    uint32_t width = (static_cast<uint32_t>(signature[16]) << 24) |
                     (static_cast<uint32_t>(signature[17]) << 16) |
                     (static_cast<uint32_t>(signature[18]) << 8) |
                     signature[19];
    uint32_t height = (static_cast<uint32_t>(signature[20]) << 24) |
                      (static_cast<uint32_t>(signature[21]) << 16) |
                      (static_cast<uint32_t>(signature[22]) << 8) |
                      signature[23];

    if (width <= UINT16_MAX && height <= UINT16_MAX) {
      size.width = static_cast<uint16_t>(width);
      size.height = static_cast<uint16_t>(height);
    }
  }

  file.close();
  return ok && size.width && size.height;
}

static bool readJpgImageSize(const String& path, ArtworkImageSize& size) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  if (readBe16Value(file) != 0xFFD8) {
    file.close();
    return false;
  }

  while (file.available()) {
    uint8_t markerPrefix = file.read();
    if (markerPrefix != 0xFF) continue;

    uint8_t marker = file.read();
    while (marker == 0xFF) marker = file.read();

    if (marker == 0xD9 || marker == 0xDA) break;

    uint16_t segmentLength = readBe16Value(file);
    if (segmentLength < 2) break;

    bool sof = (marker >= 0xC0 && marker <= 0xC3) ||
               (marker >= 0xC5 && marker <= 0xC7) ||
               (marker >= 0xC9 && marker <= 0xCB) ||
               (marker >= 0xCD && marker <= 0xCF);

    if (sof) {
      file.read();
      size.height = readBe16Value(file);
      size.width = readBe16Value(file);
      file.close();
      return size.width && size.height;
    }

    file.seek(file.position() + segmentLength - 2);
  }

  file.close();
  return false;
}

static bool readBmpImageSize(const String& path, ArtworkImageSize& size) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  uint8_t header[26] = {0};
  bool ok = file.read(header, sizeof(header)) == sizeof(header) &&
            header[0] == 'B' &&
            header[1] == 'M';
  file.close();
  if (!ok) return false;

  int32_t width = static_cast<int32_t>(readLe32At(header + 18));
  int32_t height = static_cast<int32_t>(readLe32At(header + 22));
  if (height < 0) height = -height;

  if (width <= 0 || height <= 0 || width > UINT16_MAX || height > UINT16_MAX) return false;
  size.width = static_cast<uint16_t>(width);
  size.height = static_cast<uint16_t>(height);
  return true;
}

static bool readArtworkImageSize(const String& path, ArtworkImageSize& size) {
  String lower = path;
  lower.toLowerCase();
  if (lower.endsWith(".png")) return readPngImageSize(path, size);
  if (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) return readJpgImageSize(path, size);
  if (lower.endsWith(".bmp")) return readBmpImageSize(path, size);
  return false;
}

static bool artworkFileFingerprint(const String& path, uint64_t& fingerprint) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  uint64_t hash = 14695981039346656037ULL;
  uint8_t buffer[2048];
  size_t total = 0;
  while (file.available()) {
    size_t read = file.read(buffer, sizeof(buffer));
    if (!read) break;
    total += read;
    for (size_t i = 0; i < read; ++i) {
      hash ^= buffer[i];
      hash *= 1099511628211ULL;
    }
    vTaskDelay(1);
  }
  file.close();
  if (!total) return false;

  fingerprint = hash;
  return true;
}

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return (static_cast<uint16_t>(r & 0xF8) << 8) |
         (static_cast<uint16_t>(g & 0xFC) << 3) |
         (b >> 3);
}

static bool validLcdThumbnailFile(const String& path) {
  LcdThumbnailRam::File file(LittleFS.mountpoint(), path.c_str());
  if (!file) return false;
  if (file.size() != LCD_THUMB_BYTES) {
    file.close();
    return false;
  }

  uint8_t header[8] = {0};
  bool ok = file.read(header, sizeof(header)) == sizeof(header) &&
            header[0] == 'S' &&
            header[1] == 'R' &&
            header[2] == '5' &&
            header[3] == '6' &&
            readLe16At(header + 4) == LCD_THUMB_SIZE &&
            readLe16At(header + 6) == LCD_THUMB_SIZE;
  file.close();
  return ok;
}

String ArtworkCache::lcdThumbnailPath(const String& imagePath, bool fillFrame) const {
  if (AlbumArtStore::isPath(imagePath)) return imagePath;
  if (!imagePath.length()) return "";
  String lower = imagePath;
  lower.toLowerCase();
  if (lower.endsWith(LCD_THUMB_EXT)) return imagePath;
  String sizedExt = "_" + String(LCD_THUMB_SIZE) + (fillFrame ? "_fill2" : "") + LCD_THUMB_EXT;
  if (imagePath.startsWith("/cache/")) return fileStem(imagePath) + sizedExt;
  return cachePath(String("lcd:") + String(LCD_THUMB_SIZE) + (fillFrame ? ":fill2:" : ":") + imagePath, LCD_THUMB_EXT);
}

void ArtworkCache::invalidateLcdThumbnail(const String& imagePath) {
  String localPath = imagePath;
  localPath.trim();
  if (!localPath.length() || isRemoteArtworkSource(localPath)) return;

  localPath = preferredLocalArtworkPath(localPath);
  String thumbPath = lcdThumbnailPath(localPath);
  if (!thumbPath.length() || thumbPath == localPath) return;

  ArtworkRevision::Publication publication;
  LcdThumbnailRam::retire(thumbPath.c_str());
  LcdThumbnailRam::retire(lcdThumbnailPath(localPath, true).c_str());
  clearThumbnailReady(localPath);
  if (lastThumbnailAttemptSource == localPath) {
    lastThumbnailAttemptSource = "";
    lastThumbnailAttemptMs = 0;
  }

  bool removed = false;
  // A logo can have both a contained list thumbnail and a fill-cropped player
  // thumbnail. Replacing/deleting its source must retire both disk variants,
  // just as the RAM variants above are retired. Otherwise stale pixels survive
  // replacement and deleted/test stations leave an orphaned 62 KiB image.
  const String thumbnailPaths[] = {thumbPath, lcdThumbnailPath(localPath, true)};
  for (const String& path : thumbnailPaths) {
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), path.c_str())) {
      removed = LittleFS.remove(path) || removed;
    }
    String tempPath = path + ".tmp";
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) {
      removed = LittleFS.remove(tempPath) || removed;
    }
  }

  if (removed) {
    Serial.printf("[artwork] lcd thumbnail invalidated: %s\n", localPath.c_str());
  }
}

bool ArtworkCache::ensureLcdThumbnail(const String& imagePath, bool fillFrame) {
  return ensureLcdThumbnailPrepared(imagePath, fillFrame, false);
}

bool ArtworkCache::ensureLcdThumbnailPrepared(const String& imagePath, bool fillFrame, bool cacheBudgetReserved) {
  if (AlbumArtStore::isPath(imagePath)) return static_cast<bool>(AlbumArtStore::instance().acquire(imagePath));
  ArtworkPhaseTrace totalPhase("lcd-total", fillFrame);
  const unsigned long validationStartedMs = millis();
  if (!imagePath.length() || imagePath.startsWith("http://") || imagePath.startsWith("https://")) return false;
  if (idlePrewarmCancellationRequested()) return false;

  String lower = imagePath;
  lower.toLowerCase();
  if (lower.endsWith(LCD_THUMB_EXT)) {
    if (thumbnailKnownReady(imagePath, imagePath)) return true;
    bool valid = validLcdThumbnailFile(imagePath);
    if (valid) markThumbnailReady(imagePath, imagePath);
    return valid;
  }
  if (!lower.endsWith(".png") && !lower.endsWith(".jpg") && !lower.endsWith(".jpeg") && !lower.endsWith(".bmp")) return false;

  String thumbPath = lcdThumbnailPath(imagePath, fillFrame);
  if (thumbnailKnownReady(imagePath, thumbPath)) return true;
  if (!ReadOnlyStorage::exists(LittleFS.mountpoint(), imagePath.c_str())) {
    clearThumbnailReady(imagePath);
    return false;
  }
  if (validLcdThumbnailFile(thumbPath)) {
    markThumbnailReady(imagePath, thumbPath);
    return true;
  }

  // PNG/JPEG decoders and their file buffers also need internal scratch.
  // Serialize uncached station thumbnails with the temporary save stack,
  // just as RAM album decoding is already serialized. Cache hits stay above
  // this gate. Wait only in the image worker, before taking thumbnailMutex.
  ArtworkMemory::AlbumPreparation thumbnailMemoryLease;
  const uint32_t thumbnailMemoryWaitStarted = millis();
  while (!thumbnailMemoryLease.tryAcquire()) {
    if (xTaskGetCurrentTaskHandle() != artworkWorkerHandle) return false;
    if (idlePrewarmCancellationRequested() || millis() - thumbnailMemoryWaitStarted >= 3000U) return false;
    vTaskDelay(1);
  }

  bool locked = false;
  if (thumbnailMutex) {
    if (xSemaphoreTake(thumbnailMutex, pdMS_TO_TICKS(25)) != pdTRUE) return false;
    locked = true;
  }
  auto unlock = [&]() {
    if (locked) {
      xSemaphoreGive(thumbnailMutex);
      locked = false;
    }
  };

  if (idlePrewarmCancellationRequested()) {
    unlock();
    return false;
  }

  if (thumbnailKnownReady(imagePath, thumbPath) || validLcdThumbnailFile(thumbPath)) {
    markThumbnailReady(imagePath, thumbPath);
    unlock();
    return true;
  }
  clearThumbnailReady(imagePath);
  if (!fillFrame && (lower.endsWith(".jpg") || lower.endsWith(".jpeg"))) {
    File source = LittleFS.open(imagePath, "r");
    if (source) {
      struct FileInput {
        File& file;
        size_t read(uint8_t* out, size_t length) { return file.read(out, length); }
        bool skip(size_t length) {
          const size_t position = file.position();
          return position <= file.size() && length <= file.size() - position && file.seek(position + length);
        }
      } input{source};
      const auto format = LcdImagePolicy::inspect(input);
      source.close();
      if (LcdImagePolicy::needsConversion(format)) {
        // Only retire a proven incompatible, generated cache file after ready
        // LCD pixels were already checked above. Never delete uploaded originals
        // or a source merely because decoding ran out of memory.
        const bool generatedCache = format == LcdImagePolicy::Jpeg::Unsupported &&
            lower.startsWith("/cache/art_") && lower.indexOf('/', 7) < 0;
        const bool retired = generatedCache && LittleFS.remove(imagePath);
        unlock();
        artworkTraceSerial.printf("[artwork] JPEG needs LCD conversion%s: %s\n",
            retired ? ", cached source retired for repair" : "", imagePath.c_str());
        return false;
      }
    }
  }
  if (ReadOnlyStorage::exists(LittleFS.mountpoint(), thumbPath.c_str())) LittleFS.remove(thumbPath);
  if (fillFrame) albumArtTrace("timing lcd-validate: %lums",
                              static_cast<unsigned long>(millis() - validationStartedMs));

  const bool guardSourceChanges = imagePath.startsWith("/logos/");
  uint64_t sourceFingerprint = 0;
  ArtworkImageSize size;
  {
    ArtworkPhaseTrace phase("lcd-source-info", fillFrame);
    if (guardSourceChanges && !artworkFileFingerprint(imagePath, sourceFingerprint)) {
      unlock();
      return false;
    }
    if (!readArtworkImageSize(imagePath, size)) {
      unlock();
      if (fillFrame) albumArtTrace("cannot read cover image dimensions: %s", imagePath.c_str());
      return false;
    }
  }

  if (idlePrewarmCancellationRequested()) {
    unlock();
    return false;
  }

  const bool preferRam = PlayerState::instance().snapshot().playing;
  if (!cacheBudgetReserved && !preferRam) {
    ArtworkPhaseTrace phase("lcd-cache-reserve", fillFrame);
    enforceCacheBudget(LCD_THUMB_BYTES, imagePath);
  }

  if (idlePrewarmCancellationRequested()) {
    unlock();
    return false;
  }

  lgfx::LGFX_Sprite thumb;
  {
    ArtworkPhaseTrace phase("lcd-allocate", fillFrame);
    thumb.setPsram(true);
    thumb.setColorDepth(16);
    void* spriteBuffer = thumb.createSprite(LCD_THUMB_SIZE, LCD_THUMB_SIZE);
    if (!spriteBuffer) {
      unlock();
      Serial.printf("[artwork] lcd thumbnail sprite alloc failed: %s\n", imagePath.c_str());
      if (fillFrame) albumArtTrace("cannot allocate LCD cover thumbnail buffer");
      return false;
    }
    uint16_t matBg = rgb565(7, 9, 9);
    thumb.fillSprite(matBg);
  }

  float scale = fillFrame
                  ? max(static_cast<float>(LCD_THUMB_SIZE) / size.width,
                        static_cast<float>(LCD_THUMB_SIZE) / size.height)
                  : min(static_cast<float>(LCD_THUMB_SIZE) / size.width,
                        static_cast<float>(LCD_THUMB_SIZE) / size.height);
  // Center within a fixed viewport. Passing a negative destination origin
  // together with maxWidth/maxHeight also shrinks LovyanGFX's viewport and can
  // leave a strip empty. Its center datum crops using source offsets instead.

  unsigned long started = millis();
  bool drawn = false;
  {
    ArtworkPhaseTrace phase("lcd-decode", fillFrame);
    SR_ACTIVITY(ThumbnailDecode);
    if (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) {
      drawn = thumb.drawJpgFile(LittleFS, imagePath.c_str(), 0, 0, LCD_THUMB_SIZE, LCD_THUMB_SIZE, 0, 0, scale, scale, middle_center);
    } else if (lower.endsWith(".png")) {
      drawn = thumb.drawPngFile(LittleFS, imagePath.c_str(), 0, 0, LCD_THUMB_SIZE, LCD_THUMB_SIZE, 0, 0, scale, scale, middle_center);
      thumb.releasePngMemory();
    } else if (lower.endsWith(".bmp")) {
      drawn = thumb.drawBmpFile(LittleFS, imagePath.c_str(), 0, 0, LCD_THUMB_SIZE, LCD_THUMB_SIZE, 0, 0, scale, scale, middle_center);
    }
  }

  if (!drawn) {
    thumb.deleteSprite();
    unlock();
    Serial.printf("[artwork] lcd thumbnail draw failed: %s\n", imagePath.c_str());
    if (fillFrame) albumArtTrace("image decoder could not create cover thumbnail: %s", imagePath.c_str());
    return false;
  }

  if (idlePrewarmCancellationRequested()) {
    thumb.deleteSprite();
    unlock();
    return false;
  }

  // Playback can start while the decoder is preparing an idle logo.
  if (preferRam || PlayerState::instance().snapshot().playing) {
    bool sourceCurrent = true;
    if (guardSourceChanges) {
      uint64_t currentFingerprint = 0;
      sourceCurrent = artworkFileFingerprint(imagePath, currentFingerprint) && currentFingerprint == sourceFingerprint;
    }
    if (!sourceCurrent) { thumb.deleteSprite(); unlock(); return false; }
    bool published = false;
    {
      // Evicting a RAM entry must not remove an oversized/unsupported
      // original's only browser representation: retain its disk BMP fallback.
      ReadOnlyStorage::File webSource(LittleFS.mountpoint(), imagePath.c_str());
      if (WebArtwork::inspect(webSource) != WebArtwork::Format::None) {
        ArtworkRevision::Publication publication;
        published = LcdThumbnailRam::publish(thumbPath.c_str(),
            static_cast<const uint8_t*>(thumb.getBuffer()), LCD_THUMB_SIZE);
      }
    }
    if (published) {
      thumb.deleteSprite(); markThumbnailReady(imagePath, thumbPath); unlock();
      artworkTraceSerial.printf("[artwork] LCD station logo ready in PSRAM: %s\n", thumbPath.c_str());
      return true;
    }
    // All slots leased, or PSRAM low: retain the existing disk-cache fallback.
    if (!cacheBudgetReserved) enforceCacheBudget(LCD_THUMB_BYTES, imagePath);
  }

  String tempPath = thumbPath + ".tmp";
  bool ok = false;
  {
    ArtworkPhaseTrace phase("lcd-write", fillFrame);
    SR_ACTIVITY(ThumbnailWrite);
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) LittleFS.remove(tempPath);
    File out = LittleFS.open(tempPath, "w");
    if (!out) {
      thumb.deleteSprite();
      unlock();
      Serial.printf("[artwork] lcd thumbnail temp open failed: %s\n", tempPath.c_str());
      return false;
    }
    out.setBufferSize(512);
    const uint8_t header[8] = {
      'S', 'R', '5', '6',
      static_cast<uint8_t>(LCD_THUMB_SIZE & 0xFF),
      static_cast<uint8_t>((LCD_THUMB_SIZE >> 8) & 0xFF),
      static_cast<uint8_t>(LCD_THUMB_SIZE & 0xFF),
      static_cast<uint8_t>((LCD_THUMB_SIZE >> 8) & 0xFF)
    };
    const uint8_t* pixels = static_cast<const uint8_t*>(thumb.getBuffer());
    const size_t pixelBytes = static_cast<size_t>(LCD_THUMB_SIZE) * LCD_THUMB_SIZE * sizeof(uint16_t);
    ok = out.write(header, sizeof(header)) == sizeof(header) &&
         pixels && writeBufferYielding(out, pixels, pixelBytes);
    out.flush();
    out.close();
    thumb.deleteSprite();
  }

  if (idlePrewarmCancellationRequested()) {
    LittleFS.remove(tempPath);
    unlock();
    return false;
  }

  if (!ok) {
    LittleFS.remove(tempPath);
    unlock();
    Serial.printf("[artwork] lcd thumbnail write failed: %s\n", tempPath.c_str());
    return false;
  }

  {
    ArtworkPhaseTrace phase("lcd-commit", fillFrame);
    if (guardSourceChanges) {
      uint64_t currentFingerprint = 0;
      if (!artworkFileFingerprint(imagePath, currentFingerprint) || currentFingerprint != sourceFingerprint) {
        LittleFS.remove(tempPath);
        unlock();
        Serial.printf("[artwork] lcd thumbnail source changed, retrying: %s\n", imagePath.c_str());
        return false;
      }
    }
    ArtworkRevision::Publication publication;
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), thumbPath.c_str())) LittleFS.remove(thumbPath);
    if (!LittleFS.rename(tempPath, thumbPath)) {
      LittleFS.remove(tempPath);
      unlock();
      Serial.printf("[artwork] lcd thumbnail rename failed: %s\n", thumbPath.c_str());
      return false;
    }
    ++lcdDiskWrites;
  }

  if (!cacheBudgetReserved) {
    ArtworkPhaseTrace phase("lcd-cache-final", fillFrame);
    enforceCacheBudget(0, thumbPath);
  }
  markThumbnailReady(imagePath, thumbPath);
  unlock();
  if (!fillFrame) artworkTraceSerial.printf("[artwork] LCD station logo ready: %s\n", thumbPath.c_str());
  Serial.printf("[artwork] lcd thumbnail cached: %s from %s %ux%u %.2fx %lums\n",
                thumbPath.c_str(),
                imagePath.c_str(),
                static_cast<unsigned>(size.width),
                static_cast<unsigned>(size.height),
                scale,
                millis() - started);
  return true;
}

static void* artworkAlloc(size_t size) {
  void* ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ptr) ptr = malloc(size);
  return ptr;
}

static bool isBase64PayloadByte(uint8_t c) {
  return isalnum(c) || c == '+' || c == '/' || c == '=';
}

bool ArtworkCache::finalizeImagePayload(const String& sourcePath, size_t offset, size_t length, const String& key, String& outPath) {
  if (!length || length > MAX_ARTWORK_BYTES) return false;
  enforceCacheBudget(length);

  File source = LittleFS.open(sourcePath, "r");
  if (!source) return false;

  size_t sourceSize = source.size();
  if (offset > sourceSize || length > sourceSize - offset) {
    source.close();
    return false;
  }

  String payloadPath = cachePath(key, ".payload");
  if (ReadOnlyStorage::exists(LittleFS.mountpoint(), payloadPath.c_str())) LittleFS.remove(payloadPath);

  File payload = LittleFS.open(payloadPath, "w");
  if (!payload) {
    source.close();
    return false;
  }

  if (!source.seek(offset)) {
    payload.close();
    source.close();
    LittleFS.remove(payloadPath);
    return false;
  }

  uint8_t buffer[1024];
  size_t remaining = length;
  while (remaining > 0) {
    size_t toRead = min(remaining, sizeof(buffer));
    int readLen = source.read(buffer, toRead);
    if (readLen <= 0) break;
    if (payload.write(buffer, readLen) != static_cast<size_t>(readLen)) break;
    remaining -= readLen;
  }

  payload.flush();
  payload.close();
  source.close();

  if (remaining != 0) {
    LittleFS.remove(payloadPath);
    return false;
  }

  String extension = detectDownloadedExtension(payloadPath);
  if (!extension.length()) {
    bool ok = extractIcoImage(payloadPath, key, outPath);
    LittleFS.remove(payloadPath);
    return ok;
  }

  String finalPath = cachePath(key, extension);
  {
    ArtworkRevision::Publication publication;
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), finalPath.c_str())) LittleFS.remove(finalPath);
    if (!LittleFS.rename(payloadPath, finalPath)) {
      LittleFS.remove(payloadPath);
      return false;
    }
  }

  outPath = finalPath;
  const bool fillFrame = key.startsWith("embedded:") &&
                         AppConfig::instance().displayArtworkMode == "album";
  ensureLcdThumbnail(finalPath, fillFrame);
  enforceCacheBudget(0, finalPath);
  return true;
}

bool ArtworkCache::requestLcdThumbnail(const String& imagePath, bool idlePrewarm, bool fillFrame) {
  if (AlbumArtStore::isPath(imagePath)) return static_cast<bool>(AlbumArtStore::instance().acquire(imagePath));
  if (!imagePath.length() || imagePath.startsWith("http://") || imagePath.startsWith("https://")) return false;

  String lower = imagePath;
  lower.toLowerCase();
  if (lower.endsWith(LCD_THUMB_EXT)) {
    if (thumbnailKnownReady(imagePath, imagePath)) return true;
    bool valid = validLcdThumbnailFile(imagePath);
    if (valid) markThumbnailReady(imagePath, imagePath);
    return valid;
  }
  if (!lower.endsWith(".png") && !lower.endsWith(".jpg") && !lower.endsWith(".jpeg") && !lower.endsWith(".bmp")) return false;

  String thumbPath = lcdThumbnailPath(imagePath, fillFrame);
  if (thumbnailKnownReady(imagePath, thumbPath)) return true;
  if (!ReadOnlyStorage::exists(LittleFS.mountpoint(), imagePath.c_str())) {
    clearThumbnailReady(imagePath);
    return false;
  }
  if (validLcdThumbnailFile(thumbPath)) {
    markThumbnailReady(imagePath, thumbPath);
    return true;
  }
  if (isDownloadActive()) return false;
  unsigned long now = millis();
  String attemptSource = imagePath + (fillFrame ? ":fill" : "");
  if (lastThumbnailAttemptSource == attemptSource &&
      now - lastThumbnailAttemptMs < THUMBNAIL_RETRY_MS) {
    return false;
  }
  lastThumbnailAttemptSource = attemptSource;
  lastThumbnailAttemptMs = now;

  Serial.printf("[artwork] lcd thumbnail task start: %s\n", imagePath.c_str());
  return startThumbnailTask(imagePath, idlePrewarm, fillFrame);
}

bool ArtworkCache::lcdThumbnailReady(const String& imagePath, bool fillFrame) {
  if (AlbumArtStore::isPath(imagePath)) return static_cast<bool>(AlbumArtStore::instance().acquire(imagePath));
  if (!imagePath.length() || imagePath.startsWith("http://") || imagePath.startsWith("https://")) return false;
  String thumbPath = lcdThumbnailPath(imagePath, fillFrame);
  if (!thumbPath.length()) return false;
  if (thumbnailKnownReady(imagePath, thumbPath)) return true;
  static String lastProbeKey;
  static unsigned long lastProbeMs = 0;
  const String probeKey = imagePath + (fillFrame ? ":fill" : "");
  const unsigned long now = millis();
  if (lastProbeKey == probeKey && now - lastProbeMs < 250) return false;
  lastProbeKey = probeKey;
  lastProbeMs = now;
  if (!validLcdThumbnailFile(thumbPath)) return false;
  markThumbnailReady(imagePath, thumbPath);
  return true;
}

bool ArtworkCache::artworkExists(const String& imagePath) const {
  if (AlbumArtStore::isPath(imagePath)) return static_cast<bool>(AlbumArtStore::instance().acquire(imagePath));
  return imagePath.length() && artworkFileExists(imagePath);
}

bool ArtworkCache::stationArtworkReady(int stationId, String* outPath) const {
  if (outPath) *outPath = "";
  if (stationId < 0) return false;

  Station station;
  if (!StationManager::instance().getStation(stationId, station)) return false;

  String logo = station.logo;
  logo.trim();
  if (!logo.length()) return true;

  String imagePath;
  if (isRemoteArtworkSource(logo)) {
    if (!findExistingLcdArtworkPath(logo, imagePath) &&
        !findExistingCachePath(logo, imagePath)) return false;
  } else {
    imagePath = preferredLocalArtworkPath(logo);
  }

  if (!supportedArtworkFile(imagePath) || !artworkFileExists(imagePath)) return false;

  String lower = imagePath;
  lower.toLowerCase();
  if (lower.endsWith(LCD_THUMB_EXT)) {
    if (!validLcdThumbnailFile(imagePath)) return false;
    if (outPath) *outPath = imagePath;
    return true;
  }

  String thumbPath = lcdThumbnailPath(imagePath);
  if (!thumbnailKnownReady(imagePath, thumbPath) && !validLcdThumbnailFile(thumbPath)) {
    return false;
  }

  if (outPath) *outPath = imagePath;
  return true;
}

bool ArtworkCache::stationWebArtworkPath(int stationId, String& outPath) const {
  outPath = "";
  Station station;
  if (stationId < 0 || !StationManager::instance().getStation(stationId, station)) return false;
  String source = station.logo;
  source.trim();
  if (!source.length()) return false;
  if (isRemoteArtworkSource(source)) {
    String cached;
    if (!findExistingCachePath(source, cached)) return false;
    source = cached;
  } else {
    source = preferredLocalArtworkPath(source);
  }
  String lower = source;
  lower.toLowerCase();
  if (!lower.endsWith(".png") && !lower.endsWith(".jpg") && !lower.endsWith(".jpeg")) return false;
  ReadOnlyStorage::File file(LittleFS.mountpoint(), source.c_str());
  if (WebArtwork::inspect(file) == WebArtwork::Format::None) return false;
  outPath = source;
  return true;
}

bool ArtworkCache::deferStationPlayback(int stationId) {
  if (stationId < 0) return false;

  Station station;
  if (!StationManager::instance().getStation(stationId, station)) return false;

  String logo = station.logo;
  logo.trim();
  if (!logo.length()) return false;

  String readyPath;
  if (stationArtworkReady(stationId, &readyPath)) return false;

  const String activeLogo = activeDownloadLabel();
  if (isRemoteArtworkSource(activeLogo) && activeLogo != logo) cancelIdlePrewarm();
  requestPrewarm(logo, true);

  if (pendingMutex && xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) != pdTRUE) {
    return false;
  }

  pendingPlaybackStationId = stationId;
  pendingPlaybackStartedMs = millis();

  if (pendingMutex) xSemaphoreGive(pendingMutex);
  Serial.printf("[artwork] playback deferred for station %d until artwork is ready\n", stationId);
  return true;
}

void ArtworkCache::cancelPendingPlayback() {
  if (pendingMutex && xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) != pdTRUE) return;

  pendingPlaybackStationId = -1;
  pendingPlaybackStartedMs = 0;

  if (pendingMutex) xSemaphoreGive(pendingMutex);
}

bool ArtworkCache::prepareStationForPlayback(int stationId, String& outPath, uint32_t budgetMs) {
  (void)budgetMs;
  outPath = "";
  if (stationId < 0) return false;

  if (stationArtworkReady(stationId, &outPath)) return true;
  deferStationPlayback(stationId);
  return false;
}

void ArtworkCache::processPendingPlayback(const PlayerStateSnapshot& state) {
  int stationId = -1;
  unsigned long startedMs = 0;

  if (pendingMutex && xSemaphoreTake(pendingMutex, 0) == pdTRUE) {
    stationId = pendingPlaybackStationId;
    startedMs = pendingPlaybackStartedMs;
    xSemaphoreGive(pendingMutex);
  } else if (!pendingMutex) {
    stationId = pendingPlaybackStationId;
    startedMs = pendingPlaybackStartedMs;
  }

  if (stationId < 0) return;
  if (state.playing || state.stationId != stationId) {
    cancelPendingPlayback();
    return;
  }

  String artworkPath;
  bool ready = stationArtworkReady(stationId, &artworkPath);
  bool timedOut = startedMs > 0 && millis() - startedMs >= PENDING_PLAYBACK_TIMEOUT_MS;
  if (!ready && !timedOut) return;

  cancelPendingPlayback();

  PlayerStateSnapshot current = PlayerState::instance().snapshot();
  if (current.playing || current.stationId != stationId) return;

  if (ready && artworkPath.length() && current.cachedArtworkPath != artworkPath) {
    PlayerState::instance().setCachedArtworkPath(artworkPath);
  }

  JsonDocument cmd;
  cmd["play"] = true;
  if (PlayerState::instance().applyCommand(cmd)) {
    requestStateSave();
    Serial.printf("[artwork] playback resumed for station %d%s\n",
                  stationId,
                  ready ? " with artwork" : " without artwork after timeout");
    Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
  }
}

bool ArtworkCache::waitForActiveArtworkJob(const String& source, String& outPath, uint32_t budgetMs) {
  outPath = "";
  if (!source.length() || budgetMs < 250) return false;

  String labels[3] = {
    source,
    String("prepare:") + source,
    String("thumb:") + source
  };

  String activeLabel = activeDownloadLabel();
  bool matching = false;
  for (const String& label : labels) {
    if (activeLabel == label) {
      matching = true;
      break;
    }
  }
  if (!matching) return false;

  const uint32_t deadlineMs = millis() + budgetMs;
  while (!deadlineReached(deadlineMs)) {
    String existingPath;
    if (isRemoteArtworkSource(source)) {
      if (findExistingLcdArtworkPath(source, existingPath)) {
        outPath = existingPath;
        return true;
      }
      if (findExistingCachePath(source, existingPath) && ensureLcdThumbnail(existingPath)) {
        outPath = existingPath;
        return true;
      }
    } else if (ReadOnlyStorage::exists(LittleFS.mountpoint(), source.c_str()) && ensureLcdThumbnail(source)) {
      outPath = source;
      return true;
    }

    if (!isDownloadActive()) break;
    activeLabel = activeDownloadLabel();
    matching = false;
    for (const String& label : labels) {
      if (activeLabel == label) {
        matching = true;
        break;
      }
    }
    if (!matching) return false;
    vTaskDelay(pdMS_TO_TICKS(25));
  }

  String existingPath;
  if (isRemoteArtworkSource(source)) {
    if (findExistingLcdArtworkPath(source, existingPath)) {
      outPath = existingPath;
      return true;
    }
    if (findExistingCachePath(source, existingPath) && ensureLcdThumbnail(existingPath)) {
      outPath = existingPath;
      return true;
    }
  } else if (ReadOnlyStorage::exists(LittleFS.mountpoint(), source.c_str()) && ensureLcdThumbnail(source)) {
    outPath = source;
    return true;
  }

  return false;
}

bool ArtworkCache::prepareArtworkSourceForPlayback(const String& source, String& outPath, uint32_t budgetMs) {
  outPath = "";
  String item = source;
  item.trim();
  if (!item.length()) return true;

  if (!isRemoteArtworkSource(item)) {
    String localPath = preferredLocalArtworkPath(item);
    if (!supportedArtworkFile(localPath) || !ReadOnlyStorage::exists(LittleFS.mountpoint(), localPath.c_str())) return false;
    if (ensureLcdThumbnail(localPath)) {
      outPath = localPath;
      return true;
    }
    waitForActiveArtworkJob(localPath, outPath, min<uint32_t>(budgetMs, 2500));
    if (outPath.length()) return true;
    requestPrewarm(localPath, true);
    return false;
  }

  String existingPath;
  if (findExistingLcdArtworkPath(item, existingPath)) {
    outPath = existingPath;
    return true;
  }
  if (findExistingCachePath(item, existingPath)) {
    if (ensureLcdThumbnail(existingPath)) {
      outPath = existingPath;
      return true;
    }
    waitForActiveArtworkJob(existingPath, outPath, min<uint32_t>(budgetMs, 2500));
    if (outPath.length()) return true;
    requestPrewarm(existingPath, true);
    return false;
  }

  if (!WiFi.isConnected() || budgetMs < 1000) {
    requestPrewarm(item, true);
    return false;
  }

  if (isDownloadActive()) {
    if (waitForActiveArtworkJob(item, outPath, budgetMs)) return true;
    requestPrewarm(item, true);
    return false;
  }

  unsigned long started = millis();
  if (!markDownloadStarted(String("prepare:") + item)) {
    requestPrewarm(item, true);
    return false;
  }

  String downloadedPath;
  bool ok = download(item, downloadedPath, budgetMs);
  markDownloadFinished();
  lastUrl = item;
  lastAttemptMs = millis();

  if (ok && downloadedPath.length()) {
    outPath = downloadedPath;
    Serial.printf("[artwork] prepared before playback: %s in %lums\n",
                  downloadedPath.c_str(),
                  static_cast<unsigned long>(millis() - started));
    return true;
  }

  requestPrewarm(item, true);
  return false;
}

bool ArtworkCache::stateUsesArtworkPath(const PlayerStateSnapshot& state, const String& imagePath) const {
  if (!imagePath.length() || !imagePath.startsWith("/")) return false;
  if (state.cachedArtworkPath == imagePath) return true;
  if (state.albumArtworkPath == imagePath) return true;

  if (state.stationLogo.length() && !isRemoteArtworkSource(state.stationLogo)) {
    if (preferredLocalArtworkPath(state.stationLogo) == imagePath) return true;
  }

  String existingPath;
  if (state.embeddedArtworkKey.length() &&
      findExistingCachePath(state.embeddedArtworkKey, existingPath) &&
      existingPath == imagePath) {
    return true;
  }
  if (isRemoteArtworkSource(state.streamLogoUrl) &&
      (findExistingLcdArtworkPath(state.streamLogoUrl, existingPath) ||
       findExistingCachePath(state.streamLogoUrl, existingPath)) &&
      existingPath == imagePath) {
    return true;
  }
  if (isRemoteArtworkSource(state.stationLogo) &&
      (findExistingLcdArtworkPath(state.stationLogo, existingPath) ||
       findExistingCachePath(state.stationLogo, existingPath)) &&
      existingPath == imagePath) {
    return true;
  }

  return false;
}

bool ArtworkCache::refreshArtworkIfThumbnailReady(const String& imagePath, const PlayerStateSnapshot& state, bool fillFrame) {
  if (!stateUsesArtworkPath(state, imagePath)) return false;

  String thumbPath = lcdThumbnailPath(imagePath, fillFrame);
  if (!thumbPath.length()) return false;
  if (AlbumArtStore::isPath(imagePath)) {
    if (!lcdThumbnailReady(imagePath, fillFrame)) return false;
  } else if (!thumbnailKnownReady(imagePath, thumbPath)) {
    if (!validLcdThumbnailFile(thumbPath)) return false;
    markThumbnailReady(imagePath, thumbPath);
  }

  String refreshKey = imagePath + (fillFrame ? ":fill" : "");
  const auto ram = LcdThumbnailRam::acquire(thumbPath.c_str());
  if (ram) refreshKey += ":" + String(static_cast<long>(ram.modified()));
  if (lastArtworkRefreshPath != refreshKey) {
    lastArtworkRefreshPath = refreshKey;
    artworkTraceSerial.printf("[artwork] lcd thumbnail ready, refreshing display: %s\n", imagePath.c_str());
    if (AppConfig::instance().displayArtworkMode == "album" && state.playing) {
      // Rebuild the model so it can switch from the station-logo fallback to
      // album art only after the fill-cropped LCD thumbnail is valid.
      Display::instance().render(DisplayPresenter::build(PlayerState::instance()));
    }
    // A prepared station fallback can keep the exact same model/path (notably
    // with no track metadata). render() then coalesces the unchanged model, so
    // also queue the artwork event; its render key redraws only newly ready art.
    Display::instance().refreshArtwork();
  }
  return true;
}

bool ArtworkCache::writeBmpFromIcoDib(const String& sourcePath, size_t offset, size_t length, const String& key, String& outPath) {
  if (length < 40 || length > MAX_ARTWORK_BYTES) return false;
  enforceCacheBudget(length + 14);

  File source = LittleFS.open(sourcePath, "r");
  if (!source) return false;
  size_t sourceSize = source.size();
  if (offset > sourceSize || length > sourceSize - offset || !source.seek(offset)) {
    source.close();
    return false;
  }

  uint8_t* dib = static_cast<uint8_t*>(artworkAlloc(length));
  if (!dib) {
    source.close();
    return false;
  }

  size_t readLen = source.read(dib, length);
  source.close();
  if (readLen != length) {
    free(dib);
    return false;
  }

  uint32_t headerSize = readLe32At(dib);
  if (headerSize < 40 || headerSize > length) {
    free(dib);
    return false;
  }

  int32_t widthSigned = readLe32SignedAt(dib + 4);
  int32_t heightSigned = readLe32SignedAt(dib + 8);
  uint16_t planes = readLe16At(dib + 12);
  uint16_t bitCount = readLe16At(dib + 14);
  uint32_t compression = readLe32At(dib + 16);
  uint32_t colorsUsed = headerSize >= 40 ? readLe32At(dib + 32) : 0;

  if (widthSigned <= 0 || heightSigned == 0 || planes != 1 ||
      !(bitCount == 1 || bitCount == 4 || bitCount == 8 || bitCount == 16 || bitCount == 24 || bitCount == 32) ||
      compression > 3) {
    free(dib);
    return false;
  }

  uint32_t width = static_cast<uint32_t>(widthSigned);
  uint32_t dibHeightAbs = heightSigned < 0 ? static_cast<uint32_t>(-heightSigned) : static_cast<uint32_t>(heightSigned);
  uint32_t imageHeight = dibHeightAbs;
  if (imageHeight >= 2) {
    imageHeight /= 2;
  }
  if (imageHeight == 0 || width > 512 || imageHeight > 512) {
    free(dib);
    return false;
  }

  uint32_t paletteEntries = 0;
  if (bitCount <= 8) {
    paletteEntries = colorsUsed ? colorsUsed : (1UL << bitCount);
  }
  uint32_t paletteBytes = paletteEntries * 4;
  if (headerSize + paletteBytes > length) {
    free(dib);
    return false;
  }

  uint32_t rowBytes = ((width * bitCount + 31) / 32) * 4;
  uint32_t pixelBytes = rowBytes * imageHeight;
  uint32_t payloadBytes = headerSize + paletteBytes + pixelBytes;
  if (payloadBytes > length || payloadBytes < headerSize) {
    free(dib);
    return false;
  }

  uint32_t patchedHeight = heightSigned < 0
                             ? static_cast<uint32_t>(-static_cast<int32_t>(imageHeight))
                             : imageHeight;
  dib[8] = static_cast<uint8_t>(patchedHeight & 0xFF);
  dib[9] = static_cast<uint8_t>((patchedHeight >> 8) & 0xFF);
  dib[10] = static_cast<uint8_t>((patchedHeight >> 16) & 0xFF);
  dib[11] = static_cast<uint8_t>((patchedHeight >> 24) & 0xFF);

  String bmpPath = cachePath(key, ".bmp");
  if (ReadOnlyStorage::exists(LittleFS.mountpoint(), bmpPath.c_str())) LittleFS.remove(bmpPath);

  File out = LittleFS.open(bmpPath, "w");
  if (!out) {
    free(dib);
    return false;
  }

  uint32_t bmpSize = 14 + payloadBytes;
  uint32_t pixelOffset = 14 + headerSize + paletteBytes;
  out.write(static_cast<uint8_t>('B'));
  out.write(static_cast<uint8_t>('M'));
  writeLe32(out, bmpSize);
  writeLe16(out, 0);
  writeLe16(out, 0);
  writeLe32(out, pixelOffset);

  bool ok = out.write(dib, payloadBytes) == payloadBytes;
  out.flush();
  out.close();
  free(dib);

  if (!ok) {
    LittleFS.remove(bmpPath);
    return false;
  }

  outPath = bmpPath;
  ensureLcdThumbnail(bmpPath);
  enforceCacheBudget(0, bmpPath);
  Serial.printf("[artwork] ico dib cached as bmp: %s %ux%u %ubpp\n",
                bmpPath.c_str(),
                static_cast<unsigned>(width),
                static_cast<unsigned>(imageHeight),
                static_cast<unsigned>(bitCount));
  return true;
}

bool ArtworkCache::extractIcoImage(const String& sourcePath, const String& key, String& outPath) {
  File file = LittleFS.open(sourcePath, "r");
  if (!file) return false;

  size_t sourceSize = file.size();
  uint8_t header[6] = {0};
  if (sourceSize < sizeof(header) || file.read(header, sizeof(header)) != sizeof(header)) {
    file.close();
    return false;
  }

  uint16_t reserved = readLe16At(header);
  uint16_t type = readLe16At(header + 2);
  uint16_t count = readLe16At(header + 4);
  if (reserved != 0 || type != 1 || count == 0 || count > 32 ||
      sourceSize < 6 + static_cast<size_t>(count) * 16) {
    file.close();
    return false;
  }

  std::vector<IcoEntry> entries;
  entries.reserve(count);
  for (uint16_t i = 0; i < count; ++i) {
    uint8_t dir[16] = {0};
    if (file.read(dir, sizeof(dir)) != sizeof(dir)) {
      file.close();
      return false;
    }

    IcoEntry entry;
    entry.width = dir[0] == 0 ? 256 : dir[0];
    entry.height = dir[1] == 0 ? 256 : dir[1];
    entry.bitCount = readLe16At(dir + 6);
    entry.bytes = readLe32At(dir + 8);
    entry.offset = readLe32At(dir + 12);

    if (!entry.bytes || entry.bytes > MAX_ARTWORK_BYTES ||
        entry.offset > sourceSize || entry.bytes > sourceSize - entry.offset) {
      continue;
    }

    uint8_t sig[8] = {0};
    if (file.seek(entry.offset) && file.read(sig, sizeof(sig)) == sizeof(sig)) {
      entry.compressed = (sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G') ||
                         (sig[0] == 0xFF && sig[1] == 0xD8 && sig[2] == 0xFF);
    }
    file.seek(6 + static_cast<size_t>(i + 1) * 16);
    entries.push_back(entry);
  }
  file.close();

  if (entries.empty()) return false;

  auto betterEntry = [](const IcoEntry& candidate, const IcoEntry& current) {
    auto score = [](const IcoEntry& entry) -> int32_t {
      int32_t longest = max<int32_t>(entry.width, entry.height);
      int32_t targetPenalty = longest <= 192 ? 192 - longest : (longest - 192) * 3;
      int32_t bitBonus = min<int32_t>(entry.bitCount, 32);
      return 10000 - targetPenalty + bitBonus;
    };
    return score(candidate) > score(current);
  };

  bool hasCompressed = false;
  IcoEntry bestCompressed;
  for (const IcoEntry& entry : entries) {
    if (!entry.compressed) continue;
    if (!hasCompressed || betterEntry(entry, bestCompressed)) {
      bestCompressed = entry;
      hasCompressed = true;
    }
  }

  if (hasCompressed &&
      finalizeImagePayload(sourcePath, bestCompressed.offset, bestCompressed.bytes, key, outPath)) {
    Serial.printf("[artwork] ico compressed payload extracted: %s\n", outPath.c_str());
    return true;
  }

  bool hasDib = false;
  IcoEntry bestDib;
  for (const IcoEntry& entry : entries) {
    if (entry.compressed || entry.bytes < 40) continue;
    if (!hasDib || betterEntry(entry, bestDib)) {
      bestDib = entry;
      hasDib = true;
    }
  }

  if (hasDib) {
    return writeBmpFromIcoDib(sourcePath, bestDib.offset, bestDib.bytes, key, outPath);
  }

  return false;
}

bool ArtworkCache::decodeBase64File(const String& sourcePath, const String& decodedPath) {
  File source = LittleFS.open(sourcePath, "r");
  if (!source) return false;

  size_t sourceSize = source.size();
  if (sourceSize < 16 || sourceSize > MAX_ARTWORK_BYTES) {
    source.close();
    return false;
  }

  uint8_t* encoded = static_cast<uint8_t*>(artworkAlloc(sourceSize + 1));
  if (!encoded) {
    source.close();
    return false;
  }

  size_t readLen = source.read(encoded, sourceSize);
  source.close();
  if (readLen != sourceSize) {
    free(encoded);
    return false;
  }

  size_t filteredLen = 0;
  for (size_t i = 0; i < sourceSize; ++i) {
    uint8_t c = encoded[i];
    if (isBase64PayloadByte(c)) {
      encoded[filteredLen++] = c;
    } else if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
      continue;
    } else {
      free(encoded);
      return false;
    }
  }

  if (filteredLen < 16) {
    free(encoded);
    return false;
  }

  size_t decodedLen = 0;
  int rc = mbedtls_base64_decode(nullptr, 0, &decodedLen, encoded, filteredLen);
  if (rc != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL || decodedLen == 0 || decodedLen > MAX_ARTWORK_BYTES) {
    free(encoded);
    return false;
  }

  uint8_t* decoded = static_cast<uint8_t*>(artworkAlloc(decodedLen));
  if (!decoded) {
    free(encoded);
    return false;
  }

  size_t actualLen = 0;
  rc = mbedtls_base64_decode(decoded, decodedLen, &actualLen, encoded, filteredLen);
  free(encoded);
  if (rc != 0 || actualLen == 0 || actualLen > MAX_ARTWORK_BYTES) {
    free(decoded);
    return false;
  }

  if (ReadOnlyStorage::exists(LittleFS.mountpoint(), decodedPath.c_str())) LittleFS.remove(decodedPath);
  File out = LittleFS.open(decodedPath, "w");
  if (!out) {
    free(decoded);
    return false;
  }

  bool ok = out.write(decoded, actualLen) == actualLen;
  out.flush();
  out.close();
  free(decoded);
  if (!ok) {
    LittleFS.remove(decodedPath);
    return false;
  }

  return true;
}

bool ArtworkCache::normalizeEmbeddedImage(const String& tempPath, const String& key, String& outPath) {
  File file = LittleFS.open(tempPath, "r");
  if (!file) return false;
  size_t size = file.size();
  file.close();

  if (finalizeImagePayload(tempPath, 0, size, key, outPath)) return true;

  file = LittleFS.open(tempPath, "r");
  if (!file) return false;

  uint32_t pictureType = 0;
  uint32_t mimeLen = 0;
  bool parsedFlacPicture = false;
  if (readBe32(file, pictureType) &&
      readBe32(file, mimeLen) &&
      pictureType <= 20 &&
      mimeLen > 4 &&
      mimeLen < 80 &&
      file.position() + mimeLen < size) {
    if (file.seek(file.position() + mimeLen)) {
      uint32_t descLen = 0;
      if (readBe32(file, descLen) && descLen < 4096 && file.position() + descLen + 20 <= size) {
        file.seek(file.position() + descLen + 16);
        uint32_t dataLen = 0;
        if (readBe32(file, dataLen)) {
          size_t dataPos = file.position();
          if (dataLen > 0 && dataLen <= MAX_ARTWORK_BYTES && dataPos + dataLen <= size) {
            parsedFlacPicture = true;
            file.close();
            if (finalizeImagePayload(tempPath, dataPos, dataLen, key, outPath)) return true;
          }
        }
      }
    }
  }
  if (file) file.close();

  file = LittleFS.open(tempPath, "r");
  if (!file) return false;

  int encoding = file.read();
  bool parsedApic = false;
  if (encoding >= 0 && size > 16) {
    String mime;
    while (file.available() && mime.length() < 80) {
      int c = file.read();
      if (c <= 0) break;
      mime += static_cast<char>(c);
    }
    if (mime.startsWith("image/") && file.available()) {
      file.read();
      size_t guard = 0;
      if (encoding == 1 || encoding == 2) {
        int prev = -1;
        while (file.available() && guard++ < 1024) {
          int c = file.read();
          if (prev == 0 && c == 0) break;
          prev = c;
        }
      } else {
        while (file.available() && guard++ < 1024) {
          if (file.read() == 0) break;
        }
      }
      size_t dataPos = file.position();
      if (dataPos < size) {
        parsedApic = true;
        file.close();
        if (finalizeImagePayload(tempPath, dataPos, size - dataPos, key, outPath)) return true;
      }
    }
  }
  if (file) file.close();

  String decodedPath = cachePath(key, ".decoded");
  if (decodeBase64File(tempPath, decodedPath)) {
    bool ok = normalizeEmbeddedImage(decodedPath, key, outPath);
    LittleFS.remove(decodedPath);
    if (ok) return true;
  }

  if (!parsedFlacPicture && !parsedApic) {
    Serial.println("[artwork] embedded image parser did not find a PNG/JPG payload");
  }
  return false;
}

bool ArtworkCache::appendHttpRange(const String& url, uint32_t offset, uint32_t length, File& outFile,
                                  const String& expectedKey) {
  if (!length || length > MAX_ARTWORK_BYTES) return false;
  ArtworkHttp::Options options;
  options.range = "bytes=" + String(offset) + "-" + String(offset + length - 1);
  options.cancelled = [&]() {
    PlayerStateSnapshot current = PlayerState::instance().snapshot();
    return !current.playing || !audioConnectionReady || current.embeddedArtworkKey != expectedKey;
  };
  ArtworkHttp::Response response;
  if (!ArtworkHttp::get(url, length, response, options) || response.size != length) {
    albumArtTrace("embedded range failed: %s (%u/%u bytes)", response.error.c_str(),
                  static_cast<unsigned>(response.size), static_cast<unsigned>(length));
    return false;
  }
  return writeBufferYielding(outFile, response.data, response.size);
}

bool ArtworkCache::downloadEmbedded(const String& url, const std::vector<uint32_t>& segments, const String& key, String& outPath) {
  if ((!url.startsWith("http://") && !url.startsWith("https://")) ||
      !key.length() ||
      segments.size() < 2 ||
      (segments.size() % 2) != 0 ||
      segments.size() / 2 > MAX_EMBEDDED_SEGMENTS) {
    return false;
  }

  size_t total = 0;
  for (size_t i = 0; i + 1 < segments.size(); i += 2) {
    total += segments[i + 1];
    if (total > MAX_ARTWORK_BYTES) return false;
  }
  enforceCacheBudget(total);

  String tempPath = cachePath(key, ".emb");
  if (ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) LittleFS.remove(tempPath);

  File temp = LittleFS.open(tempPath, "w");
  if (!temp) return false;

  for (size_t i = 0; i + 1 < segments.size(); i += 2) {
    if (!appendHttpRange(url, segments[i], segments[i + 1], temp, key)) {
      temp.close();
      LittleFS.remove(tempPath);
      return false;
    }
  }

  temp.flush();
  temp.close();

  bool ok = normalizeEmbeddedImage(tempPath, key, outPath);
  LittleFS.remove(tempPath);
  if (ok) enforceCacheBudget(0, outPath);
  return ok;
}

bool ArtworkCache::importLocalImage(const String& url, const String& tempPath, String& outPath) {
  if ((!url.startsWith("http://") && !url.startsWith("https://")) ||
      !tempPath.startsWith("/cache/")) {
    return false;
  }

  String existingPath;
  if (findExistingLcdArtworkPath(url, existingPath)) {
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) LittleFS.remove(tempPath);
    outPath = existingPath;
    noteDownloadStatus(String("browser cache skipped, lcd cache ready ") + existingPath);
    Serial.printf("[artwork] browser cache import skipped after task start, lcd cache ready: %s\n",
                  existingPath.c_str());
    return true;
  }

  if (!ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) return false;

  File file = LittleFS.open(tempPath, "r");
  if (!file) return false;
  size_t size = file.size();
  file.close();

  if (size == 0 || size > MAX_ARTWORK_BYTES) {
    LittleFS.remove(tempPath);
    noteDownloadStatus(String("browser cache invalid size ") + String(static_cast<unsigned>(size)));
    return false;
  }

  enforceCacheBudget(size);

  String extension = detectDownloadedExtension(tempPath);
  if (!extension.length()) {
    if (extractIcoImage(tempPath, url, outPath)) {
      LittleFS.remove(tempPath);
      String compactedPath;
      compactRemoteArtwork(url, outPath, compactedPath);
      outPath = compactedPath;
      enforceCacheBudget(0, outPath);
      noteDownloadStatus(String("browser cached ico payload ") + outPath);
      return true;
    }
    LittleFS.remove(tempPath);
    noteDownloadStatus(String("browser cache unsupported payload ") + String(static_cast<unsigned>(size)));
    return false;
  }

  String path = cachePath(url, extension);
  {
    ArtworkRevision::Publication publication;
    if (ReadOnlyStorage::exists(LittleFS.mountpoint(), path.c_str())) LittleFS.remove(path);
    if (!LittleFS.rename(tempPath, path)) {
      LittleFS.remove(tempPath);
      noteDownloadStatus(String("browser cache rename failed ") + path);
      return false;
    }
  }

  outPath = path;
  if (ensureLcdThumbnail(path)) compactRemoteArtwork(url, path, outPath);
  enforceCacheBudget(0, outPath);
  noteDownloadStatus(String("browser cached ") + outPath);
  return true;
}

static std::vector<String> resolveCoverArchiveServers(const String& url,
                                                     const ArtworkHttp::Options& options) {
  ArtworkPhaseTrace totalPhase("CAA-resolve-total");
  std::vector<String> urls;
  ArtworkHttp::Options redirectOptions = options;
  redirectOptions.followRedirects = false;
  ArtworkHttp::Response redirect;
  bool redirectOk = false;
  {
    ArtworkPhaseTrace phase("CAA-redirect");
    redirectOk = ArtworkHttp::get(ArtworkHttp::publicImageUrl(url), MAX_ARTWORK_BYTES, redirect, redirectOptions);
  }
  if (!redirectOk) {
    albumArtTrace("CAA redirect failed: %s", redirect.error.c_str());
    return urls;
  }
  const String location = redirect.location;
  const String server = ArtworkHttp::host(location);
  const int marker = location.indexOf("/download/");
  const int itemStart = marker + 10;
  const int itemEnd = location.indexOf('/', itemStart);
  if ((server != "archive.org" && !server.endsWith(".archive.org")) || marker < 0 || itemEnd <= itemStart) {
    albumArtTrace("CAA has no archive redirect: HTTP %d", redirect.status);
    return urls;
  }
  const String item = location.substring(itemStart, itemEnd);
  const String filename = location.substring(itemEnd + 1);
  if (!item.startsWith("mbid-") || !filename.length()) return urls;

  ArtworkHttp::Response metadata;
  ArtworkHttp::Options metadataOptions = options;
  metadataOptions.deadlineMs = AlbumSearchPolicy::archiveMetadataDeadline(millis(), options.deadlineMs);
  if (metadataOptions.deadlineMs && !deadlineReached(metadataOptions.deadlineMs)) {
    ArtworkPhaseTrace phase("CAA-metadata");
    if (ArtworkHttp::get("http://archive.org/metadata/" + item, ArtworkHttpPolicy::MAX_METADATA_BYTES, metadata, metadataOptions)) {
      ArtworkJson::Allocator jsonAllocator;
      JsonDocument doc(&jsonAllocator);
      JsonDocument filter(&jsonAllocator);
      filter["dir"] = true;
      filter["d1"] = true;
      filter["d2"] = true;
      if (!filter.overflowed() && deserializeJson(doc, static_cast<const uint8_t*>(metadata.data), metadata.size,
                                                 DeserializationOption::Filter(filter)) == DeserializationError::Ok) {
        const String directory = doc["dir"] | "";
        if (directory.startsWith("/")) {
          for (const char* field : {"d1", "d2"}) {
            String fileServer = doc[field] | "";
            if (fileServer.endsWith(".archive.org") && fileServer.indexOf('/') < 0) {
              addUniqueArtworkCandidate(urls, "http://" + fileServer + directory + "/" + filename);
            }
          }
        }
      }
    } else {
      albumArtTrace("Archive metadata failed: %s", metadata.error.c_str());
    }
  }
  // Metadata occasionally fails even though the redirected file is available.
  // Retain the public download URL behind the two direct archive mirrors.
  if (urls.empty()) addUniqueArtworkCandidate(urls, ArtworkHttp::publicImageUrl(location));
  albumArtTrace("CAA resolved %u archive file server(s)", static_cast<unsigned>(urls.size()));
  return urls;
}

bool ArtworkCache::prepareAlbumMemory(uint8_t*& data, size_t length, const String& key, String& outPath, bool& unavailable,
                                      uint32_t deadlineMs) {
  ArtworkPhaseTrace totalPhase("RAM-prepare-total");
  const AlbumArtPolicy::ImageInfo info = AlbumArtPolicy::inspect(data, length);
  if (!info.valid()) {
    noteDownloadStatus("unsupported/oversized RAM cover image");
    return false;
  }
  auto stillCurrent = [&]() {
    const auto current = PlayerState::instance().snapshot();
    return !idlePrewarmCancellationRequested() && current.playing &&
           key == String(ALBUM_ART_CACHE_PREFIX) + current.artist + "|" + current.title;
  };
  if (!stillCurrent()) { noteDownloadStatus("stale artwork cancelled"); return false; }
  if (deadlineReached(deadlineMs)) { noteDownloadStatus("image budget expired before RAM preparation"); return false; }
  ArtworkMemory::AlbumPreparation memoryLease;
  AlbumArtStore::Preparation frame;
  AlbumArtStore::ReserveStatus reserveStatus;
  bool reserveAttempted = false;
  bool waitedForMemory = false;
  {
    ArtworkPhaseTrace phase("RAM-reserve");
    const uint32_t retryStartedMs = millis();
    do {
      if (!stillCurrent() || deadlineReached(deadlineMs)) break;
      if (memoryLease.tryAcquire()) {
        reserveAttempted = true;
        frame = AlbumArtStore::instance().reserve(key, LCD_THUMB_SIZE, info.format, &reserveStatus);
        if (frame || (reserveStatus.failure != AlbumArtStore::ReserveFailure::SlotsBusy &&
                      reserveStatus.failure != AlbumArtStore::ReserveFailure::InternalLow)) break;
      }
      const bool jpegPressure = reserveAttempted && info.format == AlbumArtPolicy::Format::Jpeg &&
                                reserveStatus.failure == AlbumArtStore::ReserveFailure::InternalLow;
      // No frame was acquired. Keep the compressed bytes in PSRAM, but let
      // station saves run while waiting and reacquire before each reserve.
      if (jpegPressure) memoryLease.release();
      const uint32_t remainingMs = AlbumArtPolicy::ramRetryRemaining(retryStartedMs, millis(), deadlineMs, jpegPressure);
      if (!remainingMs) break;
      if (!waitedForMemory) {
        albumArtTrace("RAM wait: %s; keeping %u downloaded bytes, up to %lums",
                      reserveAttempted ? AlbumArtStore::failureName(reserveStatus.failure) : "station save active",
                      static_cast<unsigned>(length), static_cast<unsigned long>(remainingMs));
        waitedForMemory = true;
      }
      const uint32_t waitMs = min(remainingMs, AlbumArtPolicy::RAM_RETRY_INTERVAL_MS);
      vTaskDelay(max(static_cast<TickType_t>(1), pdMS_TO_TICKS(waitMs)));
    } while (true);
    if (frame && waitedForMemory) {
      albumArtTrace("RAM recovered after %lums; reusing downloaded image",
                    static_cast<unsigned long>(millis() - retryStartedMs));
    }
  }
  if (!frame && !stillCurrent()) { noteDownloadStatus("stale artwork cancelled"); return false; }
  if (deadlineReached(deadlineMs)) {
    if (frame) {
      const String expiredPath = frame->path;
      frame.reset();
      AlbumArtStore::instance().retire(expiredPath);
    }
    noteDownloadStatus("image budget expired during RAM preparation");
    return false;
  }
  if (!frame && !reserveAttempted) {
    unavailable = true;
    noteDownloadStatus("album RAM unavailable: station save still active");
    return false;
  }
  if (!frame) {
    // A PNG may need more internal scratch than a JPEG from the next source.
    // Keep that candidate-specific failure from stopping the whole search.
    unavailable = reserveStatus.failure != AlbumArtStore::ReserveFailure::InternalLow ||
                  info.format == AlbumArtPolicy::Format::Jpeg;
    albumArtTrace("RAM reserve failed: %s; internal=%u largest=%u need=%u blockNeed=%u; PSRAM=%u largest=%u; slots=%ld,%ld published=%d",
                  AlbumArtStore::failureName(reserveStatus.failure),
                  static_cast<unsigned>(reserveStatus.internalFree), static_cast<unsigned>(reserveStatus.internalLargest),
                  static_cast<unsigned>(AlbumArtPolicy::internalHeadroom(info.format)),
                  static_cast<unsigned>(AlbumArtPolicy::internalBlock(info.format)),
                  static_cast<unsigned>(reserveStatus.psramFree), static_cast<unsigned>(reserveStatus.psramLargest),
                  reserveStatus.references[0], reserveStatus.references[1], reserveStatus.published);
    noteDownloadStatus(String("album RAM unavailable: ") + AlbumArtStore::failureName(reserveStatus.failure));
    return false;
  }
  auto discard = [&]() {
    const String failedPath = frame->path;
    frame.reset(); // Release the worker lease before retiring an unpublished frame.
    AlbumArtStore::instance().retire(failedPath);
  };
  if (!stillCurrent()) {
    discard();
    noteDownloadStatus("stale artwork cancelled");
    return false;
  }
  bool drawn = false;
  {
    ArtworkPhaseTrace phase("RAM-decode");
    SR_ACTIVITY(AlbumDecode);
    vTaskDelay(1);
    lgfx::LGFX_Sprite thumb;
    thumb.setPsram(true);
    thumb.setBuffer(frame->pixels, LCD_THUMB_SIZE, LCD_THUMB_SIZE, 16);
    thumb.fillSprite(rgb565(7, 9, 9));
    const float scale = max(static_cast<float>(LCD_THUMB_SIZE) / info.width,
                            static_cast<float>(LCD_THUMB_SIZE) / info.height);
    if (info.format == AlbumArtPolicy::Format::Jpeg) {
      drawn = thumb.drawJpg(data, length, 0, 0, LCD_THUMB_SIZE, LCD_THUMB_SIZE, 0, 0, scale, scale, middle_center);
    } else {
      drawn = thumb.drawPng(data, length, 0, 0, LCD_THUMB_SIZE, LCD_THUMB_SIZE, 0, 0, scale, scale, middle_center);
      thumb.releasePngMemory();
    }
    // setBuffer() borrows the pool's pixels; the sprite does not own them.
    thumb.deleteSprite();
    phase.setResult(drawn ? " result=ok" : " result=failed");
    if (!drawn) {
      albumArtTrace("image decode failed: %s %ux%u, %u bytes",
                    info.format == AlbumArtPolicy::Format::Jpeg ? "JPEG" : "PNG",
                    info.width, info.height, static_cast<unsigned>(length));
    }
    vTaskDelay(1);
  }
  if (!drawn || !stillCurrent() || deadlineReached(deadlineMs)) {
    discard();
    noteDownloadStatus(deadlineReached(deadlineMs) ? "image budget expired during RAM decode" :
                       drawn ? "stale artwork cancelled" : "RAM cover decode failed");
    return false;
  }
  frame->format = info.format;
  frame->imageBytes = length;
  frame->image = data;
  data = nullptr; // Transfer the HTTP buffer, without copying or saving to flash.
  if (!AlbumArtStore::instance().publish(frame)) {
    discard();
    noteDownloadStatus("RAM cover publication failed");
    return false;
  }
  outPath = frame->path;
  albumArtTrace("RAM image ready: compressed=%u bytes, LCD=%ux%u; flash writes=0",
                static_cast<unsigned>(length), frame->side, frame->side);
  noteDownloadStatus("album ready in PSRAM");
  return true;
}

bool ArtworkCache::download(const String& url, String& outPath, uint32_t budgetMs, bool allowSecureFallback, const String& cacheKey,
                            bool* memoryUnavailable) {
  if (memoryUnavailable) *memoryUnavailable = false;
  const String storageKey = cacheKey.length() ? cacheKey : url;
  const bool fillFrame = cacheKey.startsWith(ALBUM_ART_CACHE_PREFIX) ||
                         (cacheKey.startsWith("embedded:") &&
                          AppConfig::instance().displayArtworkMode == "album");
  ArtworkPhaseTrace totalPhase("image-total", fillFrame);
  uint32_t deadlineMs = budgetMs > 0 ? millis() + budgetMs : 0;

  auto albumSearchStillCurrent = [&]() {
    if (!cacheKey.startsWith(ALBUM_ART_CACHE_PREFIX)) return true;
    PlayerStateSnapshot current = PlayerState::instance().snapshot();
    return current.playing && storageKey == String(ALBUM_ART_CACHE_PREFIX) + current.artist + "|" + current.title;
  };

  auto artworkCancelled = [&]() {
    if (!albumSearchStillCurrent()) {
      noteDownloadStatus("stale artwork cancelled");
      return true;
    }
    if (idlePrewarmCancellationRequested()) {
      noteDownloadStatus("idle prewarm cancelled");
      return true;
    }
    return false;
  };

  const bool albumImage = cacheKey.startsWith(ALBUM_ART_CACHE_PREFIX);
  bool albumImageReceived = false;
  bool pngMemoryLow = false;
  bool progressiveJpeg = false;
  auto pngNeedsJpeg = [&]() {
    return !AlbumArtPolicy::internalReady(AlbumArtPolicy::Format::Png,
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  };
  auto attemptDownload = [&](const String& fetchUrl, uint32_t requestDeadlineMs = 0) -> bool {
    pngMemoryLow = false;
    progressiveJpeg = false;
    if (artworkCancelled()) return false;
    if (deadlineReached(deadlineMs)) {
      noteDownloadStatus(String("budget expired before ") + fetchUrl);
      return false;
    }

    noteDownloadStatus(String("start ") + fetchUrl);

    // Drop the snapshot's strings before opening the connection or decoding.
    const bool wasPlaying = PlayerState::instance().snapshot().playing;
    ArtworkHttp::Options options;
    options.deadlineMs = requestDeadlineMs ? requestDeadlineMs : deadlineMs;
    options.allowHttps = allowSecureFallback;
    options.cancelled = [&]() {
      return idlePrewarmCancellationRequested() || !albumSearchStillCurrent() ||
             (wasPlaying && !audioConnectionReady);
    };
    ArtworkHttp::Response response;
    const unsigned long networkStartedMs = millis();
    if (!ArtworkHttp::get(fetchUrl, MAX_ARTWORK_BYTES, response, options)) {
      noteDownloadStatus(response.error + " host=" + ArtworkHttp::host(fetchUrl));
      if (!cacheKey.length()) albumArtTrace("station image request failed: %s host=%s",
          response.error.c_str(), ArtworkHttp::host(fetchUrl).c_str());
      return false;
    }
    const size_t written = response.size;
    albumArtTrace("image received: %u bytes, %lums, host=%s",
                  static_cast<unsigned>(written),
                  static_cast<unsigned long>(millis() - networkStartedMs),
                  ArtworkHttp::host(fetchUrl).c_str());

    if (!cacheKey.length() && !LcdImagePolicy::supportedPayload(response.data, written)) {
      noteDownloadStatus("station response is not a supported image; host=" + ArtworkHttp::host(fetchUrl));
      albumArtTrace("station response rejected before cache write: %u bytes, type=%s, host=%s",
          static_cast<unsigned>(written), response.contentType.c_str(), ArtworkHttp::host(fetchUrl).c_str());
      return false;
    }
    if (!cacheKey.length() &&
        LcdImagePolicy::needsConversion(LcdImagePolicy::inspect(response.data, written))) {
      albumArtTrace("station JPEG is not LCD-compatible; trying an alternate source");
      noteDownloadStatus("station JPEG needs baseline conversion");
      return false;
    }

    // The socket is closed before any cache enumeration, flash erase or image
    // decoding. Previously cache maintenance used up the network deadline while
    // the response body was still waiting, leading to written=0 failures.
    if (artworkCancelled()) return false;
    if (cacheKey.startsWith(ALBUM_ART_CACHE_PREFIX)) {
      const auto imageInfo = AlbumArtPolicy::inspect(response.data, written);
      albumImageReceived = albumImageReceived || imageInfo.valid();
      // LovyanGFX cannot decode SOF2. Let this response release its buffer
      // before requesting a baseline rendition, without reserving a RAM slot.
      if (imageInfo.progressiveJpeg()) {
        progressiveJpeg = true;
        albumArtTrace("progressive JPEG: %ux%u, SOF=0x%02X, native decode skipped",
                      imageInfo.width, imageInfo.height, imageInfo.jpegSof);
        noteDownloadStatus("progressive JPEG requires baseline conversion");
        return false;
      }
      pngMemoryLow = imageInfo.format == AlbumArtPolicy::Format::Png && pngNeedsJpeg();
      bool unavailable = false;
      const bool ready = prepareAlbumMemory(response.data, written, cacheKey, outPath, unavailable, deadlineMs);
      if (memoryUnavailable) *memoryUnavailable = unavailable;
      return ready; // No filesystem fallback for short-lived album art.
    }
    const unsigned long storageStartedMs = millis();
    // Account for BOTH the compressed image and its LCD pixels in one preflight.
    // This is not an exclusive filesystem reservation; retain one final check
    // after the pair is complete in case another filesystem user wrote data.
    const bool cacheBudgetReserved = fillFrame;
    {
      ArtworkPhaseTrace phase("cache-reserve", fillFrame);
      enforceCacheBudget(written + (cacheBudgetReserved ? LCD_THUMB_BYTES : 0),
                         PlayerState::instance().snapshot().cachedArtworkPath);
    }
    if (artworkCancelled()) return false;
    String tempPath = cachePath(storageKey, ".tmp");
    bool stored = false;
    {
      ArtworkPhaseTrace phase("image-write", fillFrame);
      if (ReadOnlyStorage::exists(LittleFS.mountpoint(), tempPath.c_str())) LittleFS.remove(tempPath);
      File file = LittleFS.open(tempPath, "w");
      if (!file) {
        noteDownloadStatus("temp open failed " + tempPath);
        return false;
      }
      stored = writeBufferYielding(file, response.data, written);
      file.flush();
      file.close();
    }
    // Release the compressed image before allocating the LCD decoder buffers.
    free(response.data);
    response.data = nullptr;
    const bool cancelled = artworkCancelled();
    if (!stored || cancelled) {
      LittleFS.remove(tempPath);
      if (!cancelled) noteDownloadStatus("filesystem write failed");
      return false;
    }
    albumArtTrace("image stored: %u bytes, %lums", static_cast<unsigned>(written),
                  static_cast<unsigned long>(millis() - storageStartedMs));

    String extension;
    {
      ArtworkPhaseTrace phase("image-format", fillFrame);
      extension = detectDownloadedExtension(tempPath);
    }
    if (!extension.length()) {
      if (extractIcoImage(tempPath, storageKey, outPath)) {
        LittleFS.remove(tempPath);
        ensureLcdThumbnail(outPath, fillFrame);
        String compactedPath;
        compactRemoteArtwork(storageKey, outPath, compactedPath, fillFrame);
        outPath = compactedPath;
        enforceCacheBudget(0, outPath);
        noteDownloadStatus(String("cached ico payload ") + outPath);
        return true;
      }
      LittleFS.remove(tempPath);
      noteDownloadStatus(String("unsupported image payload written=") + String(static_cast<unsigned>(written)));
      return false;
    }

    String path = cachePath(storageKey, extension);
    {
      ArtworkPhaseTrace phase("image-commit", fillFrame);
      ArtworkRevision::Publication publication;
      if (ReadOnlyStorage::exists(LittleFS.mountpoint(), path.c_str())) {
        LittleFS.remove(path);
      }
      if (!LittleFS.rename(tempPath, path)) {
        LittleFS.remove(tempPath);
        noteDownloadStatus(String("rename failed ") + path);
        return false;
      }
    }

    outPath = path;
    const bool thumbnailReady = ensureLcdThumbnailPrepared(path, fillFrame, cacheBudgetReserved);
    if (thumbnailReady) {
      ArtworkPhaseTrace phase("image-compact", fillFrame);
      compactRemoteArtwork(storageKey, path, outPath, fillFrame);
    } else if (fillFrame) {
      albumArtTrace("image downloaded but LCD cover thumbnail failed: %s", path.c_str());
      removeCachedArtworkFamily(path);
      outPath = "";
      noteDownloadStatus("unsupported LCD cover image");
      return false;
    }
    {
      ArtworkPhaseTrace phase("cache-final", fillFrame);
      enforceCacheBudget(0, outPath);
    }
    noteDownloadStatus(String("cached ") + outPath);
    return true;
  };

  auto attemptJpegRendition = [&](const String& jpegUrl) -> bool {
    // Only URLs generated by the public-image whitelist reach this helper.
    // wsrv serves the same baseline JPEG over HTTP; keep HTTPS as fallback.
    const String publicJpegUrl = "http://" + jpegUrl.substring(8);
    const uint32_t publicDeadlineMs = millis() + boundedTimeoutMs(3500, deadlineMs);
    albumArtTrace("public JPEG conversion: HTTP host=wsrv.nl");
    if (attemptDownload(publicJpegUrl, publicDeadlineMs)) return true;
    if (progressiveJpeg || artworkCancelled() || (memoryUnavailable && *memoryUnavailable) ||
        deadlineReached(deadlineMs) || !allowSecureFallback) return false;
    return attemptDownload(jpegUrl);
  };

  auto attemptAlbumImage = [&](const String& fetchUrl) -> bool {
    if (!albumImage) return attemptDownload(fetchUrl);
    const String jpegUrl = albumJpegRenditionUrl(fetchUrl);
    bool jpegTried = false;
    String extension = fetchUrl;
    extension.toLowerCase();
    // Avoid downloading a large known PNG just to reject it at the RAM gate.
    if (jpegUrl.length() && extension.endsWith(".png") && pngNeedsJpeg()) {
      jpegTried = true;
      albumArtTrace("PNG cover needs more internal RAM; trying JPEG rendition");
      if (attemptJpegRendition(jpegUrl)) return true;
      if (artworkCancelled() || (memoryUnavailable && *memoryUnavailable) || deadlineReached(deadlineMs)) return false;
    }
    if (attemptDownload(fetchUrl)) return true;
    // The payload decides. Conversions never recurse, and ordinary JPEGs
    // and PNGs keep their original direct path.
    if ((pngMemoryLow || progressiveJpeg) && !jpegTried && jpegUrl.length() &&
        !artworkCancelled() && !(memoryUnavailable && *memoryUnavailable) && !deadlineReached(deadlineMs)) {
      if (pngMemoryLow) albumArtTrace("received PNG exceeds RAM headroom; trying JPEG rendition");
      return attemptJpegRendition(jpegUrl);
    }
    return false;
  };

  // Album/embedded art never enters this branch. Keep the established download,
  // decode and publication path, including the original URL as cache identity.
  const String smallerStationLogo = cacheKey.length() ? String() : preferredStationLogoUrl(url);
  if (smallerStationLogo.length()) {
    albumArtTrace("trying smaller station logo: %s", smallerStationLogo.c_str());
    if (attemptDownload(smallerStationLogo)) return true;
    if (artworkCancelled() || (memoryUnavailable && *memoryUnavailable) || deadlineReached(deadlineMs)) return false;
    albumArtTrace("preferred station logo unavailable; trying compatible alternatives");
  }

  const String resizedStationLogo = cacheKey.length() ? String() : resizedStationLogoUrl(url);
  if (resizedStationLogo.length() && resizedStationLogo != smallerStationLogo) {
    albumArtTrace("trying baseline station logo: %s", resizedStationLogo.c_str());
    if (attemptDownload(resizedStationLogo)) return true;
    if (artworkCancelled() || (memoryUnavailable && *memoryUnavailable) || deadlineReached(deadlineMs)) return false;
  }

  String smallerImageUrl = cacheKey.length() ? imgurThumbnailFallbackUrl(url) : String();
  if (smallerImageUrl.length() && smallerImageUrl != url) {
    albumArtTrace("trying smaller Imgur image first");
    if (attemptAlbumImage(ArtworkHttp::publicImageUrl(smallerImageUrl))) return true;
    if (artworkCancelled() || (memoryUnavailable && *memoryUnavailable) || deadlineReached(deadlineMs)) return false;
  }

  if (ArtworkHttp::host(url) == "coverartarchive.org") {
    ArtworkHttp::Options options;
    options.deadlineMs = deadlineMs;
    options.allowHttps = allowSecureFallback;
    options.cancelled = [&]() { return idlePrewarmCancellationRequested() || !albumSearchStillCurrent(); };
    const std::vector<String> servers = resolveCoverArchiveServers(url, options);
    for (const String& server : servers) {
      if (attemptAlbumImage(server)) return true;
      if (artworkCancelled() || (memoryUnavailable && *memoryUnavailable) || deadlineReached(deadlineMs)) return false;
    }
    if (servers.empty()) noteDownloadStatus("CAA cover not available");
    return false;
  }

  const String publicUrl = ArtworkHttp::publicImageUrl(url);
  if (publicUrl != url) {
    albumArtTrace("public image transport: HTTP host=%s", ArtworkHttp::host(publicUrl).c_str());
    if (attemptAlbumImage(publicUrl)) return true;
    if (artworkCancelled() || (memoryUnavailable && *memoryUnavailable) || deadlineReached(deadlineMs) || !allowSecureFallback) return false;
    // A received image that failed RAM/decode is not a transport failure.
    if (albumImageReceived) return false;
    albumArtTrace("HTTP image unavailable, trying advertised HTTPS URL");
  }
  return attemptAlbumImage(url);
}
