#include "discovery_reply.h"

#if defined(SIMPLE_RADIO_MDNS_1151)
#include <atomic>
#include <cstddef>
#include <cstring>
#include <strings.h>
#include <mdns.h>
#include <esp_timer.h>

// ABI subset adapted from components/mdns/private_include/mdns_private.h
// (mdns-v1.15.1), SPDX-FileCopyrightText: 2015-2026 Espressif Systems
// (Shanghai) CO LTD, SPDX-License-Identifier: Apache-2.0.
// configure_wifi_tx.py checks the component hash before enabling either hook.
namespace {
struct Question {
  Question* next;
  uint16_t type;
  bool sub, unicast;
  char *host, *service, *proto, *domain;
};
struct Packet {
  size_t interface;
  mdns_ip_protocol_t protocol;
  esp_ip_addr_t source;
  uint16_t port;
  uint8_t multicast, authoritative, probe, discovery, distributed;
  Question* questions;
  void* records;
  uint16_t id;
};
#if defined(ESP_PLATFORM)
static_assert(sizeof(Question) == 24 && offsetof(Question, host) == 8);
static_assert(sizeof(Packet) == 52 && offsetof(Packet, questions) == 40);
#endif

struct Family {
  std::atomic<uint32_t> groupQuestions{0}, fastAnswers{0};
  // ESP-mDNS serializes reply creation and UDP writes under its service lock.
  uint32_t writes = 0;
  size_t lastInterface = 0;
  int64_t lastGroupUs = 0;
  char lastName[32]{};
};
Family v4, v6;

bool addressOnly(const Packet& p, const char* name) {
  if (!name || !*name || strlen(name) >= sizeof(v4.lastName) || !p.questions ||
      p.probe || p.authoritative || p.discovery || p.distributed || p.records ||
      (p.protocol != MDNS_IP_PROTOCOL_V4 && p.protocol != MDNS_IP_PROTOCOL_V6)) return false;
  for (const Question* q = p.questions; q; q = q->next) {
    if ((q->type != MDNS_TYPE_A && q->type != MDNS_TYPE_AAAA) ||
        q->sub || q->service || q->proto || !q->host || strcasecmp(q->host, name) ||
        !q->domain || strcasecmp(q->domain, "local") ||
        q->unicast != p.questions->unicast) return false;
  }
  return true;
}
}  // namespace

extern "C" const char* mdns_priv_get_global_hostname();
extern "C" void __real_mdns_priv_create_answer_from_parsed_packet(Packet*);
extern "C" size_t __real_mdns_priv_if_write(size_t, mdns_ip_protocol_t, const esp_ip_addr_t*,
                                             uint16_t, uint8_t*, size_t);

extern "C" size_t __wrap_mdns_priv_if_write(size_t iface, mdns_ip_protocol_t protocol,
                                             const esp_ip_addr_t* ip, uint16_t port,
                                             uint8_t* data, size_t length) {
  const size_t sent = __real_mdns_priv_if_write(iface, protocol, ip, port, data, length);
  if (sent && sent == length) ++(protocol == MDNS_IP_PROTOCOL_V6 ? v6 : v4).writes;
  return sent;
}

extern "C" void __wrap_mdns_priv_create_answer_from_parsed_packet(Packet* parsed) {
  const char* name = mdns_priv_get_global_hostname();
  if (!addressOnly(*parsed, name)) {
    __real_mdns_priv_create_answer_from_parsed_packet(parsed);
    return;
  }
  Family& family = parsed->protocol == MDNS_IP_PROTOCOL_V6 ? v6 : v4;
  if (parsed->multicast) ++family.groupQuestions;
  // The native sender includes both addresses in each answer. Limit identical
  // group replies to one per second (RFC 6762 section 6). QU and one-shot
  // queries always get their own response, even within this interval.
  const bool groupReply = parsed->port == 5353 && !parsed->questions->unicast;
  if (groupReply && family.lastInterface == parsed->interface &&
      !strcasecmp(name, family.lastName) && esp_timer_get_time() - family.lastGroupUs < 1000000) return;

  // mdns_receive.c has already checked ownership, probing and known answers.
  // At this final stage mdns_send.c uses "probe" only to choose synchronous
  // dispatch. Keep its A/AAAA serializer, ownership transfer and destination.
  Packet immediate = *parsed;
  immediate.probe = 1;
  const uint32_t before = family.writes;
  __real_mdns_priv_create_answer_from_parsed_packet(&immediate);
  if (family.writes == before) return;  // A failed send must not silence retries.
  ++family.fastAnswers;
  if (groupReply) {
    family.lastInterface = parsed->interface;
    family.lastGroupUs = esp_timer_get_time();
    strcpy(family.lastName, name);  // length checked by addressOnly
  }
}

DiscoveryReply::Counts DiscoveryReply::counts(bool ipv6) {
  const Family& family = ipv6 ? v6 : v4;
  return {family.groupQuestions.load(), family.fastAnswers.load()};
}
#else
DiscoveryReply::Counts DiscoveryReply::counts(bool) { return {}; }
#endif
