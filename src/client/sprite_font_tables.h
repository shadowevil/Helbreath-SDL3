#pragma once

#include <cstdint>

namespace hb::client::sprite_font
{

// Metrics for the sprite-font banks in sprite_fonts.pak. Sprite fonts are used
// through the exact same font class as TrueType fonts - only the loading differs
// (design/decisions.md).

// the medieval bank covers chars 33..126 (frame = char - 33)
inline constexpr int medieval_first_char = 33;

// per-glyph advances for chars 33..122, byte-for-byte the original __cSpace table
// (original Client/Game.cpp, PutString_SprFont); glyphs beyond the table fall back
// to their frame width
inline constexpr std::uint8_t medieval_advances[] = {
	8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 6, 8, 7, 8, 8, 9, 10, 9, 7, 8, 8, 8, 8, 8, 8, 8,
	15, 16, 12, 17, 14, 15, 14, 16, 10, 13, 19, 10, 17, 17, 15, 14, 15, 16, 13, 17,
	16, 16, 20, 17, 16, 14,
	8, 8, 8, 8, 8, 8,
	8, 6, 7, 8, 7, 7, 7, 7, 4, 7, 7, 4, 11, 7, 8, 8, 7, 8, 6, 5, 8, 9, 14, 8, 9, 8};

// characters outside a bank's range advance by this (the original's else-branch)
inline constexpr int default_advance = 5;

} // namespace hb::client::sprite_font
