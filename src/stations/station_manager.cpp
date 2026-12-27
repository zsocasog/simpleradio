#include "station_manager.h"
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <climits>
#include <vector>
#include <esp_random.h>
#include "../config/logging.h"
#include "../storage/atomic_file.h"
#include "station_import_policy.h"

static SemaphoreHandle_t stationMutex = nullptr;
static SemaphoreHandle_t stationWriteMutex = nullptr;

// Readers only need stationMutex. A network reader must never inherit its
// high priority into a low-priority flash writer via that mutex.
class StationWriteLock {
public:
  StationWriteLock() {
    if (!stationWriteMutex) stationWriteMutex = xSemaphoreCreateMutex();
    locked = stationWriteMutex && xSemaphoreTake(stationWriteMutex, 0) == pdTRUE;
  }
  ~StationWriteLock() { if (locked) xSemaphoreGive(stationWriteMutex); }
  bool ok() const { return locked; }
private:
  bool locked = false;
};

static String cleanLogoValue(const String& value) {
  String cleaned = value;
  cleaned.trim();
  String lowered = cleaned;
  lowered.toLowerCase();
  if (lowered == "null" || lowered == "undefined" || lowered == "none") return "";
  return cleaned;
}

static SemaphoreHandle_t stationLockHandle() {
  if (!stationMutex) {
    stationMutex = xSemaphoreCreateRecursiveMutex();
  }
  return stationMutex;
}

class StationLock {
public:
  explicit StationLock(TickType_t waitTicks = pdMS_TO_TICKS(1000)) {
    SemaphoreHandle_t mutex = stationLockHandle();
    locked = mutex && xSemaphoreTakeRecursive(mutex, waitTicks) == pdTRUE;
  }

  ~StationLock() {
    if (locked) xSemaphoreGiveRecursive(stationLockHandle());
  }

  bool ok() const {
    return locked;
  }

private:
  bool locked = false;
};

StationManager& StationManager::instance() {
  static StationManager sm;
  return sm;
}

bool StationManager::begin() {
  StationWriteLock writeLock;
  if (!writeLock.ok()) return false;
  StationLock lock;
  if (!lock.ok()) return false;

  if (!readJsonWithBackup("/stations.json", _doc)) {
    Serial.println("stations.json parse error");
    return false;
  }

  // A preview from before reboot must not accidentally match the new list's
  // initial counter. Revisions remain opaque, nonzero change notifications.
  _revision = (esp_random() & 0x7fffffffU) + 1U;
  return true;
}

bool StationManager::getStation(int id, Station& out) const {
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull()) return false;

  for (JsonObjectConst s : stations) {
    if (s["id"].as<int>() == id) {
      out.id   = id;
      out.name = s["name"].as<String>();
      out.url  = s["url"].as<String>();
      out.logo = cleanLogoValue(s["logo"].as<String>());
      return true;
    }
  }
  return false;
}

void StationManager::toJson(JsonArray arr, uint32_t* revision) const {
  StationLock lock;
  if (!lock.ok()) return;

  if (revision) *revision = _revision;
  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull()) return;

  size_t index = 0;
  for (JsonObjectConst s : stations) {
    JsonObject o = arr.add<JsonObject>();
    o["number"] = static_cast<int>(index + 1);
    o["id"]   = s["id"].as<int>();
    o["name"] = s["name"].as<String>();
    o["url"] = s["url"].as<String>();
    String logo = cleanLogoValue(s["logo"].as<String>());
    if (logo.length()) {
      o["logo"] = logo;
    }
    ++index;
  }
}

int StationManager::nextId() const {
  StationLock lock;
  if (!lock.ok()) return 0;

  JsonArrayConst stations = _doc["stations"];
  int maxId = -1;

  if (!stations.isNull()) {
    for (JsonObjectConst s : stations) {
      maxId = max(maxId, s["id"].as<int>());
    }
  }

  return maxId + 1;
}

bool StationManager::saveFile() {
  StationLock lock;
  if (!lock.ok()) return false;

  if (!writeJsonAtomic("/stations.json", _doc, true)) {
    Serial.println("failed to write stations.json");
    return false;
  }
  ++_revision;
  return true;
}

bool StationManager::matchesStation(int id, const String& name, const String& url, const String& logo) const {
  Station station;
  return id >= 0 && getStation(id, station) && station.name == name &&
         station.url == url && station.logo == cleanLogoValue(logo);
}

