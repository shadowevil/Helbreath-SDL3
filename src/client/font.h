#pragma once

#include "renderer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// The one word-wrap algorithm, parameterised by the measurer (plain text, or emoji-aware for chat).
	// `first_width` is the first line's column, `continuation_width` every later line's. Never empty.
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

		// Starts a line with `candidate`, force-breaking it at the column edge while it is too wide. Both
		// paths below go through here, so an over-wide word is broken wherever it falls.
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

	// A glyph-atlas font: a TrueType face baked at one pixel size, white glyphs tinted at draw time. Sizes are
	// minted and re-baked through font_cache, never constructed per surface.
	class font
	{
	public:
		// The rasterizer of a SPARSE (explicit codepoint list) face: `icon` bakes monochrome glyphs tinted at
		// draw time; `emoji` bakes full-colour COLR glyphs that are never tinted.
		enum class sparse_face
		{
			icon,
			emoji,
		};

		// When a constructor rasterizes the atlas: at once, or on the first draw / measure that needs it.
		enum class bake_mode
		{
			now,
			on_first_use,
		};

		// One face at one size. pixel_height is the LOGICAL glyph height; the atlas bakes at pixel_height *
		// device_scale so glyphs draw 1:1 crisp, while metrics stay logical.
		font(renderer& target, const std::filesystem::path& ttf_path, float pixel_height, float device_scale);

		// The same, from TTF bytes already in memory (the archive set); `label` names the face in logs.
		font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
		     float pixel_height, float device_scale, bake_mode mode = bake_mode::now);

		// A SPARSE face (icon or emoji): bakes only the listed codepoints, drawn by codepoint through
		// draw_icon / draw_emoji.
		font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
		     float pixel_height, float device_scale, std::span<const int> codepoints,
		     sparse_face kind = sparse_face::icon, bake_mode mode = bake_mode::now);

		// Re-bakes the atlas at a new device scale (crisp text after a resolution / fullscreen change),
		// updating this font IN PLACE so existing references stay valid.
		void rebake(renderer& target, float device_scale) const;
		// The same re-bake, deferred to the next draw or measure that needs the atlas (HB-0387): a font that is
		// never drawn again at this scale never pays for it. Repeated calls keep only the latest scale.
		void rebake_on_use(renderer& target, float device_scale);
		// The kit's measure-once key (HB-0620): unique to this font AND its current bake, process-wide. Every
		// (re)bake and every new font takes a fresh value, so a width cached under (face, generation) can never be
		// reused after a re-bake in place or for a different font minted at a freed font's address.
		[[nodiscard]] std::uint64_t generation() const { return m_generation; }
		// Called after each deferred bake with whether it succeeded and its wall time, so the owner can report a
		// costly one and re-key a failed one.
		void set_bake_observer(std::function<void(bool, double)> observer);

		// Draws with (x, y) as the TOP-LEFT of the text line.
		void draw_text(renderer& target, std::string_view text, int x, int y, const color& text_color);

		// Draws the run 1:1 in the TARGET's own pixels (an output-space overlay): every atlas texel lands on one whole
		// pixel, unscaled, from an integer top-left. For a face baked at exactly its on-screen pixel size (HB-0352).
		void draw_text_pixels(renderer& target, std::string_view text, int x, int y, const color& text_color);
		// The kit's three-pass drop shadow in the same pixel space, each pass `shadow_step` whole pixels out (HB-0772).
		void draw_text_pixels_shadowed(renderer& target, std::string_view text, int x, int y, const color& text_color,
		                               const color& shadow_color, int shadow_step);

		// The run's line height in ATLAS pixels: the pixel height a draw_text_pixels line covers.
		[[nodiscard]] int line_height_pixels() const;

		// Draws text scaled by `scale` from a float top-left, so an animated scale stays smooth.
		void draw_text_scaled(renderer& target, std::string_view text, float x, float y, float scale,
		                      const color& text_color);

		// Like draw_text_scaled but ADDITIVELY blended, so the glyphs glow over what is beneath them.
		void draw_text_scaled_additive(renderer& target, std::string_view text, float x, float y, float scale,
		                               const color& text_color);

		// The original's three-pass drop shadow (PutString cBGtype 1): shadow at (0,+1), (+1,+1), (+1,0).
		void draw_text_shadowed(renderer& target, std::string_view text, int x, int y,
		                        const color& text_color, const color& shadow_color);

		// The same shadow at a text scale and float position (world-anchored text). The offset stays one
		// logical pixel at every scale: scaled, it would round away where the text is smallest.
		void draw_text_scaled_shadowed(renderer& target, std::string_view text, float x, float y, float scale,
		                               const color& text_color, const color& shadow_color);

		// A synthetic style for a face that lacks the real one (HB-0481/HB-0484), baked from the OUTLINES so it is
		// anti-aliased like the regular face: `embolden` widens every glyph by one stroke, `slant` shears the outline
		// (x shifts by slant per px above mid-ascent). Each style is its own atlas, baked on first use.
		struct synthetic_style
		{
			bool embolden = false;
			float slant = 0.0f;
		};
		// The shadowed draw in a synthetic style, from that style's atlas (baked here on first use).
		void draw_text_styled(renderer& target, std::string_view text, float x, float y, float scale,
		                      const color& text_color, const color& shadow_color, synthetic_style style);
		// A text rule across `width` logical px of a run drawn at (x, y): an underline a stroke under the baseline, or a
		// strike through the middle of the x-height. One stroke thick at any size, snapped to window pixels like the
		// glyphs, and shifted with the oblique glyphs by `slant`. A face without a solid texel (icon, emoji) draws
		// nothing.
		enum class rule_kind : std::uint8_t
		{
			underline,
			strike,
		};
		void draw_rule(renderer& target, rule_kind kind, float x, float y, float width, float scale,
		               const color& rule_color, float slant);
		// measure_text in a style: an emboldened glyph advances one stroke further; a slant leans, it never advances.
		[[nodiscard]] int measure_text_styled(std::string_view text, synthetic_style style) const;

		// Centers one line inside [left, left + width).
		void draw_text_centered(renderer& target, std::string_view text, int left, int width, int y,
		                        const color& text_color);

		// Word-wraps and draws every line centered inside the column, top to bottom.
		void draw_wrapped_centered(renderer& target, std::string_view text, int left, int width,
		                           int top, int line_height, const color& text_color);

		// Draws one icon glyph at the top-left of its line box, tinted; a missing codepoint leaves a gap.
		void draw_icon(renderer& target, int codepoint, int x, int y, const color& icon_color);
		// The same glyph at a scale and float position, so it rides a scaled run.
		void draw_icon_scaled(renderer& target, int codepoint, float x, float y, float scale,
		                      const color& icon_color);
		// The advance width of one icon glyph in LOGICAL px, 0 when this face does not carry it.
		[[nodiscard]] int measure_icon(int codepoint) const;

		// Draws one COLOUR emoji glyph, never tinted; `alpha` only fades it. No-op for a missing codepoint.
		void draw_emoji(renderer& target, int codepoint, int x, int y, std::uint8_t alpha = channel_max);
		// The same colour glyph at a scale and float position, for a scaled run.
		void draw_emoji_scaled(renderer& target, int codepoint, float x, float y, float scale,
		                       std::uint8_t alpha = channel_max);
		// The advance width of one emoji glyph in LOGICAL px, 0 when this face does not carry it.
		[[nodiscard]] int measure_emoji(int codepoint) const;

		[[nodiscard]] int measure_text(std::string_view text) const;
		// The width a draw_text of `text` covers on `target` NOW, in logical px: inside a UI-scale scope the run is
		// scaled to a snapped pixel height, which can make it wider than measure_text (HB-0297). Right-align with it.
		[[nodiscard]] int measure_text_drawn(const renderer& target, std::string_view text) const;

		// Word-wraps text to fit max_width. Never returns an empty vector.
		[[nodiscard]] std::vector<std::string> wrap_text(std::string_view text, int max_width) const;

		// The same wrap with a HANGING INDENT. For chat it is a security control: a continuation row at
		// column zero could be crafted to read as another player's line (plans/completed/chat_system.md).
		[[nodiscard]] std::vector<std::string> wrap_text_hanging(std::string_view text, int first_width,
		                                                         int continuation_width) const;

		[[nodiscard]] int get_line_height() const
		{
			bake_if_pending();
			return m_line_height;
		}

		// The logical distance from a line's top to its baseline, where glyphs without descenders end.
		[[nodiscard]] float get_ascent() const
		{
			bake_if_pending();
			return m_ascent;
		}

		// The logical glyph height this font was baked at (the constructor's pixel_height).
		[[nodiscard]] float get_pixel_height() const
		{
			return m_pixel_height;
		}

		// The regular atlas's RGBA byte size, 0 before any bake - what font_cache reports a bake cost. A style atlas
		// reports its own cost when it is baked.
		[[nodiscard]] std::size_t atlas_bytes() const
		{
			return m_atlas_bytes;
		}

	private:
		struct glyph
		{
			rect source;
			float x_offset = 0.0f;
			float y_offset = 0.0f; // relative to the baseline
			float advance = 0.0f;
		};

		// One rasterized colour glyph, held until the whole emoji set is known and the atlas can be sized.
		struct rasterized_glyph
		{
			std::vector<std::uint8_t> rgba; // straight (NOT premultiplied) RGBA, tightly packed
			int width = 0;
			int height = 0;
			int x_offset = 0; // left edge relative to the pen, in atlas px
			int y_offset = 0; // top edge relative to the BASELINE, y down, in atlas px (stb's convention)
			float advance = 0.0f;
		};

		// the baked text range
		static constexpr int first_glyph = 32; // space
		static constexpr int glyph_count = 95; // ASCII 32..126
		static constexpr int ttf_face_index = 0; // the first face in the TTF file

		// One style's baked glyphs (bold, italic, bold italic), drawn instead of the regular set.
		struct glyph_set
		{
			std::unique_ptr<texture> atlas;
			std::array<glyph, glyph_count> glyphs{};
			rect solid_source{};
		};

		// text atlas sizing: good up to a ~40px bake over 95 glyphs, grown proportionally above that
		static constexpr int base_atlas_width = 512;
		static constexpr int base_atlas_height = 256;
		static constexpr float base_atlas_pixel_height = 40.0f;

		// sparse atlas sizing: a grid of em-sized cells with slack, rounded up to a power of two
		static constexpr int min_sparse_atlas_side = 64;
		static constexpr int max_icon_atlas_side = 4096;
		static constexpr int icon_cell_padding = 2;  // px of slack per cell edge
		static constexpr int icon_atlas_slack = 2;   // pack loosely rather than fail a tight fit
		static constexpr int icon_atlas_padding = 1; // stbtt_PackBegin's inter-glyph padding
		static constexpr int icon_pack_ranges = 1;   // the one explicit-codepoint range
		static constexpr int emoji_glyph_gutter = 1; // transparent px so a NEAREST sample never picks a neighbour
		// every glyph atlas samples NEAREST; the UI anti-aliasing (HB-0396) may still ease one drawn off its bake size
		static constexpr bool atlas_sampled_linear = false;

		// the three-pass drop shadow's reach, in logical pixels
		static constexpr float shadow_offset_pixels = 1.0f;
		// a solid block baked under the glyphs for rules; its centre texel is sampled, so NEAREST never meets an edge
		static constexpr int solid_block_side = 3;
		// a stroke (a rule's thickness, a bold glyph's widening) is this share of the pixel height, in whole px,
		// never under one
		static constexpr float stroke_height_share = 1.0f / 16.0f;
		static constexpr float min_stroke_pixels = 1.0f;
		// the rendered stroke in whole window px (a rule's thickness)
		[[nodiscard]] float stroke_window(float font_to_window) const;
		// the baked stroke in whole atlas px (a bold glyph's widening)
		[[nodiscard]] int stroke_atlas() const;
		// the synthetic slant shears about this share of the ascent above the baseline, so the lean splits evenly
		// between the gaps either side of a slanted word
		static constexpr float slant_pivot_share = 0.5f;
		// the style bake: stb's own curve flatness, a transparent gutter between glyphs, the style slots
		static constexpr float outline_flatness_pixels = 0.35f;
		static constexpr int style_glyph_gutter = 1;
		static constexpr std::size_t style_slots = 3; // bold, italic, bold italic
		// a style bake slower than this reports its cost (a derived bake reports only when costly)
		static constexpr double costly_style_bake_ms = 33.0;

		// pixel values
		static constexpr std::uint8_t channel_max = 255;
		static constexpr std::size_t colour_channels = 3; // RGB before the alpha
		static constexpr std::size_t alpha_channel = 3;   // RGBA byte offset of the alpha

		// Runs the deferred bake, if one is owed. Every path that reads the atlas or its metrics calls this first,
		// which is why the baked state below is mutable.
		void bake_if_pending() const
		{
			if (m_bake_pending)
			{
				bake_pending();
			}
		}
		void bake_pending() const;
		// Parses the face tables as a bake would, throwing on corrupt bytes; a deferred font calls it up front.
		void validate_face() const;

		// nullptr for characters outside the baked range (drawing skips them)
		[[nodiscard]] const glyph* find_glyph(int character) const
		{
			bake_if_pending();
			if (character < first_glyph || character > first_glyph + glyph_count - 1)
			{
				return nullptr;
			}
			return &m_glyphs[static_cast<std::size_t>(character - first_glyph)];
		}

		// The summed glyph advances of `text` in logical px, unrounded.
		[[nodiscard]] float run_advance(std::string_view text) const;
		// Window px per logical font unit for a run drawn at `scale` on `target`: inside a UI-scale scope the font's
		// pixel height snaps to the nearest half/whole window pixel and the whole run scales with it.
		[[nodiscard]] float run_font_to_window(const renderer& target, float scale) const;

		// The glyph walk every draw_text* shares: positions in DEVICE pixels off one shared baseline, so a
		// line snaps crisp. (x, y) is the text top-left in logical units. Appends one quad per inked glyph to `out`
		// and draws nothing; `style` takes a style's glyphs instead of the regular ones.
		void append_glyph_run(renderer& target, std::string_view text, float x, float y, float scale,
		                      const color& text_color, const glyph_set* style, std::vector<text_quad>& out);
		// The 1:1 pixel walk draw_text_pixels* share: one quad per inked glyph from an integer top-left.
		void append_pixel_run(std::string_view text, int x, int y, const color& text_color,
		                      std::vector<text_quad>& out) const;

		// The original's three shadow passes (Game.cpp::PutString, cBGtype 1), one logical pixel at any scale,
		// appended in their drawing order.
		void append_shadow_passes(renderer& target, std::string_view text, float x, float y, float scale,
		                          const color& shadow_color, const glyph_set* style, std::vector<text_quad>& out);

		// Draws `text` in ONE batch (HB-0685): the shadow passes first when `shadow_color` is given, then the run,
		// from the regular atlas or `style`'s; `additive` blends the batch additively.
		void draw_run(renderer& target, std::string_view text, float x, float y, float scale, const color& text_color,
		              const color* shadow_color, bool additive, const glyph_set* style = nullptr);

		// The style's atlas, baked on first use; nullptr for the regular style or a face that cannot bake one.
		[[nodiscard]] const glyph_set* style_set(renderer& target, synthetic_style style);
		// Bakes a style from the outlines at the regular atlas's density: sheared by `slant`, widened when `bold`.
		[[nodiscard]] std::unique_ptr<glyph_set> bake_style(renderer& target, bool bold, float slant) const;

		// Bakes (or re-bakes) at pixel_height * device_scale: glyph sources in atlas pixels, metrics logical.
		void bake_truetype(renderer& target, float pixel_height, float device_scale) const;
		// The sparse ICON set, via stb's packer, which takes an explicit codepoint list.
		void bake_icons(renderer& target, float pixel_height, float device_scale) const;
		// The sparse COLOUR EMOJI set: rasterized through colr_truetype and shelf-packed into one atlas.
		void bake_emoji(renderer& target, float pixel_height, float device_scale) const;

		// Commits the logical ascent, line height and atlas scale after a bake, the atlas scale last.
		void commit_line_metrics(int ascent, int descent, int line_gap, float font_scale, float device_scale) const;

		// The sparse (icon or emoji) glyph for a codepoint, or nullptr when this face does not carry it.
		[[nodiscard]] const glyph* find_sparse(int codepoint) const;

		[[nodiscard]] static std::vector<std::uint8_t> read_file(const std::filesystem::path& path);
		// Expands an alpha coverage bitmap to white RGBA, so one atlas serves every tint.
		[[nodiscard]] static std::vector<std::uint8_t> white_rgba_from_alpha(const std::vector<std::uint8_t>& alpha);

		mutable std::unique_ptr<texture> m_atlas;
		mutable std::array<glyph, glyph_count> m_glyphs{};
		// a sparse face's codepoints (SORTED) and their glyphs, parallel; empty for a text face
		std::vector<int> m_sparse_codepoints;
		mutable std::vector<glyph> m_sparse_glyphs;
		sparse_face m_sparse_face = sparse_face::icon; // which rasterizer built m_sparse_glyphs
		mutable float m_ascent = 0.0f;
		mutable float m_x_height = 0.0f;  // logical height of a lowercase 'x' above the baseline (the strike's middle)
		mutable rect m_solid_source{};    // a solid texel in the atlas, for rules; empty when there is none
		mutable int m_line_height = 0;
		mutable float m_atlas_scale = 1.0f; // atlas pixels per logical pixel (the device scale baked at)
		// the TTF bytes, kept resident for re-bakes at a new device scale
		mutable bool m_bake_pending = false;       // a bake is owed at m_pending_scale (rebake_on_use)
		[[nodiscard]] static std::uint64_t next_generation();
		mutable std::uint64_t m_generation = next_generation(); // see generation()
		renderer* m_bake_target = nullptr; // the renderer to bake into; it outlives every font
		float m_pending_scale = 1.0f;
		std::function<void(bool, double)> m_bake_observer;
		std::vector<std::uint8_t> m_ttf_data;
		std::string m_ttf_label; // face name for load logs (the archive entry name)
		float m_pixel_height = 0.0f;
		mutable std::size_t m_atlas_bytes = 0; // the committed atlas's RGBA byte size - see atlas_bytes()
		// the style atlases, baked on first use and dropped on a re-bake; the slant each was attempted at (empty =
		// never tried, so a failed bake is not retried every frame)
		mutable std::array<std::unique_ptr<glyph_set>, style_slots> m_styles;
		mutable std::array<std::optional<float>, style_slots> m_style_slants{};
	};

} // namespace hb::client
