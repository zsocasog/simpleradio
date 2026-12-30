#include "discovery_link.h"
#include <WiFi.h>
#include <atomic>

#if CONFIG_LWIP_IPV6
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/nd6.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/prot/icmp6.h>

// Only touched on the TCP/IP thread. The policy belongs to the station
// interface for its lifetime, even while the mDNS responder is restarting.
static netif* localOnly = nullptr;
static std::atomic<uint32_t> ignored{0};

// The radio uses IPv6 only on the local link. Disabling SLAAC alone still
// allows router advertisements to replace DHCP DNS via RDNSS. At this
// boundary lwIP has already decoded IPv6 headers and verified ICMPv6.
extern "C" void __real_nd6_input(pbuf*, netif*);
extern "C" void __wrap_nd6_input(pbuf* packet, netif* input) {
  if (localOnly && input == localOnly && pbuf_get_at(packet, 0) == ICMP6_TYPE_RA) {
    ignored.fetch_add(1, std::memory_order_relaxed);
    pbuf_free(packet);
    return;
  }
  // Neighbour discovery, address conflict detection and other interfaces
  // retain native handling. IPv4 traffic never traverses this function.
  __real_nd6_input(packet, input);
}

static esp_err_t selectStation(void* context) {
  auto* station = static_cast<netif*>(esp_netif_get_netif_impl(static_cast<esp_netif_t*>(context)));
  if (!station || !netif_is_up(station)) return ESP_FAIL;
  localOnly = station;
#if LWIP_IPV6_AUTOCONFIG
  netif_set_ip6_autoconfig_enabled(station, 0);
#endif
  return ESP_OK;
}

void DiscoveryLink::prepare() {
  auto* station = WiFi.STA.netif();
  if (!station || WiFi.STA.hasGlobalIPv6()) return;
  // Fail closed to the existing IPv4 service if the adapter isn't linked
  // or the station is no longer up. Install the policy before enabling IPv6.
  auto* volatile linkedInput = nd6_input;
  if (linkedInput != __wrap_nd6_input || esp_netif_tcpip_exec(selectStation, station) != ESP_OK) return;
  if (!WiFi.STA.hasLinkLocalIPv6()) esp_netif_create_ip6_linklocal(station);
}

uint32_t DiscoveryLink::ignoredAdvertisements() { return ignored.load(std::memory_order_relaxed); }
#else
void DiscoveryLink::prepare() {}
uint32_t DiscoveryLink::ignoredAdvertisements() { return 0; }
#endif
