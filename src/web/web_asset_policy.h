#pragma once
#include <string_view>

namespace WebAssetPolicy {
using View = std::string_view;
constexpr View trim(View s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

constexpr bool equalsLower(View s, View lower) {
  if (s.size() != lower.size()) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    char ch = s[i];
    if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    if (ch != lower[i]) return false;
  }
  return true;
}

constexpr bool positiveQuality(View parameter) {
  const auto eq = parameter.find('=');
  if (eq == View::npos || !equalsLower(trim(parameter.substr(0, eq)), "q")) return false;
  auto q = trim(parameter.substr(eq + 1));
  if (q.empty() || (q[0] != '0' && q[0] != '1')) return false;
  if (q.size() > 5 || (q.size() > 1 && q[1] != '.')) return false;
  bool positive = q[0] == '1';
  for (size_t i = 2; i < q.size(); ++i) {
    if (q[i] < '0' || q[i] > '9' || (q[0] == '1' && q[i] != '0')) return false;
    positive |= q[i] != '0';
  }
  return positive;
}

// Missing/empty header keeps the plain representation. An explicit gzip
// preference (including q=0) takes precedence over a wildcard.
constexpr bool acceptsGzip(View header) {
  bool wildcard = false;
  while (!header.empty()) {
    const auto comma = header.find(',');
    const auto item = header.substr(0, comma);
    const auto semicolon = item.find(';');
    const auto coding = trim(item.substr(0, semicolon));
    const bool allowed = semicolon == View::npos || positiveQuality(item.substr(semicolon + 1));
    if (equalsLower(coding, "gzip")) return allowed;
    if (coding == "*") wildcard = allowed;
    if (comma == View::npos) break;
    header.remove_prefix(comma + 1);
  }
  return wildcard;
}

// Only top-level JS/CSS have build-time .gz companions. The selected
// language can change on the same /i18n.js URL without a WebUI update.
constexpr bool hasCompanion(View path) {
  return !path.empty() && path.front() == '/' && path.find('/', 1) == View::npos &&
         ((path.size() > 3 && path.substr(path.size() - 3) == ".js") ||
          (path.size() > 4 && path.substr(path.size() - 4) == ".css"));
}

constexpr bool cacheByRevision(View path, View revision) {
  if (revision.size() != 12 || !hasCompanion(path) || path == "/i18n.js") return false;
  for (char c : revision) {
    if ((c < '0' || c > '9') && (c < 'a' || c > 'f')) return false;
  }
  return true;
}
}  // namespace WebAssetPolicy
