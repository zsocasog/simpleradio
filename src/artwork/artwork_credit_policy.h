#pragma once

#include <stddef.h>
#include <string_view>
#include "artwork_title_match.h"

// A bounded, per-recording fallback. Inputs are already accent/case normalized.
// No inferred initials, learned global aliases, heap allocation or network work.
namespace ArtworkCreditPolicy {
using std::string_view;
constexpr size_t MAX_CREDITS = 12;
constexpr size_t MAX_CREDIT_BYTES = 384;

// Compare the entire credit, never split a compact band name into people.
// One letter-to-letter '+' may spell '&' if there is another complete word
// to disambiguate it. Bare initials (R+R), leading signs (+44), digits and
// repeated punctuation are not evidence of a collaboration.
constexpr bool creditLetter(char c) { return c >= 'a' && c <= 'z'; }
constexpr bool compactPlusMatch(string_view left, string_view right) {
  if (left.size() != right.size() || left.size() > MAX_CREDIT_BYTES) return false;
  bool changed = false, hasWord = false;
  for (size_t i = 0; i < left.size(); ++i) {
    if (i && creditLetter(left[i - 1]) && creditLetter(left[i])) hasWord = true;
    if (left[i] == right[i]) continue;
    if (changed || !i || i + 1 == left.size() ||
        !creditLetter(left[i - 1]) || !creditLetter(left[i + 1])) return false;
    if (!((left[i] == '+' && right[i] == '&') || (left[i] == '&' && right[i] == '+'))) return false;
    changed = true;
  }
  return changed && hasWord;
}

struct Credits {
  string_view names[MAX_CREDITS] = {};
  size_t size = 0;
  bool valid = true;

