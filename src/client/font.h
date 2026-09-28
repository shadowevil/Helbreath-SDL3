#pragma once

#include "renderer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// The word-wrap ALGORITHM, parameterised by how a candidate string is measured. font::wrap_text_hanging
	// is this with the face's own measure_text; the chat surfaces pass a measurer that also counts what an
	// authored ":shortcode:" draws as (emoji_text.h). One algorithm, two measurers - so a line carrying
	// emoji can never wrap by one set of rules and draw by another.
	//
	// `first_width` is the column the FIRST line may take and `continuation_width` every line after it (the
	// hanging indent); pass the same value twice for a plain wrap. Never returns an empty vector.
	template <typename measure_fn>
	[[nodiscard]] std::vector<std::string> wrap_text_measured(std::string_view text, int first_width,
	                                                          int continuation_width, measure_fn measure)
	{
		std::vector<std::string> lines;
		std::string current;
		// a degenerate column would loop forever on the force-break below
		first_width = std::max(first_width, 1);
		continuation_width = std::max(continuation_width, 1);

		// the width the line BEING BUILT may take: the first line's until one has been emitted
		const auto line_width = [&]() { return lines.empty() ? first_width : continuation_width; };

		// Starts a line with `candidate`, FORCE-BREAKING it at the column edge for as long as it is wider
		// than the line will take - a single word wider than the whole column has nowhere else to break -
		// and leaves the remainder as the line being built.
		//
		// It is a helper rather than an inline loop because only ONE of the two paths below ran it: a word
		// too wide for a whole line escaped the break entirely whenever it was not the first word of its
		// line, so "look at this <120 chars>" emitted one row nearly three times the column's width. Both
		// paths go through here.
		const auto place = [&](std::string candidate)
		{
			while (measure(std::string_view(candidate)) > line_width() && candidate.size() > 1)
			{
				const int width = line_width();
				std::size_t cut = candidate.size() - 1;
				while (cut > 1 && measure(std::string_view(candidate).substr(0, cut)) > width)
				{
					--cut;
				}
				lines.push_back(candidate.substr(0, cut));
				candidate = candidate.substr(cut);
			}
			current = std::move(candidate);
		};

		std::size_t position = 0;
		while (position < text.size())
		{
			// take the next word (or run of spaces collapses to the break)
			std::size_t word_end = text.find(' ', position);
			if (word_end == std::string_view::npos)
			{
				word_end = text.size();
			}
			const std::string_view word = text.substr(position, word_end - position);
			position = (word_end < text.size()) ? word_end + 1 : word_end;

			std::string candidate = current.empty() ? std::string(word) : current + " " + std::string(word);
			if (measure(std::string_view(candidate)) <= line_width() || current.empty())
			{
				place(std::move(candidate));
			}
			else
			{
				// the word does not fit beside what is already there: close this line and start the next one
				// with the word alone - which may itself be wider than a whole line
				lines.push_back(std::move(current));
				current.clear();
				place(std::string(word));
			}
		}
		lines.push_back(std::move(current));
		return lines;
	}

	// A glyph-atlas font: a TrueType face baked at one pixel size. Glyphs are white-on-
	// transparent; draw_text tints them, so one atlas serves every text color. Sizes are
	// minted and re-baked through font_cache, never constructed per surface.
	class font
	{
	public:
		// Which rasterizer a SPARSE-codepoint face bakes with. Both bake an explicit codepoint list
		// rather than a contiguous range, but the two produce fundamentally different atlases:
		//   icon  - monochrome outlines -> a white-glyph-plus-alpha atlas, TINTED at draw time, so one
		//           atlas serves every colour (exactly like the text faces).
		//   emoji - COLRv0/v1 layered colour glyphs (colr_truetype) -> a FULL-COLOUR atlas that must
		//           never be tinted: an emoji carries its own colours and recolouring it is meaningless.
		enum class sparse_face
		{
			icon,
			emoji,
		};

		// A font is ONE face at ONE size. Nothing constructs these directly any more: font_cache owns the
		// faces and bakes a size on demand, so a caller asks for the size it wants rather than being handed
		// whichever fixed size was built at boot (font_cache.h).
		//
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

		// A SPARSE face (icon or emoji): bakes ONLY the codepoints listed, not a contiguous range. Both
		// kinds of face scatter their glyphs across thousands of slots - an icon font through the Private
		// Use Area, an emoji font across the whole astral plane - so the ASCII-style range bake would
		// either miss them or bake an enormous atlas of glyphs nothing draws. Use draw_icon/measure_icon
		// or draw_emoji/measure_emoji, which take a codepoint directly: neither is ever text, so neither
		// appears in a string literal and the ASCII-only source rule is untouched. See sparse_face for
		// what the two bakes differ in.
		font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
		     float pixel_height, float device_scale, std::span<const int> codepoints,
		     sparse_face kind = sparse_face::icon);

		// Re-bakes the atlas at a new device scale (crisp text after a resolution / fullscreen change),
		// updating this font IN PLACE so existing references stay valid.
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

		// The same three-pass shadow at an arbitrary text SCALE and float position - what world-anchored text
		// needs, where the scale is the world's own (a nameplate or a say bubble shrinks with the sprite it
		// belongs to as the camera zooms out). At scale 1.0 on whole coordinates this is draw_text_shadowed.
		//
		// The shadow keeps its ONE-LOGICAL-PIXEL offset at every scale on purpose. It is a legibility lift off
		// whatever world pixels lie beneath the glyph, not a measurement of anything in the world, and scaling
		// it with the text would round it to nothing at the far zoom - exactly where the text is smallest and
		// needs it most.
		void draw_text_scaled_shadowed(renderer& target, std::string_view text, float x, float y, float scale,
		                               const color& text_color, const color& shadow_color);

		// Centers one line inside [left, left + width) - the x math every centered
		// label shares: left + (width - measured) / 2.
		void draw_text_centered(renderer& target, std::string_view text, int left, int width, int y,
		                        const color& text_color);

		// Word-wraps and draws every line centered inside the column, top to bottom.
		void draw_wrapped_centered(renderer& target, std::string_view text, int left, int width,
		                           int top, int line_height, const color& text_color);

		// Draws one icon glyph, (x, y) being the top-left of its line box, tinted like text. No-op when
		// this face does not carry the codepoint - a missing icon leaves a gap rather than a wrong glyph.
		void draw_icon(renderer& target, int codepoint, int x, int y, const color& icon_color);
		// The same glyph at an arbitrary SCALE and float position: every offset, the ascent and the box all
		// multiply by scale, so it rides a scaled run (a say bubble at the world's scale) instead of standing
		// at full size in the middle of one. At scale 1.0 on whole coordinates this is draw_icon.
		void draw_icon_scaled(renderer& target, int codepoint, float x, float y, float scale,
		                      const color& icon_color);
		// The advance width of one icon glyph in LOGICAL px, 0 when this face does not carry it.
		[[nodiscard]] int measure_icon(int codepoint) const;

		// Draws one COLOUR emoji glyph, (x, y) being the top-left of its line box. Takes no colour on
		// purpose: the glyph is a painted, multi-layer image with its own palette, so there is nothing
		// sensible to tint it with - see sparse_face. `alpha` fades the whole glyph (255 = opaque) for
		// the cases a caller genuinely needs, such as a fading notice. No-op when this face does not
		// carry the codepoint.
		void draw_emoji(renderer& target, int codepoint, int x, int y, std::uint8_t alpha = 255);
		// The same colour glyph at an arbitrary SCALE and float position, for a scaled run (a say bubble drawn
		// at the world's own scale). At scale 1.0 on whole coordinates this is draw_emoji.
		void draw_emoji_scaled(renderer& target, int codepoint, float x, float y, float scale,
		                       std::uint8_t alpha = 255);
		// The advance width of one emoji glyph in LOGICAL px, 0 when this face does not carry it.
		[[nodiscard]] int measure_emoji(int codepoint) const;

		[[nodiscard]] int measure_text(std::string_view text) const;

		// Word-wraps text to fit max_width: breaks at spaces, force-breaks words wider
		// than a full line. Never returns an empty vector.
		[[nodiscard]] std::vector<std::string> wrap_text(std::string_view text, int max_width) const;

		// The same wrap with a HANGING INDENT: the first line gets first_width, every continuation line
		// gets continuation_width (the caller then draws rows 1..n indented by the difference). The chat
		// log needs this as a SECURITY control rather than as typography - a continuation row starting at
		// column zero can be crafted to read as a fresh "[Name]:" line from another player, so only a
		// message's first row may touch the left edge (.claude/design/plans/completed/chat_system.md).
		[[nodiscard]] std::vector<std::string> wrap_text_hanging(std::string_view text, int first_width,
		                                                         int continuation_width) const;

		[[nodiscard]] int get_line_height() const
		{
			return m_line_height;
		}

		// The logical glyph height this font was baked at (the constructor's pixel_height).
		// Used to scale text to an exact pixel size (e.g. 12px bar numbers from the 14px body font).
		[[nodiscard]] float get_pixel_height() const
		{
			return m_pixel_height;
		}

		// The atlas texture's size in bytes (width * height * 4 RGBA), 0 before any bake. This is what a
		// baked size COSTS, which is what font_cache reports per bake and sums to answer how much memory
		// the cached set is holding (coding_standards.md 14).
		[[nodiscard]] std::size_t atlas_bytes() const
		{
			return m_atlas_bytes;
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

		// Bakes (or re-bakes) the TrueType atlas + metrics at pixel_height * device_scale. Glyph source
		// rects are atlas pixels; offsets/advances/ascent/line height are stored in LOGICAL units
		// (atlas value / device_scale) so layout is scale-independent.
		void bake_truetype(renderer& target, float pixel_height, float device_scale);

		// Bakes (or re-bakes) the sparse ICON set via the packing API, which - unlike the range bake -
		// accepts an explicit codepoint array. Same logical-unit convention as bake_truetype.
		void bake_icons(renderer& target, float pixel_height, float device_scale);

		// Bakes (or re-bakes) the sparse COLOUR EMOJI set. stb's packer only rasterizes monochrome
		// coverage, so this rasterizes each glyph itself through colr_truetype and shelf-packs the
		// results into one full-colour atlas. Same logical-unit convention as bake_truetype.
		void bake_emoji(renderer& target, float pixel_height, float device_scale);

		// The sparse (icon or emoji) glyph for a codepoint, or nullptr when this face does not carry it.
		[[nodiscard]] const glyph* find_sparse(int codepoint) const;

		std::unique_ptr<texture> m_atlas;
		std::array<glyph, glyph_count> m_glyphs{};
		// A sparse face's codepoints (SORTED) and their glyphs, parallel. Empty for a normal text face,
		// which is also what tells rebake which bake path to re-run.
		std::vector<int> m_sparse_codepoints;
		std::vector<glyph> m_sparse_glyphs;
		sparse_face m_sparse_face = sparse_face::icon; // which rasterizer built m_sparse_glyphs
		float m_ascent = 0.0f;
		int m_line_height = 0;
		// atlas pixels per logical pixel (the device scale the atlas was baked at). draw_text divides
		// source sizes by this so a glyph occupies its logical box while sampling the atlas 1:1.
		float m_atlas_scale = 1.0f;
		// TrueType source kept resident so the atlas can be re-baked at a new device scale. The face is
		// loaded from the archive VFS, so the bytes are held rather than a path.
		std::vector<std::uint8_t> m_ttf_data;
		std::string m_ttf_label; // face name for load logs (the archive entry name)
		float m_pixel_height = 0.0f;
		std::size_t m_atlas_bytes = 0; // the committed atlas's RGBA byte size - see atlas_bytes()
	};

} // namespace hb::client
