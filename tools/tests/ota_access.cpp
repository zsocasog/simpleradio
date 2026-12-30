#include "../../src/storage/ota_access.h"
#include "../../src/storage/ota_progress.h"
#include "../../src/display/ota_motion.h"
#include <cassert>
#include <initializer_list>
#include <thread>

#ifdef NDEBUG
#error The OTA protocol tests require active assertions.
#endif

int main() {
  {
    OtaMotion::Sweep light;
    assert(light.advance(0, 1000) < 0);
    uint32_t previous = 0;
    OtaProgress::FrameTiming frames;
    frames.record(true, 0);
    for (unsigned i = 1; i <= 800; ++i) {
      const unsigned filled = ((i + 7) / 8) * 24 * 256 / 100;
      const unsigned elapsed = i == 426 ? 420 : 34;
      const unsigned step = elapsed == 420 ? 192 : 136;
      const auto pos = light.advance(filled, elapsed);
      assert(pos >= -384 && pos < int(filled + 384));
      assert(unsigned(pos + 384) == (previous + step) % (filled + 768));
      previous = pos + 384;
      frames.record(false, elapsed);
    }
    assert(frames.frames == 801 && frames.maxGapMs == 420 && frames.gapsOver100Ms == 1);
    assert(frames.spanMs == 799 * 34 + 420);
    frames.record(true, 0);
    assert(frames.frames == 1 && !frames.maxGapMs && !frames.spanMs && !frames.gapsOver100Ms);
  }
  {
    using namespace OtaProgress;
    assert(current() == Idle && !holding());
    requestStop();
    assert(holding() && current() == Stopping);
    accepted(1, 2);
    assert(current() == Stopping);
    audioStopped();
    assert(current() == 0);
    accepted(0, 0);
    accepted(9, 8);
    assert(current() == 0);
    for (unsigned size : {3230400U, 0x6E0000U, 1U, 16384U}) {
      requestStop();
      audioStopped();
      for (unsigned offset = 0; offset < size; offset += 1436) {
        accepted(offset, size);
        assert(current() == int32_t((uint64_t(offset) * 100) / size));
      }
      accepted(size, size);
      accepted(0, size);
      assert(current() == 99);
      complete();
      assert(holding() && current() == 100);
    }
    requestStop();
    fail(false);
    audioStopped();  // A late stop cannot bring an aborted upload back.
    assert(!holding() && current() == Failed);
    requestStop();
    dismissError();  // A stale timer must not hide a new transfer.
    assert(holding() && current() == Stopping);
    audioStopped();
    fail(true);
    dismissError();
    assert(holding() && current() == Recovery);
    requestStop();
    audioStopped();
    fail(false);
    dismissError();
    assert(!holding() && current() == Idle);
  }
  using namespace OtaAccess;
  // Recreate the interrupted LCD thumbnail open. An exclusive request
  // cannot observe zero readers until both the worker and loop have left.
  {
    Session mainLoop;
    assert(mainLoop);
    {
      Session worker;
      assert(worker);
      OtaAccess::pause();
      assert(!drained());
      Session display;
      assert(!display);
    }
    assert(!drained());
    resume(); // Timeout. Keep the existing main-loop lease counted.
    OtaAccess::pause();
    assert(!drained());
  }
  assert(drained());
  resume();

  std::atomic<bool> done{false}, exclusive{false};
  std::atomic<unsigned> reads{0};
  auto reader = [&] {
    while (!done.load()) {
      Session access;
      if (!access) { std::this_thread::yield(); continue; }
      assert(!exclusive.load());
      ++reads;
      std::this_thread::yield();
      assert(!exclusive.load());
    }
  };
  std::thread a(reader), b(reader);
  while (reads.load() < 10) std::this_thread::yield();
  for (int i = 0; i < 10000; ++i) {
    OtaAccess::pause();
    while (!drained()) std::this_thread::yield();
    exclusive = true;
    const unsigned before = reads;
    {
      Session rejected;
      assert(!rejected);
      std::this_thread::yield();
      assert(before == reads.load());
    }
    exclusive = false;
    resume();
  }
  done = true;
  a.join();
  b.join();
  OtaAccess::pause();
  assert(drained());
  resume();
}