  constexpr void add(string_view name) {
    name = ArtworkTitleMatch::trim(name);
    if (name.empty()) return;
    for (size_t i = 0; i < size; ++i) if (names[i] == name) return;
    if (size == MAX_CREDITS) { valid = false; return; }
    names[size++] = name;
  }
};

constexpr Credits split(string_view text) {
  Credits result;
  if (text.size() > MAX_CREDIT_BYTES) { result.valid = false; return result; }
  size_t start = 0;
  for (size_t i = 0; i < text.size();) {
    size_t separator = 0;
    if (text[i] == '&' || text[i] == ',') separator = 1;
    else for (const auto token : {string_view(" feat "), string_view(" ft "),
              string_view(" featuring "), string_view(" with "), string_view(" vs "),
              string_view(" versus "), string_view(" and ")}) {
      if (text.substr(i, token.size()) == token) { separator = token.size(); break; }
    }
    if (!separator) { ++i; continue; }
    result.add(text.substr(start, i - start));
    i += separator;
    start = i;
  }
  result.add(text.substr(start));
  return result;
}

enum class Reason { Match, Bounds, Primary, Guest, ExtraPrimary, ShortNameEvidence, DifferentLead };
struct Verdict {
  Reason reason = Reason::Primary;
  bool shortened = false;
  bool swapped = false;
  constexpr bool matched() const { return reason == Reason::Match; }
};

constexpr const char* label(Reason reason) {
  switch (reason) {
    case Reason::Match: return "recording credits verified";
    case Reason::Bounds: return "credit list too long";
    case Reason::Primary: return "requested main artist missing";
    case Reason::Guest: return "requested guest missing";
    case Reason::ExtraPrimary: return "different main artist credit";
    case Reason::ShortNameEvidence: return "short artist name lacks independent credit evidence";
    case Reason::DifferentLead: return "different lead artist without identical recording credits";
  }
  return "artist mismatch";
}

// A shortened name is only a RECORDING candidate, never proof of artist identity.
// It needs both another exact main artist AND an exact requested guest below.
constexpr bool shortenedName(string_view left, string_view right) {
  if (left.size() > right.size()) { const auto temp = left; left = right; right = temp; }
  if (left.size() < 5 || left.find(' ') != string_view::npos || left == right) return false;
  for (char c : left) if (c < 'a' || c > 'z') return false;
  if (ArtworkTitleMatch::protectedSubtitle(left) || ArtworkTitleMatch::protectedSubtitle(right)) return false;
  size_t words = 1;
  for (char c : right) if (c == ' ') ++words;
  if (words < 2 || words > 3) return false;
  const auto at = right.find(left);
  if (at == string_view::npos || (at && right[at - 1] != ' ') ||
      (at + left.size() < right.size() && right[at + left.size()] != ' ')) return false;
  // Never abbreviate repeated band names or a generic definite article.
  return right.substr(0, 4) != "the " &&
         !(right.size() == left.size() * 2 + 1 && right.substr(0, left.size()) == left &&
           right.substr(left.size() + 1) == left);
}

// Only after checking the title and version. Require a reciprocal swap of
// two single leads plus an independent common guest. Compare normalized
// names directly, never aliases, partial matches or shortened names.
constexpr bool swappedLeads(const Credits& foundMain, const Credits& foundGuests,
                            const Credits& wantedMain, const Credits& wantedGuests) {
  if (foundMain.size != 1 || wantedMain.size != 1 || foundGuests.size < 2 ||
      foundGuests.size != wantedGuests.size) return false;
  const auto found = foundMain.names[0], wanted = wantedMain.names[0];
  if (found == wanted) return false;
  auto contains = [&](const Credits& list, string_view name) {
    for (size_t i = 0; i < list.size; ++i) if (list.names[i] == name) return true;
    return false;
  };
  if (!contains(foundGuests, wanted) || !contains(wantedGuests, found) ||
      contains(foundGuests, found) || contains(wantedGuests, wanted)) return false;
  // split() removes duplicates, so equal counts and inclusion prove equality.
  for (size_t i = 0; i < wantedGuests.size; ++i) {
    const auto name = wantedGuests.names[i];
    if (name != found && !contains(foundGuests, name)) return false;
  }
  return true;
}

// Two credits alone cannot relax the ordinary matcher. A store can offer
// a last-resort candidate when both names exchange roles literally, each
// side has an explicit guest, and the release owner will be checked by ID.
constexpr bool reciprocalDuo(const Credits& fm, const Credits& fg, const Credits& wm, const Credits& wg) {
  if (!fm.valid || !fg.valid || !wm.valid || !wg.valid ||
      fm.size != 1 || fg.size != 1 || wm.size != 1 || wg.size != 1) return false;
  const auto lead = fm.names[0], guest = fg.names[0];
  return lead.size() >= 3 && guest.size() >= 3 && lead != guest &&
         lead == wg.names[0] && guest == wm.names[0];
}

// The same act has two catalogue names. If MusicBrainz alias lookup fails,
// use only Apple's actual artist identifier, never arbitrary band initials.
constexpr unsigned long ATC_ITUNES_ID = 1451667444;
constexpr bool itunesArtistAlias(unsigned long artistId, string_view found, string_view wanted) {
  return artistId == ATC_ITUNES_ID && found == "a touch of class" && wanted == "atc";
}

// One literal slash inside a single artist token, e.g. Au/Ra vs AuRa.
// Neither plain spaces nor a delimiter between two separate artists qualifies.
constexpr bool slashSpelling(string_view a, string_view b) {
  if (a.size() < b.size()) return slashSpelling(b, a);
  if (a.size() != b.size() + 1) return false;
  const auto pos = a.find('/');
  if (pos == string_view::npos || pos < 2 || pos + 2 >= a.size()) return false;
  for (size_t i = 0; i < b.size(); ++i)
    if (!creditLetter(b[i]) || b[i] != a[i < pos ? i : i + 1]) return false;
  return true;
}

// The unchanged lead and another unchanged guest must independently identify
// this exact recording. Never learn a general artist alias from a slash.
constexpr bool slashGuest(const Credits& fm, const Credits& fg, const Credits& wm, const Credits& wg) {
  if (!fm.valid || !fg.valid || !wm.valid || !wg.valid || wm.size != 1 || wg.size < 2 ||
      wg.size + 1 > MAX_CREDITS || fm.size + fg.size != wg.size + 1) return false;
  const auto lead = wm.names[0];
  bool leadFound = false, changed = false;
  bool used[MAX_CREDITS] = {};
  for (size_t i = 0; i < fm.size + fg.size; ++i) {
    const auto name = i < fm.size ? fm.names[i] : fg.names[i - fm.size];
    if (name == lead) {
      if (leadFound || i >= fm.size) return false;
      leadFound = true;
      continue;
    }
    size_t match = wg.size;
    for (size_t j = 0; j < wg.size; ++j) {
      if (wg.names[j] == lead) return false;
      if (name == wg.names[j]) { match = j; break; }
      if (!changed && slashSpelling(name, wg.names[j])) match = j;
    }
    if (match == wg.size || used[match]) return false;
    used[match] = true;
    if (name != wg.names[match]) changed = true;
  }
  return leadFound && changed;
}

template <class SameName>
constexpr Verdict compare(const Credits& foundMain, const Credits& foundGuests,
                          const Credits& wantedMain, const Credits& wantedGuests,
                          SameName sameName) {
  if (!foundMain.valid || !foundGuests.valid || !wantedMain.valid || !wantedGuests.valid ||
      foundMain.size + foundGuests.size > MAX_CREDITS || wantedMain.size + wantedGuests.size > MAX_CREDITS)
    return {Reason::Bounds, false};
  if (!foundMain.size || !wantedMain.size) return {Reason::Primary, false};
  bool usedMain[MAX_CREDITS] = {};
  size_t exactMain = 0, exactGuest = 0, shortened = 0, shortenedAt = MAX_CREDITS;
  auto findExact = [&](string_view name, bool mainOnly) {
    for (size_t i = 0; i < foundMain.size; ++i) if (sameName(foundMain.names[i], name)) {
      usedMain[i] = true; return true;
    }
    if (!mainOnly) for (size_t i = 0; i < foundGuests.size; ++i) if (sameName(foundGuests.names[i], name)) {
      return true;
    }
    return false;
  };
  for (size_t i = 0; i < wantedMain.size; ++i) {
    const auto name = wantedMain.names[i];
    if (findExact(name, true)) { ++exactMain; continue; }
    if (findExact(name, false)) continue;
    size_t candidate = MAX_CREDITS;
    for (size_t j = 0; j < foundMain.size; ++j) {
      if (!usedMain[j] && shortenedName(foundMain.names[j], name)) {
        if (candidate != MAX_CREDITS) return {Reason::ShortNameEvidence, false};
        candidate = j;
      }
    }
    if (candidate == MAX_CREDITS) return {Reason::Primary, false};
    usedMain[candidate] = true;
    shortenedAt = candidate;
    ++shortened;
  }
  for (size_t i = 0; i < wantedGuests.size; ++i) {
    const auto name = wantedGuests.names[i];
    if (!findExact(name, false)) return {Reason::Guest, false};
    bool duplicateMain = false;
    for (size_t j = 0; j < wantedMain.size; ++j) if (sameName(name, wantedMain.names[j])) duplicateMain = true;
    if (shortened && sameName(name, foundMain.names[shortenedAt])) duplicateMain = true;
    if (!duplicateMain) ++exactGuest;
  }
  for (size_t i = 0; i < foundMain.size; ++i) if (!usedMain[i]) return {Reason::ExtraPrimary, false};
  if (foundGuests.size && wantedGuests.size) {
    bool sharedFeature = false;
    for (size_t i = 0; i < foundGuests.size; ++i)
      for (size_t j = 0; j < wantedGuests.size; ++j)
        if (sameName(foundGuests.names[i], wantedGuests.names[j])) sharedFeature = true;
    if (!sharedFeature) return {Reason::Guest, false};
  }
  if (!exactMain && !shortened) {
    if (swappedLeads(foundMain, foundGuests, wantedMain, wantedGuests)) return {Reason::Match, false, true};
    return {Reason::DifferentLead, false};
  }
  if (shortened && (shortened > 1 || exactMain < 1 || exactGuest < 1))
    return {Reason::ShortNameEvidence, false};
  // Extra names are allowed only in an explicit FEATURED field, while every
  // requested participant is present. Primary credits never gain a wildcard.
  return {Reason::Match, shortened != 0};
}
} // namespace ArtworkCreditPolicy
