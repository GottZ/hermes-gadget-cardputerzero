// Text metrics of the build the port's own screens are drawn in (src/launcher.cpp): with
// the core's 12x12 font a line is 13 px instead of 9, a glyph is 12 rows instead of 7, and
// Canvas::text() puts 5x7 letters 3 rows lower so both kinds share a baseline. The port's
// screens were laid out for the narrow build pixel by pixel; where the wide build needs
// other numbers they are chosen through these.
#pragma once

#include "hg/font.hpp"

namespace cz::ui {

inline constexpr bool kWide = HG_CJK_FONT;
// Rows of the tallest glyph at scale 1.
inline constexpr int kGlyphH = kWide ? 12 : hg::font::kGlyphHeight;
// The core's bar at the bottom of its screens (ui.cpp: line height plus two rows).
inline constexpr int kHintBarH = hg::font::kCellHeight + 2;

// One of two numbers: the narrow build's and the wide build's.
constexpr int pick(int narrow, int wide) { return kWide ? wide : narrow; }
// The y to give Canvas::text() so that text made of 5x7 letters only has its top row at `y`.
constexpr int ascii_at(int y, int scale = 1) { return y - hg::font::kAsciiYOffset * scale; }

}  // namespace cz::ui
