// The prebuilt ESP32-S3 lwIP fixes TCP_WND at 5760 bytes and disables
// ESP_PER_SOC_TCP_WND. A ~200 ms path then tops out near 28 KiB/s. A
// 48 kHz FLAC stream needs ~120 KiB/s plus headroom for HTTP round trips.
// Only the selected audio socket may advertise the larger receive window.
#include "audio_network_control.h"
#include <lwip/priv/tcp_priv.h>
#include <lwip/sys.h>

namespace {
constexpr uint32_t targetWindow = 32 * TCP_MSS;
constexpr int queueSize = 36;
static_assert(targetWindow < 65535 && TCP_WND < targetWindow, "Review window for new lwIP configuration");
std::atomic<uint32_t> audioPorts{0};
std::atomic<TaskHandle_t> hlsOwner{nullptr};
constexpr uint32_t ports(uint16_t local, uint16_t remote) {
  return uint32_t(local) << 16 | remote;
}
}

void SimpleRadioAudio::setHlsOwner(bool enabled) {
  hlsOwner.store(enabled ? xTaskGetCurrentTaskHandle() : nullptr);
}

void SimpleRadioAudio::selectFlacSocket(uint16_t local, uint16_t remote) {
  audioPorts.store(ports(local, remote));
}

// Reserve pointers, not packet payloads. The socket exists before the playlist
// identifies FLAC. Do not change any unrelated task's mailboxes.
extern "C" err_t __real_sys_mbox_new(sys_mbox_t*, int);
extern "C" err_t __wrap_sys_mbox_new(sys_mbox_t* box, int size) {
  const TaskHandle_t owner = hlsOwner.load();
  if (owner && size == DEFAULT_TCP_RECVMBOX_SIZE && size < queueSize &&
      owner == xTaskGetCurrentTaskHandle()) size = queueSize;
  return __real_sys_mbox_new(box, size);
}

extern "C" void __real_tcp_recved(tcp_pcb*, u16_t);
extern "C" void __wrap_tcp_recved(tcp_pcb* pcb, u16_t len) {
  // Runs with lwIP's core lock. No retained PCB pointer, allocation or I/O
  // outside lwIP. Credit only bytes actually consumed after the initial grant.
  static uint32_t granted = 0;
  const uint32_t active = audioPorts.load();
  if (!active || !pcb || active != ports(pcb->local_port, pcb->remote_port) ||
      pcb->state != ESTABLISHED) {
    if (!active) granted = 0;
    __real_tcp_recved(pcb, len);
    return;
  }
  const uint32_t extra = granted == active ? 0 : targetWindow - TCP_WND;
  granted = active;
  const uint32_t available = uint32_t(pcb->rcv_wnd) + extra + len;
  pcb->rcv_wnd = available < targetWindow ? available : targetWindow;
  if (tcp_update_rcv_ann_wnd(pcb) >= TCP_WND_UPDATE_THRESHOLD) {
    tcp_ack_now(pcb);
    tcp_output(pcb);
  }
}
