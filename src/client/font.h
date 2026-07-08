#pragma once

#include "renderer.h"

#include "shared/game/pak.h"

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

class asset_archives;

// A glyph-atlas font: either a TrueType face baked at one pixel size, or one of the
// original's sprite-font banks loaded from sprite_fonts.pak. Glyphs are white-on-
// transparent; draw_text tints them, so one atlas serves every text color. Usage is
// identical either way - only the loading differs (design/decisions.md).
class font
{
public:
	// pixel_height is the LOGICAL glyph height (640x480 space); device_scale is the output-pixels-
	// per-logical-pixel the view is magnified by. The atlas bakes at pixel_height * device_scale so
	// glyphs draw 1:1 crisp under the display scaling (never bitmap-upscaled); layout/metrics stay
	// in logical units. device_scale 1.0 = no magnify.
	font(renderer& target, const std::filesystem::path& ttf_path, float pixel_height, float device_scale);

	// The VFS equivalent of the TrueType path constructor: bakes the atlas from TTF bytes already in
	// memory (read from the mounted archive set) rather than a filesystem path. `label` names the face
	// in load logs; the bytes are kept resident so rebake() can re-bake at a new device scale. Same
	// face/size/scale semantics as the path constructor.
	font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
	     float pixel_height, float device_scale);

	// Loads a sprite-font bank from a pak: frame i = character (first_char + i),
	// advances from the original's table (frame width + 1 beyond it); characters
	// without a frame (e.g. space) advance by default_advance.
	font(renderer& target, const std::filesystem::path& pak_path, std::size_t sprite_index,
	     int first_char, std::span<const std::uint8_t> advances, int default_advance);

	// The .hba equivalent of the sprite-font constructor: loads the glyph bank from a mounted archive
	// group ("<prefix>/NN") instead of a loose pak. The archive hands back a decoded RGBA sheet, so this
	// skips the PNG decode. Same bank/glyph semantics as the pak constructor.
	font(renderer& target, const asset_archives& archives, std::string_view prefix, std::size_t sprite_index,
	     int first_char, std::span<const std::uint8_t> advances, int default_advance);

	// Re-bakes a TrueType font's atlas at a new device scale (crisp text after a resolution /
	// fullscreen change), updating this font IN PLACE so existing references stay valid. No-op for
	// sprite fonts (fixed-resolution pixel art that magnifies with the world).
	void rebake(renderer& target, float device_scale);

	// Draws with (x, y) as the TOP-LEFT of the text line.
	void draw_text(renderer& target, std::string_view text, int x, int y, const color& text_color);

	// Draws text scaled by `scale` from its top-left (x, y): glyph sizes, offsets and advances all
	// multiply by scale, and (x, y) are floats so an animated scale stays smooth sub-pixel. For popping
	// text such as a damage number. At scale 1.0 this matches draw_text (modulo the float position).
	void draw_text_scaled(renderer& target, std::string_view text, float x, float y, float scale,
	                      const color& text_color);

	// Like draw_text_scaled but ADDITIVELY blended - the glyphs glow over whatever is beneath them (the
	// vital-bar numbers over the coloured bar). At low intensity this reads as a soft highlight.
	void draw_text_scaled_additive(renderer& target, std::string_view text, float x, float y, float scale,
	                               const color& text_color);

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

	// The logical glyph height this font was baked at (the constructor's pixel_height). 0 for sprite fonts.
	// Used to scale text to an exact pixel size (e.g. 12px bar numbers from the 14px body font).
	[[nodiscard]] float get_pixel_height() const
	{
		return m_pixel_height;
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

	// The single glyph-walk that all the public draw_text* entry points share: positions each glyph in
	// DEVICE pixels (so a line shares one exact baseline and snaps crisp - see draw_text) at the given text
	// scale, drawing additively when `additive` is set. (x, y) is the text top-left in logical units.
	void draw_glyph_run(renderer& target, std::string_view text, float x, float y, float scale,
	                    const color& text_color, bool additive);

	// Shared setup for both sprite-font constructors: uploads the already-decoded RGBA sheet as the atlas
	// and fills the glyph table from the bank's frames (frame i = character first_char + i). source_label
	// is only used for the load-summary log line.
	void init_sprite_font(renderer& target, const std::uint8_t* rgba, int width, int height,
	                      std::span<const hb::shared::pak::sprite_frame> frames, int first_char,
	                      std::span<const std::uint8_t> advances, int default_advance,
	                      std::string_view source_label);

	// Bakes (or re-bakes) the TrueType atlas + metrics at pixel_height * device_scale. Glyph source
	// rects are atlas pixels; offsets/advances/ascent/line height are stored in LOGICAL units
	// (atlas value / device_scale) so layout is scale-independent.
	void bake_truetype(renderer& target, float pixel_height, float device_scale);

	std::unique_ptr<texture> m_atlas;
	std::array<glyph, glyph_count> m_glyphs{};
	float m_ascent = 0.0f;
	int m_line_height = 0;
	// atlas pixels per logical pixel: device_scale for TrueType fonts, 1.0 for sprite fonts (which
	// are fixed-resolution pixel art and block-magnify with the world). draw_text divides source
	// sizes by this so a glyph occupies its logical box while sampling the atlas 1:1.
	float m_atlas_scale = 1.0f;
	// TrueType source kept resident so the atlas can be re-baked at a new device scale; empty for
	// sprite fonts. The face is loaded from the archive VFS, so the bytes are held rather than a path.
	std::vector<std::uint8_t> m_ttf_data;
	std::string m_ttf_label; // face name for load logs (the pak/sprite path or the archive entry name)
	float m_pixel_height = 0.0f;
};

} // namespace hb::client
