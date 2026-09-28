#pragma once

#include <span>

// The UI icon glyphs, by codepoint in the icon face (Material Icons Outlined, Apache 2.0, shipped as
// general.hba: fonts/material_icons_outlined.ttf; licence in stage/client/licenses).
//
// Icon faces put their glyphs in the Unicode PRIVATE USE AREA and scatter them across thousands of
// slots, so the font bakes only the codepoints listed here rather than a contiguous range - see
// font::bake_icons. Adding an icon means one constant plus one line in baked_codepoints().
//
// These are codepoints, never characters: they are named integer constants, so no non-ASCII ever
// appears in source (the repo-wide ASCII-only rule) and nothing has to survive a UTF-8 round trip.
// The upstream name for each is in the comment, matching MaterialIconsOutlined-Regular.codepoints.
namespace hb::client::ui_icons
{

	inline constexpr int info = 0xE88E;     // "info"
	inline constexpr int help = 0xE887;     // "help"
	inline constexpr int warning = 0xE002;  // "warning"
	inline constexpr int error_mark = 0xE000; // "error" (error is a common macro name, hence the suffix)
	inline constexpr int settings = 0xE8B8; // "settings"
	inline constexpr int check_circle = 0xE86C; // "check_circle"
	inline constexpr int close = 0xE5CD;    // "close"

	// Every codepoint the icon atlas bakes. This list is DELIBERATELY NARROWER than the constants above:
	// those document the intended set, but each one actually listed here rasterizes into every icon atlas at
	// every density, so the bake carries only the glyphs that have a draw site today. Declaring a constant
	// costs nothing; baking it does. A glyph left out simply does not draw (font::draw_icon leaves a gap
	// rather than showing the wrong shape), so add its line here when you add its first draw call.
	[[nodiscard]] std::span<const int> baked_codepoints();

} // namespace hb::client::ui_icons