bool StationManager::saveStation(int id, const String& name, const String& url, const String& logo, int& outId) {
  StationWriteLock writeLock;
  if (!writeLock.ok()) return false;
  if (!name.length() || !url.length()) return false;

  JsonDocument next(&jsonAllocator_);
  int savedId = id;
  {
    StationLock lock;
    if (!lock.ok()) return false;
    if (!next.set(_doc)) return false;
    if (savedId < 0) savedId = nextId();
  }

  JsonArray stations = next["stations"].as<JsonArray>();
  if (stations.isNull()) {
    stations = next["stations"].to<JsonArray>();
  }

  JsonObject target;
  for (JsonObject s : stations) {
    if (s["id"].as<int>() == savedId) {
      target = s;
      break;
    }
  }
  if (target.isNull()) target = stations.add<JsonObject>();
  target["id"] = savedId;
  target["name"] = name;
  target["url"] = url;
  target["logo"] = cleanLogoValue(logo);
  if (next.overflowed()) return false;

  // Persist a private snapshot without holding the reader lock. Keep the old
  // list and revision live on I/O failure; publish only a durable full result.
  if (!writeJsonAtomic("/stations.json", next, true)) return false;
  {
    StationLock lock(portMAX_DELAY);
    if (!lock.ok()) return false;
    swap(_doc, next);
    ++_revision;
    outId = savedId;
  }
  return true;
}

StationImportStatus StationManager::importStations(JsonArrayConst incoming, bool replace, uint32_t expectedRevision,
                                                  StationImportResult& result) {
  using namespace StationImportPolicy;
  result = {};
  if (incoming.isNull() || !incoming.size()) return StationImportStatus::Invalid;
  if (incoming.size() > MAX_STATIONS) return StationImportStatus::Limit;
  StationWriteLock writeLock;
  if (!writeLock.ok()) return StationImportStatus::Busy;
  JsonDocument next(&jsonAllocator_);
  JsonArrayConst original;
  int maxId = -1;
  {
    StationLock lock;
    if (!lock.ok()) return StationImportStatus::Busy;
    if (!expectedRevision || expectedRevision != _revision) return StationImportStatus::Conflict;
    if (!next.set(_doc)) return StationImportStatus::Memory;
    original = static_cast<const JsonDocument&>(_doc)["stations"].as<JsonArrayConst>();
    for (JsonObjectConst station : original) maxId = max(maxId, station["id"].as<int>());
  }
  // The writer mutex keeps _doc and its borrowed read-only views stable while
  // readers remain free to use it. No flash work runs under the reader mutex.
  JsonArray destination = replace ? next["stations"].to<JsonArray>() : next["stations"].as<JsonArray>();
  if (destination.isNull()) destination = next["stations"].to<JsonArray>();
  for (JsonVariantConst value : incoming) {
    if (!value.is<JsonObjectConst>() || !value["name"].is<const char*>() || !value["url"].is<const char*>())
      return StationImportStatus::Invalid;
    const JsonString rawName = value["name"].as<JsonString>(), rawUrl = value["url"].as<JsonString>();
    const auto nameView = trim({rawName.c_str(), rawName.size()}), urlView = trim({rawUrl.c_str(), rawUrl.size()});
    if (!validName(nameView) || !validUrl(urlView))
      return StationImportStatus::Invalid;
    const String name(nameView.data(), nameView.size()), url(urlView.data(), urlView.size());
    bool duplicate = false;
    for (JsonObjectConst station : destination) {
      if (sameUrl(station["url"] | "", url.c_str())) { duplicate = true; break; }
    }
    if (duplicate) { ++result.skipped; continue; }
    if (destination.size() >= MAX_STATIONS) return StationImportStatus::Limit;
    JsonObjectConst previous;
    if (replace) for (JsonObjectConst station : original) {
      if (sameUrl(station["url"] | "", url.c_str())) { previous = station; break; }
    }
    int id = -1;
    if (!previous.isNull()) id = previous["id"].as<int>();
    else {
      if (maxId == INT_MAX) return StationImportStatus::Limit;
      id = ++maxId;
    }
    JsonObject added = destination.add<JsonObject>();
    added["id"] = id; added["name"] = name; added["url"] = url;
    added["logo"] = previous.isNull() ? "" : previous["logo"] | "";
    ++result.added;
    if (next.overflowed()) return StationImportStatus::Memory;
  }
  result.total = destination.size();
  if (!replace && !result.added) { result.revision = expectedRevision; return StationImportStatus::Ok; }
  if (!writeJsonAtomic("/stations.json", next, true)) return StationImportStatus::WriteFailed;
  {
    StationLock lock(portMAX_DELAY);
    if (!lock.ok()) return StationImportStatus::Busy;
    swap(_doc, next);
    result.revision = ++_revision;
  }
  return StationImportStatus::Ok;
}

bool StationManager::deleteStation(int id) {
  StationWriteLock writeLock;
  if (!writeLock.ok()) return false;
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArray stations = _doc["stations"].as<JsonArray>();
  if (stations.isNull()) return false;

  for (size_t i = 0; i < stations.size(); ++i) {
    if (stations[i]["id"].as<int>() == id) {
      stations.remove(i);
      return saveFile();
    }
  }

  return false;
}

