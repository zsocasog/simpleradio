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

// Unlike the shared-version rule, this proof needs the same full track and
// single title. Stores spell apostrophes differently, even within a release.
constexpr bool sameTitle(string_view left, string_view right) {
  auto take = [](string_view& text) {
    if (text.substr(0, 3) == "\xe2\x80\x99" || text.substr(0, 3) == "\xe2\x80\x98") {
      text.remove_prefix(3);
      return '\'';
    }
    const char c = ArtworkReleaseRank::lowerAscii(text.front());
    text.remove_prefix(1);
    return c;
  };
  if (left.empty()) return false;
  while (!left.empty() && !right.empty()) if (take(left) != take(right)) return false;
  return left.empty() && right.empty();
}

constexpr string_view singleTitle(string_view release) {
  release = trim(release);
  if (endsWith(release, " - single")) release.remove_suffix(9);
  return trim(release);
}

// Called only for a safe, optional subtitle match (quality 1). Do not
// combine a possible typo, shortened artist or another version with it.
constexpr bool subtitleEvidence(string_view artist, string_view title, string_view performer,
                                string_view track, string_view release) {
  if (!same(trim(artist), trim(performer)) || track.size() > 384 ||
      !sameTitle(trim(track), singleTitle(release))) return false;
  const auto parts = ArtworkTitleMatch::splitSubtitle(track);
  return parts.valid && !parts.subtitle.empty() && sameTitle(trim(title), parts.main) &&
         !ArtworkTrackParts::versionText(parts.subtitle);
}

constexpr bool confirmsSingle(string_view artist, string_view release, string_view owner,
                              string_view verifiedTitle, string_view type) {
  // iTunes supplies its Single marker in the name. Never infer one from
  // the number of tracks alone, a missing lookup field or an EP.
  return (type.empty() ? endsWith(trim(verifiedTitle), " - single") : same(type, "single")) &&
         same(trim(artist), trim(owner)) && sameTitle(singleTitle(release), singleTitle(verifiedTitle));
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
