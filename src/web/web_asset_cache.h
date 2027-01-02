#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Only build-stamped gzip assets from the static route table enter this cache.
// One writer (main) appends immutable entries. AsyncTCP can send a borrowed
// span even after a filesystem update starts, so never overwrite or recycle
// entries within a boot. A miss always uses the normal queued file reader.
class WebAssetCache {
public:
  static constexpr size_t Capacity = 112 * 1024;
  static constexpr size_t Slots = 12;

  struct Entry {
    const char* path; // Static route literal, never a request parameter.
    const uint8_t* bytes;
    size_t size;
    char tag[32];
  };

  const Entry* find(const char* path) const {
    const size_t count = published_.load(std::memory_order_acquire);
    for (size_t i = 0; i < count; ++i) {
      if (std::strcmp(entries_[i].path, path) == 0) return &entries_[i];
    }
    return nullptr;
  }

  void remember(const char* path, const uint8_t* bytes, size_t size, const char* tag) {
    const size_t index = published_.load(std::memory_order_relaxed);
    if (index >= Slots || !size || size > Capacity - used_ || find(path)) return;
    Entry& entry = entries_[index];
    if (!tag || !*tag || std::strlen(tag) >= sizeof(entry.tag)) return;
    entry.path = path;
    entry.bytes = storage_ + used_;
    entry.size = size;
    std::strcpy(entry.tag, tag);
    std::memcpy(storage_ + used_, bytes, size);
    used_ += size;
    published_.store(index + 1, std::memory_order_release);
  }

private:
  std::atomic<size_t> published_{0};
  size_t used_ = 0;
  Entry entries_[Slots];
  uint8_t storage_[Capacity];
};
