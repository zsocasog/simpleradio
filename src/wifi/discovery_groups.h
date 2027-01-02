#pragma once
#include <stdint.h>

namespace DiscoveryGroups {
constexpr uint8_t IPv4 = 1, IPv6 = 2;
void reset(uint32_t now);
void poll(uint32_t now);
uint8_t membership();
uint32_t reports();
}
