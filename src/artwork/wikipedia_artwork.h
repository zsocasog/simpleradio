#pragma once

#include "artwork_title_match.h"

namespace WikipediaArtwork {
// MediaWiki treats a pipe as another title, and a hash as a section.
constexpr bool safeTerm(std::string_view text) {
  if (text.empty() || text.size() > ArtworkTitleMatch::MAX_TITLE || text.find_first_of("|#[]{}<>") != text.npos) return false;
  for (unsigned char c : text) if (c < 32 || c == 127) return false;
  return true;
}

// Only the song's own article can supply a cover. Exclude albums, films,
// disambiguation pages and free-form descriptions with no explicit credit.
constexpr std::string_view credit(std::string_view description) {
  if (description.size() > 5 && description[4] == ' ' &&
      description.substr(0, 4).find_first_not_of("0123456789") == description.npos)
    description.remove_prefix(5);
  for (auto prefix : {std::string_view("single by "), std::string_view("song by ")}) {
    if (description.substr(0, prefix.size()) == prefix) return description.substr(prefix.size());
  }
  return {};
}

constexpr std::string_view songTitle(std::string_view title, std::string_view artist) {
  const auto pos = title.rfind(" (");
  if (pos == title.npos) return title;
  const auto suffix = title.substr(pos + 2);
  if (suffix == "song)" || (suffix.substr(0, artist.size()) == artist &&
                            suffix.substr(artist.size()) == " song)")) return title.substr(0, pos);
  return title;
}

// Only after checking the complete recording, allow a filename to omit the
// subtitle, e.g. Gonna Make You Sweat (Everybody Dance Now).
constexpr std::string_view filenameTitle(std::string_view song) {
  const auto parts = ArtworkTitleMatch::splitSubtitle(song);
  return parts.valid ? parts.main : std::string_view{};
}

// PageImages can also select a portrait or concert photo. Require a square
// thumbnail in a native format, plus the title in the image's own filename.
constexpr bool thumbnail(std::string_view url, int width, int height) {
  if (width < 128 || width > 320 || height < 128 || height > 320 ||
      height * 10 < width * 9 || height * 10 > width * 11 || url.size() > 1024) return false;
  constexpr std::string_view thumb = "https://thumb.wikimedia.org/wikipedia/";
  constexpr std::string_view upload = "https://upload.wikimedia.org/wikipedia/";
  if (url.substr(0, thumb.size()) == thumb) url.remove_prefix(thumb.size());
  else if (url.substr(0, upload.size()) == upload) url.remove_prefix(upload.size());
  else return false;
  if (url.substr(0, 9) != "en/thumb/" && url.substr(0, 14) != "commons/thumb/") return false;
  if (url.find_first_of("\r\n\\#") != url.npos) return false;
  url = url.substr(0, url.find('?'));
  const auto dot = url.rfind('.');
  if (dot == url.npos) return false;
  const auto ext = url.substr(dot);
  return ext == ".jpg" || ext == ".jpeg" || ext == ".png" ||
         ext == ".JPG" || ext == ".JPEG" || ext == ".PNG";
}
} // namespace WikipediaArtwork
