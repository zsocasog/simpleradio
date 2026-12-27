#include "../../src/artwork/album_search_policy.h"
#include <initializer_list>
#include "../../src/artwork/wikipedia_artwork.h"
using AlbumSearchPolicy::MusicBrainzRound;
constexpr bool oneRetryAfter503() {
  MusicBrainzRound round;
  if (!round.canRequest() || round.beginRetry()) return false;
  round.requestStarted();
  round.serviceUnavailable();
  if (round.canRequest() || !round.beginRetry() || !round.canRequest()) return false;
  round.requestStarted();
  round.serviceUnavailable();
  return !round.canRequest() && !round.beginRetry();
}
constexpr bool nextSongStartsFresh() {
  MusicBrainzRound previous;
  previous.serviceUnavailable();
  MusicBrainzRound next;
  return next.canRequest() && !next.deferred() && !next.beginRetry();
}
static_assert(oneRetryAfter503());
static_assert(nextSongStartsFresh());

constexpr bool busyServiceRecovers() {
  AlbumSearchPolicy::MusicBrainzPause pause;
  const uint32_t first = 0xffffff00u;
  pause.response(first, 503, 1000);
  if (pause.remaining(first + 400u) != 600 || pause.remaining(first + 1000u)) return false;
  uint32_t now = first + 7000u;
  for (uint32_t seconds : {300u, 600u, 1200u, 1800u, 1800u}) {
    pause.response(now, 503, 1000);
    if (pause.remaining(now) != seconds * 1000u) return false;
    now += seconds * 1000u;
    if (pause.remaining(now - 1) != 1 || pause.remaining(now)) return false;
  }
  pause.response(now, 200, 0);
  if (pause.failures || pause.remaining(now)) return false;
  pause.response(now, 503, 90000);
  if (pause.remaining(now + 6000) != 84000) return false;
  pause.response(now + 90000, 200, 0);
  pause.response(now + 90001, 429, 600000);
  return pause.remaining(now + 90001) == 600000;
}
static_assert(busyServiceRecovers());

constexpr bool wikiPauseRespectsRetryAfter() {
  AlbumSearchPolicy::ProviderPause pause;
  const uint32_t now = 0xffffe000u;
  pause.start(now, 300000, 500000);
  return pause.remaining(now + 499999) == 1 && !pause.remaining(now + 500000);
}
static_assert(wikiPauseRespectsRetryAfter());
namespace Wiki = WikipediaArtwork;
static_assert(Wiki::safeTerm("Guns N' Roses") && Wiki::safeTerm("+44"));
static_assert(!Wiki::safeTerm("Song|Another page") && !Wiki::safeTerm("Song#Section"));
static_assert(!Wiki::safeTerm("Bad\nTitle") && !Wiki::safeTerm(""));
static_assert(Wiki::credit("1988 single by Guns N' Roses") == "Guns N' Roses");
static_assert(Wiki::credit("2006 single by +44") == "+44");
static_assert(Wiki::credit("2023 song by OneRepublic") == "OneRepublic");
static_assert(Wiki::credit("2006 studio album by +44").empty());
static_assert(Wiki::credit("Topics referred to by the same term").empty());
static_assert(Wiki::songTitle("When Your Heart Stops Beating (song)", "+44") == "When Your Heart Stops Beating");
static_assert(Wiki::songTitle("Dear Santa (OneRepublic song)", "OneRepublic") == "Dear Santa");
static_assert(Wiki::songTitle("Katchi (remix)", "Ofenbach") == "Katchi (remix)");
static_assert(Wiki::songTitle("Gonna Make You Sweat (Everybody Dance Now)", "C+C Music Factory") ==
              "Gonna Make You Sweat (Everybody Dance Now)");
static_assert(Wiki::filenameTitle("Gonna Make You Sweat (Everybody Dance Now)") == "Gonna Make You Sweat");
static_assert(Wiki::filenameTitle("Paradise City") == "Paradise City");
constexpr auto cover = "https://thumb.wikimedia.org/wikipedia/en/thumb/2/2c/Paradisecity.jpg/250px-Paradisecity.jpg?utm_source=en.wikipedia.org";
static_assert(Wiki::thumbnail(cover, 250, 247));
static_assert(Wiki::thumbnail("https://upload.wikimedia.org/wikipedia/commons/thumb/a/b/Cover.PNG/250px-Cover.PNG", 250, 251));
static_assert(!Wiki::thumbnail(cover, 250, 162) && !Wiki::thumbnail(cover, 0, 0));
static_assert(!Wiki::thumbnail("https://thumb.wikimedia.org.example/wikipedia/en/thumb/cover.jpg", 250, 250));
static_assert(!Wiki::thumbnail("https://thumb.wikimedia.org/wikipedia/en/thumb/photo.webp?x=.jpg", 250, 250));

using AlbumSearchPolicy::Budget;
using AlbumSearchPolicy::archiveMetadataDeadline;
static_assert(archiveMetadataDeadline(1000, 13000) == 3000);
static_assert(archiveMetadataDeadline(5534, 13000) == 7000); // Logged 4534ms redirect.
static_assert(archiveMetadataDeadline(7000, 13000) == 7000);
static_assert(archiveMetadataDeadline(14000, 13000) == 14000);
static_assert(archiveMetadataDeadline(1000, 0) == 3000);
static_assert(archiveMetadataDeadline(0xfffff000u, 0xfffff000u + 12000u) == 0xfffff000u + 2000u);
constexpr Budget budget(1000);
static_assert(budget.providerDeadline(1000) == 13000);
static_assert(budget.providerDeadline(22000) == 24000);
static_assert(budget.metadataRemaining(24000) == 0);
static_assert(budget.imageRemaining(24000) == 12000);
static_assert(budget.imageRemaining(36000) == 0);
constexpr Budget wrapped(0xfffff000u);
static_assert(wrapped.metadataRemaining(0xfffff000u + 23000u) == 0);
static_assert(wrapped.imageRemaining(0xfffff000u + 23000u) == 12000);

// Requests stop after a provider cap; an already received result can still
// rank the late own-album entries before the common metadata deadline.
static_assert(budget.providerDeadline(1000) == 13000);
static_assert(budget.metadataDeadline(1000) == 24000);
static_assert(budget.metadataRemaining(12500) > 16 * 300);
static_assert(budget.canStartProvider(21000));
static_assert(!budget.canStartProvider(21001));
static_assert(wrapped.metadataDeadline(0xfffff000u + 11000u) == 0xfffff000u + 23000u);
