#pragma once

#include "inventory_panel.h" // panel_item
#include "renderer.h"        // rect
#include "ui_colors.h"
#include "ui_layout.h"       // row_state
#include "ui_text_memo.h"    // text_memo - the fitted names, measured once per bake

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::client
{

	struct screen_context;
	class font;

	// Draws the item's pack sprite fitted inside `area` (down-only, aspect-kept, centred, unclipped), so an item
	// reads at one size on every surface that lists items (shop, shop confirm, mail, the path dialog).
	// HB-0834 option: `fill` fits the icon to the area's shorter side up as well as down, `opacity` (0..1) fades it. A
	// size off the frame's own resamples through the item atlas's filter (the sharp item upscaler, HB-0396).
	struct icon_options
	{
		bool fill = false;
		float opacity = 1.0f;
	};
	void draw_item_row_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
	                        int wearer_sex, const icon_options& options = {});
	// the frame's own longer side (0 = no art)
	[[nodiscard]] int item_icon_longer_side(screen_context& ctx, const panel_item& item, int wearer_sex);

	// HB-0772: an item stack's count (the bag, mail attachments): the grouped number in the stack ink with the kit drop
	// shadow, its right edge at `right` and its top at `top`, post-scaled by `scale` (1 = the face as baked);
	// `scaled_width` is the run's measured width times `scale`, measured once by the owner. `ink` overrides the stack
	// ink (alchemy's red "short of" count).
	void draw_stack_count(renderer& target, font& face, std::string_view count, float scaled_width, float right,
	                      float top, float scale = 1.0f, const color& ink = ui_colors::stack_count);

	// HB-0629: the kit's item row, lifted from the shop's ware card. One card: the pane box (hover border), the item
	// icon on the left, the localized name on the top line and the "type - sub-type" line under it. The owner draws
	// whatever sits on the right (a price, a count, controls) and says where the name must stop.
	// HB-0896: the card's density. standard is the shop's two-line card (icon, name, type line); compact is a one-line
	// row for a long list (the warehouse): a small icon well, the name centred, nothing else but what the owner draws.
	enum class item_row_density : std::uint8_t
	{
		standard,
		compact,
	};

	class item_row
	{
	public:
		item_row() = default;
		explicit item_row(item_row_density density) : m_density(density) {}

		static constexpr int card_pad = 6;      // padding inside a card
		static constexpr int card_text_top = 6; // the name line, down from the card top
		static constexpr int icon_dim = 40;
		static constexpr int icon_text_gap = 8; // between the icon and the text column
		static constexpr int subtitle_gap = 3;  // between the name and the "type - sub-type" line
		// the compact density: a 24 px icon well in 3 px of padding, so a card is 30 px (the mockup's row)
		static constexpr int compact_card_pad = 3;
		static constexpr int compact_icon_dim = 24;
		static constexpr int compact_icon_text_gap = 7;
		static constexpr int compact_card_height = compact_icon_dim + 2 * compact_card_pad;

		// The card, icon, name (cut with "..." at `name_right`) and subtitle (cut at the card's inner right).
		// `wash` is a list's row state (row_list::state_of): hovered / selected also take the hover border and the
		// row wash. `show_subtitle` = false leaves the second line to the owner (an inputs line), at second_line_top.
		// The compact density draws the icon well and the name (regular face) only: no type line, no stack count; the
		// owner draws the count (or anything else) on the right. `show_subtitle` and `show_stack_count` are ignored.
		// `show_stack_count` draws `item.quantity` (when above 1) on the icon's foot as draw_stack_count does; the
		// text and its width are memoised per (face bake, quantity). The name is the copy's composed one
		// (item_text::instance_name); `name_ink` empty draws it in the copy's own name ink (item_text::copy_name_ink
		// over shop_name: pale tint, HB-0840), a given ink overrides that (a state the row must show, cooking's dim).
		void draw(renderer& target, screen_context& ctx, const rect& card, const panel_item& item, int wearer_sex,
		          bool hovered, int name_right, row_state wash = row_state::normal, bool show_subtitle = true,
		          const std::optional<color>& name_ink = std::nullopt, bool show_stack_count = false) const;

		// where the text column starts, the top line's y, and the card's inner right edge
		[[nodiscard]] static int text_x(const rect& card, item_row_density density = item_row_density::standard)
		{
			return density == item_row_density::compact
			           ? card.x + compact_card_pad + compact_icon_dim + compact_icon_text_gap
			           : card.x + card_pad + icon_dim + icon_text_gap;
		}
		[[nodiscard]] static int text_top(const rect& card) { return card.y + card_text_top; }
		// the second line's y (the subtitle's, or the owner's line in its place), for a name set in `name_font_height`
		[[nodiscard]] static int second_line_top(const rect& card, int name_font_height)
		{
			return text_top(card) + name_font_height + subtitle_gap;
		}
		[[nodiscard]] static int inner_right(const rect& card, item_row_density density = item_row_density::standard)
		{
			return card.x + card.width - (density == item_row_density::compact ? compact_card_pad : card_pad);
		}

		// "Weapon - Dagger" (type + sub-type), or just the one that exists
		[[nodiscard]] static std::string subtitle(const panel_item& item);

	private:
		item_row_density m_density = item_row_density::standard;
		struct count_label
		{
			std::string text;
			int width = 0;
		};
		// `text` cut with a trailing "..." to fit max_width, memoised per (face bake, width, text)
		[[nodiscard]] const std::string& fitted(font& face, std::string_view text, int max_width) const;
		[[nodiscard]] static std::string truncate_ellipsis(font& face, std::string_view text, int max_width);

		static constexpr std::string_view ellipsis = "...";
		static constexpr std::string_view subtitle_separator = " - ";
		static constexpr std::size_t fitted_cache_cap = 512; // past this many the memo starts over
		mutable text_memo<std::string> m_fitted{fitted_cache_cap};
		static constexpr std::size_t count_cache_cap = 64; // a list holds few distinct stack sizes
		mutable text_memo<count_label> m_counts{count_cache_cap}; // the stack count per quantity
		// subtitle() per (item_type, item_sub_type), built once rather than every frame
		[[nodiscard]] const std::string& cached_subtitle(const panel_item& item) const;
		static constexpr int subtitle_key_shift = 16;
		mutable std::unordered_map<std::uint32_t, std::string> m_subtitles;
	};

} // namespace hb::client
