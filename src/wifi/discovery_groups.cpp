#include "discovery_groups.h"
#include <WiFi.h>
#include <atomic>
#include <esp_netif.h>
#include <mdns.h>
#include <lwip/igmp.h>
#include <lwip/mld6.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>

namespace DiscoveryGroups {
namespace {
constexpr uint32_t StartupMs = 3000, ReportMs = 45000, RetryMs = 5000;
uint32_t last = 0, interval = StartupMs;
std::atomic<uint32_t> reportCount{0};
std::atomic<uint8_t> joined{0};

// One mailbox for the TCP/IP task. No waiting in the audio loop, and no
// borrowed netif pointer surviving a disconnect. Only the main loop starts
// jobs and consumes their results. Reset discards a previous link's result.
std::atomic<bool> pending{false};
bool awaiting = false;
struct Check {
  uint8_t index;
  uint32_t address;
  uint8_t groups;
  bool valid;
} check{};

void report(void*) {
  netif* station = netif_get_by_index(check.index);
  if (station && netif_is_up(station) && netif_is_link_up(station) &&
      ip4_addr_get_u32(netif_ip4_addr(station)) == check.address) {
    check.valid = true;
    // Let lwIP schedule fresh listener reports for the station. Repeated
    // joins would leak membership references and leave stale groups behind.
#if LWIP_IGMP
    ip4_addr_t v4;
    IP4_ADDR(&v4, 224, 0, 0, 251);
    if (igmp_lookfor_group(station, &v4)) {
      check.groups |= IPv4;
      igmp_report_groups(station);
    }
#endif
#if LWIP_IPV6_MLD
    ip6_addr_t v6{};
    IP6_ADDR(&v6, PP_HTONL(0xff020000), 0, 0, PP_HTONL(0xfb));
    ip6_addr_assign_zone(&v6, IP6_MULTICAST, station);
    if (mld6_lookfor_group(station, &v6)) {
      check.groups |= IPv6;
      mld6_report_groups(station);
    }
#endif
  }
  pending.store(false, std::memory_order_release);
}
}  // namespace

void reset(uint32_t now) {
  awaiting = false;
  joined = 0;
  last = now;
  interval = StartupMs;
}

void poll(uint32_t now) {
  if (!awaiting && now - last < interval) return;
  if (pending.load(std::memory_order_acquire)) return;
  auto* station = WiFi.STA.netif();
  const int index = station ? esp_netif_get_netif_impl_index(station) : 0;
  const uint32_t address = uint32_t(WiFi.localIP());
  last = now;
  interval = RetryMs;
  if (awaiting) {
    awaiting = false;
    if (!check.valid || index != check.index || address != check.address) return;
    joined = check.groups;
    if (check.groups) ++reportCount;
    // An address can become usable while the responder is starting. Ask
    // ESP-mDNS to enable only the family missing its own membership.
    unsigned missing = 0;
#if LWIP_IGMP
    if (!(check.groups & IPv4)) missing |= MDNS_EVENT_ENABLE_IP4;
#endif
#if LWIP_IPV6_MLD
    if (!(check.groups & IPv6) && WiFi.STA.hasLinkLocalIPv6()) missing |= MDNS_EVENT_ENABLE_IP6;
#endif
    if (missing) mdns_netif_action(station, static_cast<mdns_event_actions_t>(missing));
    interval = ReportMs;
    return;
  }
  if (!address || index <= 0 || index > UINT8_MAX) return;
  check = {static_cast<uint8_t>(index), address, 0, false};
  pending = true;
  if (tcpip_try_callback(report, nullptr) == ERR_OK) awaiting = true;
  else pending = false;
}

uint8_t membership() { return joined.load(); }
uint32_t reports() { return reportCount.load(); }
}  // namespace DiscoveryGroups
