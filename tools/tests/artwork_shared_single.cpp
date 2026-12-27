#include "../../src/artwork/artwork_shared_single.h"

using namespace ArtworkSharedSingle;
constexpr auto star = "STAR WALKIN' (League of Legends Worlds Anthem)";
constexpr auto starSingle = "STAR WALKIN' (League of Legends Worlds Anthem) - Single";
constexpr auto starMb = "STAR WALKIN\xe2\x80\x99 (League of Legends Worlds Anthem)";
static_assert(subtitleEvidence("Lil Nas X", "Star Walkin'", "Lil Nas X", star, starSingle));
static_assert(subtitleEvidence("Lil Nas X", "Star Walkin'", "Lil Nas X", star, star));
static_assert(subtitleEvidence("Lil Nas X", "Star Walkin'", "Lil Nas X", starMb, star));
static_assert(confirmsSingle("Lil Nas X", starSingle, "Lil Nas X", starSingle, ""));
static_assert(confirmsSingle("Lil Nas X", star, "Lil Nas X", star, "single"));
static_assert(!confirmsSingle("Lil Nas X", star, "Lil Nas X", star, ""));
static_assert(!confirmsSingle("Lil Nas X", star, "Lil Nas X", star, "ep"));
static_assert(!confirmsSingle("Lil Nas X", star, "Various Artists", starSingle, ""));
static_assert(!confirmsSingle("Lil Nas X", star, "Lil Nas X", "Star Walkin' - Single", ""));
static_assert(!confirmsSingle("Lil Nas X", star, "Lil Nas X", "", "single"));
static_assert(!subtitleEvidence("Lil Nas X", "Star Walkin'", "Other Artist", star, star));
static_assert(!subtitleEvidence("Lil Nas X", "Star Walkim'", "Lil Nas X", star, star));
static_assert(!subtitleEvidence("Lil Nas X", "Star Walkin'", "Lil Nas X", star, "Another Single"));
static_assert(!subtitleEvidence("Lil Nas X", "Star Walkin'", "Lil Nas X", "Star Walkin' (Remix)", "Star Walkin' (Remix)"));
static_assert(!subtitleEvidence("Lil Nas X", "Star Walkin'", "Lil Nas X", "Star Walkin' (Live)", "Star Walkin' (Live)"));
constexpr auto title = "Don't Be Afraid (To Let Yourself Go)";
constexpr auto ep = "Don't Be Afraid (To Let Yourself Go) - EP";
constexpr auto appleEdit = "Don't Be Afraid (To Let Yourself Go) [Straight Disco Edit]";
constexpr auto appleMix = "Don't Be Afraid (To Let Yourself Go) [Straight Disco Mix]";
constexpr auto deezerMix = "Don't Be Afraid (To Let Yourself Go) (Straight Disco Mix)";
constexpr auto deezerSpring = "Don't Be Afraid (To Let Yourself Go) (Spring Break Mix)";
static_assert(releaseMatches("DJ Tonka", title, "DJ TONKA", ep));
static_assert(releaseMatches("DJ Tonka", title, "DJ Tonka", title));
static_assert(releaseMatches("DJ Tonka", title, "DJ Tonka", "Don't Be Afraid (To Let Yourself Go) - Single"));
static_assert(!releaseMatches("DJ Tonka", title, "Various Artists", ep));
static_assert(!releaseMatches("DJ Tonka", title, "DJ Tonka", "Don't Be Afraid - EP"));
static_assert(!releaseMatches("DJ Tonka", title, "DJ Tonka", "Don't Be Afraid (To Let Yourself Go) Remixes"));
static_assert(!releaseMatches("+44", "Song", "44", "Song - Single"));
static_assert(variant(title, appleMix) == "Straight Disco Mix");
static_assert(variant(title, appleEdit) == "Straight Disco Edit");
static_assert(variant(title, deezerMix) == "Straight Disco Mix");
static_assert(variant(title, deezerSpring) == "Spring Break Mix");
static_assert(variant(title, "Don't Be Afraid (Straight Disco Mix)").empty());
static_assert(variant(title, "Don't Be Afraid (To Let Yourself Go) (Spring Break Instrumental)").empty());
static_assert(variant("Song", "Song [Live Mix]").empty());
static_assert(variant("Song", "Song [Karaoke Mix]").empty());
static_assert(variant("Song", "Song [Club Remix]").empty());
static_assert(variant("Song", "Song [Piano Mix) ").empty());
static_assert(variant("Song", "Song [Edit] [Disco Mix]").empty());
static_assert(variant("Song (Live)", "Song (Live) (Disco Mix)").empty());
static_assert(variant("Song", "Song (feat. X Mix)").empty());

constexpr bool sharedByDifferentVersions() {
  Evidence evidence{};
  return !evidence.observe(0, variant(title, appleEdit)) &&
         !evidence.observe(1571121482, variant(title, appleEdit)) &&
         !evidence.observe(1571121482, "STRAIGHT DISCO EDIT") &&
         !evidence.observe(235596422, variant(title, deezerMix)) &&
         evidence.observe(1571121482, variant(title, appleMix)) &&
         evidence.observe(235596422, variant(title, deezerSpring));
}
static_assert(sharedByDifferentVersions());
