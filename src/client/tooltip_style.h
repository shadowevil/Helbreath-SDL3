#pragma once

#include "font_cache.h" // font_face (which TTF a bound face is cut from)
#include "renderer.h"   // color

#include <string_view>

namespace hb::client
{

	class font;
	struct screen_context;

	// The one tooltip look, shared by every cursor-anchored strip (item, spell book row, status icon; spells.md
	// 4.28): a thin-bordered dark strip, logical px, text post-scaled off faces baked at that density.
	namespace tooltip_style
	{

		// the whole content box is enlarged by this - text, paddings, gaps and columns together, so it grows
		// uniformly rather than wrapping taller and narrower; the two exceptions say so at their lines
		inline constexpr float readability_scale = 1.25f;
		inline constexpr float metric_rounding = 0.5f; // round-to-nearest for the integer metrics below

		// enlarged at compile time, so the base value each metric came from stays readable here
		[[nodiscard]] constexpr int enlarged_metric(int base)
		{
			return static_cast<int>(static_cast<float>(base) * readability_scale + metric_rounding);
		}

		inline constexpr int pad_x = enlarged_metric(8);               // horizontal inner padding: 10
		inline constexpr int pad_y = enlarged_metric(6);               // vertical inner padding (top + bottom): 8
		inline constexpr int section_gap = enlarged_metric(4);         // gap between name / stats / description: 5
		inline constexpr int stat_gap = enlarged_metric(16);           // min gap left column to right column: 20
		inline constexpr int desc_wrap = enlarged_metric(170);         // description column width (logical px): 213
		inline constexpr int max_content_width = enlarged_metric(240); // overall content cap (logical px): 300
		inline constexpr int cursor_offset = 16; // not enlarged: the clearance the cursor needs, not tooltip size
		inline constexpr int divider_thickness = 1; // the rule between the stats and the description
		// the item tooltip's layout B (HB-0493): the set pieces' indent, and the extra room a HELD item's sprite
		// needs so the box never covers it (the sprite is centred on the cursor). The clearance is not enlarged:
		// like cursor_offset it measures the sprite, which readability_scale does not grow
		inline constexpr int piece_indent = enlarged_metric(10);
		inline constexpr int held_item_clearance = 28;
		// the few px left between the cursor art (or a held sprite) and the item tooltip's edge
		inline constexpr int cursor_art_gap = 3;
		inline constexpr int band_rule_thickness = 1; // the line under the header band

		inline constexpr color fill_color{18, 16, 15, 230};        // ~90% opaque dark backing
		inline constexpr color border_color{150, 138, 116, 245};   // thin warm-grey rounded border
		inline constexpr color divider_color{96, 90, 78, 255};     // the rule between the stats and the description
		inline constexpr color name_color{245, 245, 245, 255};     // white name
		inline constexpr color stat_color{200, 200, 205, 255};     // light grey stat rows
		inline constexpr color effect_color{150, 210, 150, 255};   // soft green use-effect line (reads as beneficial)
		// a restriction the current player VIOLATES draws ui_colors::requirement_unmet instead (the one shared red)
		inline constexpr color desc_color{162, 162, 165, 255};     // readable grey description (dark but legible)
		// the item tooltip's layout B (HB-0493, the approved mockup's palette): the header band and its sub line,
		// a grid label, a piece or step not reached yet, and the faint italic description that closes it
		inline constexpr color band_color{35, 31, 24, 240};
		inline constexpr color accent_color{201, 164, 106, 255};
		inline constexpr color label_color{162, 162, 165, 255};
		inline constexpr color dim_color{110, 106, 98, 255};
		inline constexpr color faint_color{125, 119, 104, 255};
		// a value woven into the description prose is lifted out of the body grey by the "value" named colour in
		// data/text_colors.json (spells.md 4.29, HB-0481)

		// the item tooltip's post-scales; body_bold has a real bold, so the three sit close together
		inline constexpr float item_name_scale = 0.82f * readability_scale; // the name (white, bold): 1.025
		inline constexpr float item_stat_scale = 0.74f * readability_scale; // the stat rows: 0.925
		inline constexpr float item_desc_scale = 0.72f * readability_scale; // the description, smallest: 0.90

		// the spell tooltip's, apart on purpose (4.28): the calligraphic name has no bold, so hierarchy is size
		inline constexpr float spell_name_scale = 1.60f;
		inline constexpr float spell_body_ratio = 0.62f;
		inline constexpr float spell_stat_scale = spell_name_scale * spell_body_ratio;
		inline constexpr float spell_desc_scale = spell_stat_scale;

		// the three text atlases a tooltip draws with, each baked at the density its rows are drawn at
		struct fonts
		{
			font& name;
			font& stat;
			font& desc;
		};

		// the item tooltip's faces: the three above plus the stat rows' real bold (their bold figures) and the icon
		// face the set block's tick comes from
		struct item_fonts
		{
			font& name;
			font& stat;
			font& stat_bold;
			font& desc;
			font& icons;
		};

		// The item tooltip's binding, in the same two passes as bind_fonts.
		[[nodiscard]] item_fonts bind_item_fonts(screen_context& ctx, float ui_scale);

		// Binds the three at ui_scale times each block's post-scale (bake density == draw density), in two
		// passes so no lookup evicts a reference already handed out (font_cache.h).
		[[nodiscard]] fonts bind_fonts(screen_context& ctx, float ui_scale, font_face name_face, float name_scale,
		                               float stat_scale, float desc_scale);

		// a row's display size at its post-scale, shared so the measure and the draw cannot round differently
		[[nodiscard]] int scaled_width(font& face, std::string_view text, float scale);
		[[nodiscard]] int scaled_height(font& face, float scale);

		// A row authored in lang.json, read as markup (rich_text all_syntax, HB-0481): its width and its draw.
		// Server content (names, descriptions) never comes through here - it stays plain text.
		[[nodiscard]] int template_width(font& face, std::string_view text, float scale);
		void draw_template(renderer& target, font& face, std::string_view text, int x, int y, float scale,
		                   const color& ink);

	} // namespace tooltip_style
} // namespace hb::client
