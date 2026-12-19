#pragma once

#include "artwork_release_rank.h"
#include "artwork_track_parts.h"

// Evidence for a cover shared by versions of a song. Never identify a
// specific recording from this rule or strip a subtitle from the request.
namespace ArtworkSharedSingle {
using std::string_view;
using ArtworkReleaseRank::endsWith;
using ArtworkTitleMatch::trim;

constexpr bool same(string_view a, string_view b) {
  return !a.empty() && a.size() == b.size() && endsWith(a, b);
}

constexpr bool releaseMatches(string_view artist, string_view title, string_view owner, string_view release) {
  release = trim(release);
  if (endsWith(release, " - ep")) release.remove_suffix(5);
  else if (endsWith(release, " - single")) release.remove_suffix(9);
  return same(trim(artist), trim(owner)) && same(trim(title), trim(release));
}

constexpr string_view variant(string_view title, string_view track) {
  title = trim(title);
  track = trim(track);
  if (title.empty() || title.size() > 384 || track.size() > 384 || track.size() <= title.size() ||
      !same(title, track.substr(0, title.size())) || track[title.size()] != ' ' ||
      ArtworkTrackParts::versionText(title) || !ArtworkTitleMatch::splitSubtitle(title).valid) return {};
  const auto group = trim(track.substr(title.size()));
  if (group.size() < 3 || (group.front() != '(' && group.front() != '[') ||
      ArtworkTrackParts::closingGroup(group, 0) != group.size() - 1) return {};
  const auto label = trim(group.substr(1, group.size() - 2));
  if (label.find_first_of("()[]") != string_view::npos) return {};
  const size_t suffix = endsWith(label, " mix") ? 4 : endsWith(label, " edit") ? 5 : 0;
  if (!suffix || label.size() <= suffix) return {};
  const auto name = label.substr(0, label.size() - suffix);
  if (ArtworkTrackParts::versionText(name)) return {};
  for (auto credit : {"ft", "feat", "featuring", "with"}) {
    if (ArtworkReleaseRank::containsWord(name, credit)) return {};
  }
  return label;
}

// Views borrow the current search document only until collection verification.
struct Evidence {
  struct Row { uint64_t id; string_view label; };
  Row rows[16]; // At most the existing iTunes search limit.
  size_t count = 0;

  constexpr bool observe(uint64_t id, string_view label) {
    if (!id || label.empty()) return false;
    for (size_t i = 0; i < count; ++i) {
      if (rows[i].id == id) return !same(rows[i].label, label);
    }
    if (count < 16) rows[count++] = {id, label};
    return false;
  }
};
}
