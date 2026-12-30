#include "../../src/artwork/artwork_credit_policy.h"

using namespace ArtworkCreditPolicy;
static_assert(compactPlusMatch("c+c music factory", "c&c music factory"));
static_assert(compactPlusMatch("simon&garfunkel", "simon+garfunkel"));
static_assert(!compactPlusMatch("r+r", "r&r"));
static_assert(!compactPlusMatch("+44", "&44"));
static_assert(!compactPlusMatch("band+44", "band&44"));
static_assert(!compactPlusMatch("c++ orchestra", "c&& orchestra"));
static_assert(!compactPlusMatch("c+c music factory", "c&d music factory"));
static_assert(!compactPlusMatch("c+c music factory tribute", "c&c music factory"));
constexpr auto sameName = [](string_view left, string_view right) { return left == right; };
constexpr Verdict match(string_view fm, string_view fg, string_view wm, string_view wg) {
  return compare(split(fm), split(fg), split(wm), split(wg), sameName);
}

// Actual supplied iTunes credits, already normalized by the common normalizer.
static_assert(match("geszti & lotfi begi", "presser gabor & kate",
                    "geszti peter & lotfi begi", "presser gabor").matched());
static_assert(match("geszti & lotfi begi", "presser gabor & kate",
                    "geszti peter & lotfi begi", "presser gabor").shortened);
static_assert(!match("geszti & other producer", "presser gabor & kate",
                     "geszti peter & lotfi begi", "presser gabor").matched());
static_assert(!match("geszti & lotfi begi", "other guest & kate",
                     "geszti peter & lotfi begi", "presser gabor").matched());
static_assert(!match("geszti", "presser gabor", "geszti peter", "presser gabor").matched());
static_assert(!match("geszti & lotfi", "presser gabor",
                     "geszti peter & lotfi begi", "presser gabor").matched());
static_assert(!match("geszti & lotfi begi", "", "geszti peter & lotfi begi", "").matched());
static_assert(!match("geszti & lotfi begi", "geszti", "geszti peter & lotfi begi", "geszti").matched());
static_assert(!match("geszti tribute & lotfi begi", "presser gabor",
                     "geszti peter & lotfi begi", "presser gabor").matched());
static_assert(!shortenedName("duran", "duran duran"));
static_assert(!shortenedName("smith", "the smith"));
static_assert(!shortenedName("artist", "artist karaoke"));
static_assert(!shortenedName("maroon", "maroon 5"));

// Co-artists can move to an explicit featured field, but cannot disappear.
static_assert(match("henri pfr", "carston", "henri pfr & carston", "").matched());
static_assert(!match("henri pfr", "", "henri pfr & carston", "").matched());
static_assert(match("henri pfr & carston", "", "henri pfr & carston", "").matched());
static_assert(!match("henri pfr & wrong artist", "", "henri pfr & carston", "").matched());
static_assert(match("main", "first guest & second guest", "main & first guest", "second guest").matched());
static_assert(match("main & first guest", "second guest", "main", "first guest & second guest").matched());
static_assert(match("main", "first guest & extra guest", "main", "first guest").matched());
static_assert(!match("main & extra artist", "first guest", "main", "first guest").matched());
static_assert(!match("ofenbach & nick waterhouse", "another guest", "ofenbach", "nick waterhouse").matched());
// Only a reciprocal lead swap can extend ownership to the broadcaster's lead.
static_assert(match("jax jones", "demi lovato & stefflon don", "demi lovato", "jax jones, stefflon don").swapped);
static_assert(!match("jax jones", "demi lovato & stefflon don", "jax jones", "demi lovato, stefflon don").swapped);
static_assert(!match("jax jones", "demi lovato & stefflon don", "demi lovato", "jax jones, another").swapped);
constexpr bool darkside(string_view fm, string_view fg, string_view wg = "aura, tomine harket") {
  return slashGuest(split(fm), split(fg), split("alan walker"), split(wg));
}
static_assert(darkside("alan walker", "au/ra & tomine harket"));
static_assert(darkside("alan walker, au/ra & tomine harket", ""));
static_assert(darkside("alan walker & tomine harket", "aura", "au/ra, tomine harket"));
static_assert(!darkside("alan walker", "au/ra", "aura"));
static_assert(!darkside("other", "au/ra & tomine harket"));
static_assert(!darkside("alan walker", "au ra & tomine harket"));
static_assert(!darkside("alan walker", "au / ra & tomine harket"));
static_assert(!darkside("alan walker", "au/ra & other"));
static_assert(!darkside("alan walker", "au/ra & tomine harket & extra"));
static_assert(!darkside("alan walker", "au/ra & to/mine", "aura & tomine"));
static_assert(!darkside("alan walker", "a/u/ra & tomine harket"));
static_assert(!darkside("alan walker", "au/ra & alan walker", "aura, alan walker"));
static_assert(!darkside("alan walker", "au/ra & tomine harket", "aura, aura"));
static_assert(!darkside("alan walker", "a/ura & tomine harket"));
static_assert(!darkside("alan walker", "au/ra & tomine harket", "aura, other"));
static_assert(!darkside("alan walker", "au/ra & tomine harket", "aura, tomine harket, extra"));

