#pragma once

#include "font_cache.h" // font_face (which TTF a bound face is cut from)
#include "renderer.h"   // color

#include <string_view>

namespace hb::client
{

	class font;
	struct screen_context;

	// THE ONE TOOLTIP LOOK, shared by every surface that hangs a cursor-anchored strip off the mouse - the
	// item tooltip (inventory bag, Character doll, shop repair) and the spell book's row tooltip. It was the
	// item tooltip's private anonymous namespace until the spell book needed the SAME primitives at the SAME
	// numbers (.claude/design/plans/spells.md 4.28: "the ITEM tooltip's design, not a lookalike"), which is exactly
	// the fourth-caller signal coding_standards.md sect. 14 names: shared helper, not a fourth copy.
	//
	// A tooltip is deliberately minimal: a thin-bordered dark strip (no full panel chrome) with compact text.
	// Sizes are LOGICAL pixels; text is drawn at a post-scale off faces baked at exactly that density
	// (tooltip_style::bind_fonts), so a post-scale above or below 1.0 is equally crisp - it is the atlas density
	// that decides sharpness here, not the direction of the scale.
	namespace tooltip_style
	{

		// The whole tooltip is enlarged by this factor: the original metrics were hard to read at 100% UI scale.
		// EVERY metric that defines the content box moves together - the text post-scales AND the paddings, gaps
		// and column widths - so the block grows uniformly. Scaling only the text would leave the description
		// wrapping in an unchanged column, which makes the tooltip taller and narrower rather than more readable.
		// The two survivors are called out at their own lines below.
		inline constexpr float readability_scale = 1.25f;
		inline constexpr float metric_rounding = 0.5f; // round-to-nearest for the integer metrics below

		// The integer metrics are enlarged at COMPILE time (every result below is a constant), so the enlargement
		// costs nothing per frame and the base value each one came from stays readable in the source.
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
		// NOT enlarged: this is the clearance the CURSOR needs, not a property of the tooltip. Growing it would
		// push the box further from the pointer for no reason and clamp it against the view edge sooner.
		inline constexpr int cursor_offset = 16;
		// NOT enlarged: the radius is chrome, so moving it changes the LOOK rather than the size, and it is the
		// same 4 the settings hint tooltip rounds its identical backing by (content_box.cpp).
		inline constexpr int corner_radius = 4;

		inline constexpr color fill_color{18, 16, 15, 230};        // ~90% opaque dark backing
		inline constexpr color border_color{150, 138, 116, 245};   // thin warm-grey rounded border
		inline constexpr color divider_color{96, 90, 78, 255};     // the rule between the stats and the description
		inline constexpr color name_color{245, 245, 245, 255};     // white name
		inline constexpr color stat_color{200, 200, 205, 255};     // light grey stat rows
		inline constexpr color effect_color{150, 210, 150, 255};   // soft green use-effect line (reads as beneficial)
		inline constexpr color restriction_color{224, 96, 84, 255}; // red: a restriction the current player VIOLATES
		inline constexpr color desc_color{162, 162, 165, 255};     // readable grey description (dark but legible)
		// The emphasis a value woven INTO the description prose carries (.claude/design/plans/spells.md 4.29): the
		// sentence is server-authored text and its numbers are data, so the numbers are lifted out of the body
		// grey rather than the sentence being broken into labelled rows.
		inline constexpr color desc_value_color{232, 224, 205, 255};

		// The ITEM tooltip's three post-scales, off the pinned faces' logical heights. body_bold has a real bold
		// weight, so its hierarchy comes from weight and the three sizes sit close together.
		inline constexpr float item_name_scale = 0.82f * readability_scale; // the name (white, bold): 1.025
		inline constexpr float item_stat_scale = 0.74f * readability_scale; // the stat rows: 0.925
		inline constexpr float item_desc_scale = 0.72f * readability_scale; // the description, smallest: 0.90

		// The SPELL tooltip's, and they deliberately do NOT follow the item scales (4.28). The name is set in a
		// calligraphic face which has no bold and a small x-height, so the hierarchy has to come from SIZE: the
		// name goes well above the item's 1.025 and the body sits at roughly 0.62 of it (1.60 * 0.62 = 0.99).
		inline constexpr float spell_name_scale = 1.60f;
		inline constexpr float spell_body_ratio = 0.62f;
		inline constexpr float spell_stat_scale = spell_name_scale * spell_body_ratio;
		inline constexpr float spell_desc_scale = spell_stat_scale;

		// The three text atlases a tooltip draws with - the same faces and logical sizes as the pinned screen
		// bindings, but each baked at the density its rows are ACTUALLY drawn at.
		struct fonts
		{
			font& name;
			font& stat;
			font& desc;
		};

		// Binds the three, each at the dialog UI scale times that block's own post-scale. A glyph atlas is
		// NEAREST-sampled, so text is only crisp where the bake density equals the draw density: these rows are
		// drawn inside the UI-scale scope AND then post-scaled by draw_text_scaled, so their true draw density is
		// the product - a density no pinned binding covers.
		//
		// The logical HEIGHT stays whatever the pinned faces use (asked of them rather than restated), and the
		// post-scales stay on the draw calls, so every measurement is unchanged: font_cache reports metrics in
		// LOGICAL units and a TrueType advance is exactly linear in the bake size, so the same face at the same
		// logical height measures the same at any density. Only sharpness moves.
		//
		// `name_face` is the ONE binding that differs between the two tooltips: the item's name is body_bold, the
		// spell's is `damage` (black_chancery), per 4.28. Everything else is identical by construction rather
		// than by two files agreeing.
		//
		// Bound in TWO passes deliberately. font_cache::at hands back a reference that only a LATER lookup which
		// MISSES (and evicts) could invalidate; the first pass bakes anything missing, so the second pass is all
		// hits, and a hit never inserts. Nothing here outlives the draw, per font_cache.h.
		[[nodiscard]] fonts bind_fonts(screen_context& ctx, float ui_scale, font_face name_face, float name_scale,
		                               float stat_scale, float desc_scale);

		// A row's display width / height at its post-scale. Shared so the measure pass and the draw pass cannot
		// round differently - the measure decides the box, the draw fills it.
		[[nodiscard]] int scaled_width(font& face, std::string_view text, float scale);
		[[nodiscard]] int scaled_height(font& face, float scale);

	} // namespace tooltip_style
} // namespace hb::client