bool StationManager::moveStation(int id, int direction) {
  StationWriteLock writeLock;
  if (!writeLock.ok()) return false;
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArray stations = _doc["stations"].as<JsonArray>();
  if (stations.isNull() || stations.size() < 2 || direction == 0) return false;

  int from = -1;
  for (size_t i = 0; i < stations.size(); ++i) {
    if (stations[i]["id"].as<int>() == id) {
      from = static_cast<int>(i);
      break;
    }
  }

  if (from < 0) return false;

  int to = from + (direction < 0 ? -1 : 1);
  if (to < 0 || to >= static_cast<int>(stations.size())) return false;

  JsonObject a = stations[from];
  JsonObject b = stations[to];

  int aId = a["id"].as<int>();
  String aName = a["name"].as<String>();
  String aUrl = a["url"].as<String>();
  String aLogo = a["logo"].as<String>();

  a["id"] = b["id"].as<int>();
  a["name"] = b["name"].as<String>();
  a["url"] = b["url"].as<String>();
  a["logo"] = b["logo"].as<String>();

  b["id"] = aId;
  b["name"] = aName;
  b["url"] = aUrl;
  b["logo"] = aLogo;

  return saveFile();
}

static bool parseStationOrder(const String& orderCsv, std::vector<int>& ids) {
  ids.clear();

  int start = 0;
  while (start <= static_cast<int>(orderCsv.length())) {
    int comma = orderCsv.indexOf(',', start);
    String token = comma >= 0 ? orderCsv.substring(start, comma) : orderCsv.substring(start);
    token.trim();

    if (!token.length()) return false;
    char* end = nullptr;
    long value = strtol(token.c_str(), &end, 10);
    if (!end || *end != '\0' || value < 0 || value > INT_MAX) return false;

    ids.push_back(static_cast<int>(value));
    if (comma < 0) break;
    start = comma + 1;
  }

  return !ids.empty();
}

bool StationManager::reorderStations(const String& orderCsv) {
  StationWriteLock writeLock;
  if (!writeLock.ok()) return false;
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull() || stations.size() < 2) return false;

  std::vector<int> ids;
  if (!parseStationOrder(orderCsv, ids) || ids.size() != stations.size()) return false;

  bool changed = false;
  std::vector<Station> ordered;
  ordered.reserve(ids.size());

  for (size_t targetIndex = 0; targetIndex < ids.size(); ++targetIndex) {
    int id = ids[targetIndex];

    for (size_t i = 0; i < targetIndex; ++i) {
      if (ids[i] == id) return false;
    }

    bool found = false;
    for (size_t currentIndex = 0; currentIndex < stations.size(); ++currentIndex) {
      JsonObjectConst s = stations[currentIndex];
      if (s["id"].as<int>() != id) continue;

      Station station;
      station.id = id;
      station.name = s["name"].as<String>();
      station.url = s["url"].as<String>();
      station.logo = cleanLogoValue(s["logo"].as<String>());
      ordered.push_back(station);
      changed = changed || currentIndex != targetIndex;
      found = true;
      break;
    }

    if (!found) return false;
  }

  if (!changed) return true;

  _doc.clear();
  JsonArray nextStations = _doc["stations"].to<JsonArray>();
  for (const Station& station : ordered) {
    JsonObject s = nextStations.add<JsonObject>();
    s["id"] = station.id;
    s["name"] = station.name;
    s["url"] = station.url;
    s["logo"] = cleanLogoValue(station.logo);
  }

  return saveFile();
}

// ArduinoJson arrays are linked. Map a stable station ID to its position in one pass.
static int stationIndexById(JsonArrayConst stations, int id) {
  int index = 0;
  for (JsonObjectConst station : stations) {
    if (station["id"].as<int>() == id) return index;
    ++index;
  }
  return -1;
}

bool StationManager::stationIdRelative(int currentId, int offset, int& outId) const {
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull() || stations.size() == 0) return false;

  const int currentIndex = stationIndexById(stations, currentId);
  int nextIndex = (currentIndex < 0 ? 0 : currentIndex) + offset;
  while (nextIndex < 0) nextIndex += stations.size();
  nextIndex = nextIndex % stations.size();

  outId = stations[nextIndex]["id"].as<int>();
  return true;
}

bool StationManager::stationIdAtIndex(size_t index, int& outId) const {
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull() || index >= stations.size()) return false;

  outId = stations[index]["id"].as<int>();
  return true;
}

bool StationManager::stationAtIndex(size_t index, Station& out) const {
  StationLock lock;
  if (!lock.ok()) return false;

  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull() || index >= stations.size()) return false;

  JsonObjectConst s = stations[index];
  out.id = s["id"].as<int>();
  out.name = s["name"].as<String>();
  out.url = s["url"].as<String>();
  out.logo = cleanLogoValue(s["logo"].as<String>());
  return true;
}

int StationManager::indexOfStation(int id) const {
  StationLock lock;
  if (!lock.ok()) return -1;

  JsonArrayConst stations = _doc["stations"];
  if (stations.isNull()) return -1;

  return stationIndexById(stations, id);
}

size_t StationManager::count() const {
  StationLock lock;
  if (!lock.ok()) return 0;

  JsonArrayConst stations = _doc["stations"];
  return stations.isNull() ? 0 : stations.size();
}

uint32_t StationManager::revision() const {
  StationLock lock;
  if (!lock.ok()) return 0;
  return _revision;
}