// A change of lead needs the identical full line-up, including a third artist
// in common. This evidence must not rely on an alias or a shortened credit.
static_assert(match("timbaland", "nelly furtado & soshy", "nelly furtado", "timbaland, soshy").matched());
static_assert(match("a", "b & c & d", "b", "d, a, c").matched());
static_assert(!match("a", "b", "b", "a").matched());
static_assert(!match("kygo", "kodaline", "kodaline", "kygo").matched());
static_assert(reciprocalDuo(split("kygo"), split("kodaline"), split("kodaline"), split("kygo")));
static_assert(reciprocalDuo(split("martin solveig"), split("alma"), split("alma"), split("martin solveig")));
static_assert(!reciprocalDuo(split("a"), split("b"), split("b"), split("a")));
static_assert(!reciprocalDuo(split("kygo"), split("kodaline & other"), split("kodaline"), split("kygo")));
static_assert(!reciprocalDuo(split("kygo"), split("kygo"), split("kygo"), split("kygo")));
static_assert(itunesArtistAlias(1451667444, "a touch of class", "atc"));
static_assert(!itunesArtistAlias(1, "a touch of class", "atc"));
static_assert(!itunesArtistAlias(1451667444, "a tribute concert", "atc"));
static_assert(!match("a", "b & c", "b", "a & d").matched());
static_assert(!match("a", "b & c & extra", "b", "a & c").matched());
static_assert(!match("a", "a & b", "b", "a & b").matched());
static_assert(!match("a", "b & c", "b", "a & b & c").matched());
static_assert(!match("a & c", "b & d", "b", "a & c & d").matched());
static_assert(match("main", "first guest", "main", "first guest & first guest").matched());
static_assert(split("first guest & first guest").size == 1);
static_assert(!split("a,b,c,d,e,f,g,h,i,j,k,l,m").valid);
static_assert(!match("a,b,c,d,e,f,g,h,i,j,k,l,m", "", "a", "").matched());
static_assert(match("artist", "guest", "artist", "wrong guest").reason == Reason::Guest);
static_assert(match("other", "guest", "artist", "guest").reason == Reason::Primary);

// No name is a global alias: the same abbreviation without this recording's
// independent co-artist AND guest evidence remains rejected.
static_assert(!match("geszti", "", "geszti peter", "").matched());
static_assert(match("a touch of class", "guest", "atc", "guest").reason == Reason::Primary);
constexpr auto alias = [](string_view a, string_view b) {
  return a == b || (a == "a touch of class" && b == "atc");
};
static_assert(compare(split("a touch of class"), split("guest"), split("atc"), split("guest"), alias).matched());
static_assert(!compare(split("one"), split("a touch of class & guest"), split("atc"), split("one & guest"), alias).matched());
