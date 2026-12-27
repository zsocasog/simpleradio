#pragma once

#include "../artwork/artwork_track_parts.h"

// Display only. The stream metadata stays intact for artwork, APIs and MQTT.
namespace PlayerCaption {
using std::string_view;
using ArtworkTitleMatch::trim;

constexpr ArtworkTrackParts::Parts credit(string_view text) {
  const auto parts = ArtworkTrackParts::parse(text);
  if (!parts.valid || !parts.explicitCredit) return {};
  return parts;
}

enum class Field { Title, Artist, Guest };
enum class Face { Heading, Artist, Medium, Small };
struct Line {
  string_view text;
  Field field;
  Face face;
  int y, width;
};
struct Layout {
  Line rows[3 + 2 + 2]{};
  int count = 0, height = 0;
  bool overflow = false;
};

// Each line refers to the original UTF-8 bytes. The last line of a field
// keeps its entire suffix so it can move inside a fixed-width window.
template <class Measure, class Height>
constexpr Layout layout(string_view title, string_view artist, string_view guest,
                        int width, int height, bool compact, Measure measure, Height lineHeight) {
  const Face heading = compact ? Face::Artist : Face::Heading;
  const Face byline = compact ? Face::Medium : Face::Artist;
  Layout result;
  auto append = [&](string_view text, Field field, Face face, int limit) {
    text = trim(text);
    for (int line = 0; !text.empty() && line < limit; ++line) {
      size_t end = text.size();
      if (line + 1 < limit) {
        size_t fit = 0;
        for (size_t start = 0; start < text.size();) {
          size_t space = text.find(' ', start);
          if (space == string_view::npos) space = text.size();
          if (measure(text.substr(0, space), face) > width) break;
          fit = space;
          start = space + 1;
        }
        // An overwide word must stay readable, including everything after it.
        if (fit) end = fit;
      }
      const auto part = trim(text.substr(0, end));
      const int pixels = measure(part, face);
      result.rows[result.count++] = {part, field, face, 0, pixels};
      if (pixels > width) result.overflow = true;
      text = trim(text.substr(end));
    }
  };
  // Use the ordinary spacing first, then recover a few pixels between
  // lines before making another field scroll. Never change the main faces.
  auto place = [&](int gap, int artistGap) {
    result.height = 0;
    for (int i = 0; i < result.count; ++i) {
      auto& row = result.rows[i];
      if (i) {
        const bool bylineStart = row.field == Field::Artist && result.rows[i - 1].field != Field::Artist;
        result.height += bylineStart ? artistGap : gap;
      }
      row.y = result.height;
      result.height += lineHeight(row.face);
    }
    return result.height <= height;
  };
  auto fits = [&]() {
    return place(compact ? 2 : 3, compact ? 6 : 8) || place(compact ? 1 : 2, 5) || place(1, 4);
  };

  append(title, Field::Title, heading, compact ? 2 : 3);
  const bool titleMoves = result.overflow;
  append(artist, Field::Artist, byline, 2);
  const bool artistMoves = result.count && result.rows[result.count - 1].field == Field::Artist &&
                           result.rows[result.count - 1].width > width;
  if (!compact && !trim(guest).empty()) {
    const int mainRows = result.count;
    append(guest, Field::Guest, Face::Medium, 2);
    if (result.rows[result.count - 1].width <= width && fits()) return result;
    result.count = mainRows;
    result.overflow = titleMoves || artistMoves;
  }
  append(guest, Field::Guest, Face::Small, 2);
  if (fits()) return result;

  // Only fully occupied captions need one fewer row. Prefer extending
  // an already moving line to starting another one. The compact screen
  // can keep both two-line main fields by scrolling a single guest line.
  result = {};
  const bool keepTitle = !compact && artistMoves && !titleMoves;
  append(title, Field::Title, heading, keepTitle ? 3 : 2);
  append(artist, Field::Artist, byline, keepTitle ? 1 : 2);
  append(guest, Field::Guest, Face::Small, compact ? 1 : 2);
  fits();
  return result;
}
} // namespace PlayerCaption
