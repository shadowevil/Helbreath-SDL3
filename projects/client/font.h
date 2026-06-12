#pragma once

#include "renderer.h"

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

// A glyph-atlas font: either a TrueType face baked at one pixel size, or one of the
// original's sprite-font banks loaded from sprite_fonts.pak. Glyphs are white-on-
// transparent; draw_text tints them, so one atlas serves every text color. Usage is
// identical either way - only the loading differs (docs/decisions.md).
class font
{
public:
	font(renderer& target, const std::filesystem::path& ttf_path, float pixel_height);

	// Loads a sprite-font bank from a pak: frame i = character (first_char + i),
	// advances from the original's table (frame width + 1 beyond it); characters
	// without a frame (e.g. space) advance by default_advance.
	font(renderer& target, const std::filesystem::path& pak_path, std::size_t sprite_index,
	     int first_char, std::span<const std::uint8_t> advances, int default_advance);

	// Draws with (x, y) as the TOP-LEFT of the text line.
	void draw_text(renderer& target, std::string_view text, int x, int y, const color& text_color);

	// The original's three-pass drop shadow (PutString cBGtype 1): shadow_color at
	// (0,+1), (+1,+1), (+1,0), then the text on top.
	void draw_text_shadowed(renderer& target, std::string_view text, int x, int y,
	                        const color& text_color, const color& shadow_color);

	// The original sprite-font emboss (PutString_SprFont): one emboss_color pass at
	// (+1, 0) under the text. Pair with the ui_colors sprfont_* values.
	void draw_text_embossed(renderer& target, std::string_view text, int x, int y,
	                        const color& text_color, const color& emboss_color);

	// Centers one line inside [left, left + width) - the x math every centered
	// label shares: left + (width - measured) / 2.
	void draw_text_centered(renderer& target, std::string_view text, int left, int width, int y,
	                        const color& text_color);

	// Word-wraps and draws every line centered inside the column, top to bottom.
	void draw_wrapped_centered(renderer& target, std::string_view text, int left, int width,
	                           int top, int line_height, const color& text_color);

	[[nodiscard]] int measure_text(std::string_view text) const;

	// Word-wraps text to fit max_width: breaks at spaces, force-breaks words wider
	// than a full line. Never returns an empty vector.
	[[nodiscard]] std::vector<std::string> wrap_text(std::string_view text, int max_width) const;

	[[nodiscard]] int get_line_height() const
	{
		return m_line_height;
	}

private:
	static constexpr int first_glyph = 32; // space
	static constexpr int glyph_count = 95; // ASCII 32..126

	struct glyph
	{
		rect source;
		float x_offset = 0.0f;
		float y_offset = 0.0f; // relative to the baseline
		float advance = 0.0f;
	};

	// nullptr for characters outside the baked range (drawing skips them)
	[[nodiscard]] const glyph* find_glyph(int character) const
	{
		if (character < first_glyph || character > first_glyph + glyph_count - 1)
		{
			return nullptr;
		}
		return &m_glyphs[static_cast<std::size_t>(character - first_glyph)];
	}

	[[nodiscard]] glyph* find_glyph(int character)
	{
		return const_cast<glyph*>(std::as_const(*this).find_glyph(character));
	}

	std::unique_ptr<texture> m_atlas;
	std::array<glyph, glyph_count> m_glyphs{};
	float m_ascent = 0.0f;
	int m_line_height = 0;
};

} // namespace hb::client
