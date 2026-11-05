#pragma once

#include "font_cache.h" // font_face (which TTF a bound face is cut from)
#include "renderer.h"   // color
#include "rich_text.h"  // the sectioned tooltip's description block
#include "ui_colors.h"  // the tooltip inks (tooltip_*)

#include <string>
#include <string_view>
#include <vector>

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

		// the inks are ui_colors::tooltip_* (HB-0618)

		// the item tooltip's post-scales; body_bold has a real bold, so the three sit close together
		inline constexpr float item_name_scale = 0.82f * readability_scale; // the name (white, bold): 1.025
		inline constexpr float item_stat_scale = 0.74f * readability_scale; // the stat rows: 0.925
		inline constexpr float item_desc_scale = 0.72f * readability_scale; // the description, smallest: 0.90

		// the spell tooltip's, apart on purpose (4.28): the calligraphic name has no bold, so hierarchy is size
		inline constexpr float spell_name_scale = 1.60f;
		inline constexpr float spell_body_ratio = 0.62f;
		inline constexpr float spell_stat_scale = spell_name_scale * spell_body_ratio;
		inline constexpr float spell_desc_scale = spell_stat_scale;

		// HB-0872: every tooltip draws inside one of these - the UI scale setting (the dialogs' scale) about the
		// cursor - and the kit's tooltip calls take it, so no tooltip can size itself off another factor. Not
		// nestable (renderer::push_scale_about): one per tooltip pass.
		class scope
		{
		public:
			// the in-game pass: effective_ui_scale(ctx.graphics.ui_scale), about the cursor
			scope(renderer& target, const screen_context& ctx);
			// FRONT-END SCREENS ONLY (the pre-game settings screen): they have no UI scale, so their hints stay 1:1
			// with the panel they describe. Never in game - every in-game tooltip takes the constructor above.
			[[nodiscard]] static scope front_end_screen(renderer& target);
			~scope();

			scope(const scope&) = delete;
			scope& operator=(const scope&) = delete;
			scope(scope&&) = delete;
			scope& operator=(scope&&) = delete;

			// the density tooltip text bakes at, and the factor between the box's logical px and the screen's
			[[nodiscard]] float scale() const { return m_scale; }

		private:
			scope(renderer& target, float scale, bool pushed);

			renderer& m_target;
			float m_scale = 1.0f;
			bool m_pushed = false;
		};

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
		[[nodiscard]] item_fonts bind_item_fonts(screen_context& ctx, const scope& tip);

		// Binds the three at the scope's scale times each block's post-scale (bake density == draw density), in two
		// passes so no lookup evicts a reference already handed out (font_cache.h).
		[[nodiscard]] fonts bind_fonts(screen_context& ctx, const scope& tip, font_face name_face, float name_scale,
		                               float stat_scale, float desc_scale);

		// HB-0618: every tooltip's chrome - the dark backing, an optional header band `band_height` tall inside its top
		// corners with a rule under it, then the thin rounded border - at the tooltip radius
		void draw_box(renderer& target, const rect& box, int band_height = 0);

		// HB-0560: the rule between two sections of a tooltip, `width` wide at (x, y), divider_thickness tall
		void draw_divider(renderer& target, int x, int y, int width);

		// a row's display size at its post-scale, shared so the measure and the draw cannot round differently
		[[nodiscard]] int scaled_width(font& face, std::string_view text, float scale);
		[[nodiscard]] int scaled_height(font& face, float scale);

		// A row authored in lang.json, read as markup (rich_text all_syntax, HB-0481): its width and its draw.
		// Server content (names, descriptions) never comes through here - it stays plain text.
		[[nodiscard]] int template_width(font& face, std::string_view text, float scale);
		void draw_template(renderer& target, font& face, std::string_view text, int x, int y, float scale,
		                   const color& ink);

		// HB-0772: every tooltip's place at the cursor (the item tooltip's anchor): the top-left just past the cursor
		// art, flowing down and right, flipped up / left only at the view's edges, then clamped to the view's
		// pre-image under the scale-about-cursor scope. `held_room` clears a held item's sprite (0 when none).
		struct anchor_point
		{
			int x = 0;
			int y = 0;
		};
		[[nodiscard]] anchor_point cursor_anchor(screen_context& ctx, const scope& tip, int width, int height,
		                                         int view_height, int held_room = 0);

		// HB-0772: the sectioned tooltip a spell row and a status icon share - a name, stat rows, the description under
		// a divider and an optional owner-drawn footer under another. The item tooltip keeps its richer layout B.
		struct stat_line
		{
			std::string text; // a lang.json "Label: value" row (or just the label of a table row); empty = not shown
			color ink = ui_colors::tooltip_stat;
			std::string value; // table format: drawn right-aligned in the row's far column; empty = a plain row
		};
		struct sections
		{
			std::string_view name;            // server content, drawn plain; empty = no name
			color name_ink = ui_colors::tooltip_name; // the name's ink (an item's copy colour, HB-0840)
			std::vector<stat_line> stats;
			color desc_ink = ui_colors::tooltip_desc; // the description's base ink (an effect line reads green)
			rich_text::block desc;          // laid out by the owner with desc_faces, wrapped to desc_wrap
			int footer_width = 0;             // the owner's footer (a price); 0 tall = none
			int footer_height = 0;
		};
		struct section_faces
		{
			font& name;
			float name_scale = 1.0f;
			font& stat;
			float stat_scale = 1.0f;
			rich_text::faces desc;
		};
		// the box's size (x, y 0) for `content`; 0 wide when there is nothing to show
		[[nodiscard]] rect measure_sections(const section_faces& faces, const sections& content);
		// draws the chrome and the sections in `box` (sized by measure_sections); returns the footer's top
		int draw_sections(renderer& target, const section_faces& faces, const sections& content, const rect& box);

	} // namespace tooltip_style
} // namespace hb::client
