#pragma once
#include <stdint.h>

namespace DiscoveryReply {
struct Counts {
  uint32_t groupQuestions;
  uint32_t fastAnswers;
};
Counts counts(bool ipv6);
}
