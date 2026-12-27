#include "../../src/display/player_caption.h"
#include "../../src/display/station_picker_policy.h"
using namespace PlayerCaption;

constexpr auto credit1 = credit("Morning After Dark feat. Timbaland, Soshy");
static_assert(credit1.main == "Morning After Dark" && credit1.guest == "Timbaland, Soshy");
static_assert(credit("Song (Featuring Nelly Furtado & SoShy) [Radio Edit]").tail == "[Radio Edit]");
static_assert(credit("Stay With Me ft. Guest").main == "Stay With Me");
static_assert(!credit("Stay With Me").explicitCredit);
static_assert(!credit("STAR WALKIN' (League of Legends Worlds Anthem)").explicitCredit);
static_assert(!credit("Song (feat. Guest").explicitCredit);

constexpr auto height = [](Face f) {
  return f == Face::Heading ? 39 : f == Face::Artist ? 31 : f == Face::Medium ? 28 : 17;
};
constexpr auto measure = [](string_view s, Face f) {
  const int unit = f == Face::Heading ? 14 : f == Face::Artist ? 11 : f == Face::Medium ? 9 : 7;
  return static_cast<int>(s.size()) * unit;
};
constexpr auto example = layout(credit1.main, "Nelly Furtado", "feat. Timbaland, Soshy",
                                216, 190, false, measure, height);
static_assert(!example.overflow && example.height <= 190 && example.count == 4);
static_assert(example.rows[0].text == "Morning After" && example.rows[1].text == "Dark");
static_assert(example.rows[2].field == Field::Artist && example.rows[3].field == Field::Guest);
constexpr auto shortSong = layout("Song", "Artist", "", 244, 190, false, measure, height);
static_assert(shortSong.count == 2 && shortSong.rows[0].face == Face::Heading && !shortSong.overflow);
constexpr auto longTitle = layout("One Two Three Four Five Six Seven Eight Nine Ten",
                                  "Band", "", 216, 190, false, measure, height);
static_assert(longTitle.overflow && longTitle.rows[0].face == Face::Heading);
static_assert(longTitle.rows[2].text == "Seven Eight Nine Ten" && longTitle.rows[2].width > 216);
static_assert(longTitle.rows[3].face == Face::Artist);
constexpr auto longWord = "Szuperhosszúállomásnév szóköz nélkül";
constexpr auto longSong = layout(longWord, "Several Artists, Including One Other Band And Another One",
                                 "feat. Two More People And Some Additional Performers",
                                 144, 143, true, measure, height);
static_assert(longSong.overflow && longSong.height <= 143 && longSong.rows[0].text == longWord);
static_assert(longSong.rows[longSong.count - 1].text.find("Performers") != string_view::npos);
// Check every field, including the times all three would need more space
// than the caption area. A scrolling suffix must keep every original byte.
constexpr bool readable(string_view title, string_view artist, string_view guest, int width, bool compact) {
  const int room = compact ? 143 : 190;
  const auto plan = layout(title, artist, guest, width, room, compact, measure, height);
  if (plan.height > room) return false;
  string_view remaining[] = {title, artist, guest};
  int bottom = 0, moving = 0;
  for (int i = 0; i < plan.count; ++i) {
    const auto& row = plan.rows[i];
    if (row.field == Field::Title && row.face != (compact ? Face::Artist : Face::Heading)) return false;
    if (row.field == Field::Artist && row.face != (compact ? Face::Medium : Face::Artist)) return false;
    if (row.field == Field::Guest && row.face != Face::Small && (compact || row.face != Face::Medium)) return false;
    if (row.y < bottom || row.text.empty() || row.width != measure(row.text, row.face)) return false;
    bottom = row.y + height(row.face);
    auto& rest = remaining[static_cast<int>(row.field)];
    if (rest.substr(0, row.text.size()) != row.text) return false;
    rest = trim(rest.substr(row.text.size()));
    if (row.width > width) {
      if (!rest.empty()) return false;
      ++moving;
    }
  }
  return bottom == plan.height && moving <= 3 && plan.overflow == (moving != 0) &&
         remaining[0].empty() && remaining[1].empty() && remaining[2].empty();
}
constexpr bool allCaptions(int width, bool compact) {
  for (const char* title : {"Song", "STAR WALKIN' (League of Legends Worlds Anthem)", longWord})
    for (const char* artist : {"", "Artist", "First Performer And The Other Performers From This Band"})
      for (const char* guest : {"", "feat. Guest", "feat. Timbaland, Soshy and several additional musicians"})
        if (!readable(title, artist, guest, width, compact)) return false;
  return true;
}
static_assert(allCaptions(244, false) && allCaptions(216, false));
static_assert(allCaptions(162, true) && allCaptions(143, true));
static_assert(StationPickerPolicy::textOffset(0, 5, false) == 0);
static_assert(StationPickerPolicy::textOffset(1380, 5, false) == 5);
static_assert(StationPickerPolicy::textOffset(2760, 5, false) == 0);
