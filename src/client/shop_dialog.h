#pragma once

#include "content_box.h"      // kit_button
#include "dialog.h"           // dialog base + dropdown (via ui_controls.h)
#include "drag_payload.h"     // drag_payload + drag_source_kind (the Sell tab's drop gate)
#include "inventory_panel.h"  // panel_item (the shared item-surface unit) + render_item_tooltip
#include "item_drop_target.h" // the Sell tab opts INTO receiving a dropped bag item (-> sell)
#include "ui_layout.h"        // row_list - the Buy and Sell card lists
#include "ui_stepper.h"       // kit_stepper - a Buy ware's quantity
#include "ui_text_memo.h"     // text_memo - the card names and price widths, measured once per bake

#include "shared/game/shop.h" // the shared economy rules (buy-back markup, repair formula, pool cap)
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	struct screen_context;
	class font;
	class text_box;

	// One item cost of a ware (HB-0506): the currency item (icon + name from the items cache), the amount per unit
	// and how many of it the bag holds (red when the held count cannot cover the quantity).
	struct shop_cost_entry
	{
		panel_item currency;
		int amount = 0;
		int held = 0;
	};

	// One item on offer in the Buy tab: the item and its unit gold price (-1 = no gold part, 0 = "Free" when it has
	// no item costs either).
	struct shop_stock_entry
	{
		panel_item item;
		int buy_price = -1;
		std::vector<shop_cost_entry> costs; // the item costs beside (or instead of) the gold
		// the most one Buy takes: shop_purchase_max, and for a stackable ware the room left in its one bag stack
		// (0 = full: Buy is disabled). A ware that does not stack draws no stepper and buys one per press.
		int purchase_max = 1;
		bool stackable = false;
	};

	// One previously-sold item in the buy-back pool: the item to draw + what it sold for. The Sell tab lists
	// these (buy them back); the Buy tab's stationary slot offers the front one back as a quick shortcut.
	struct shop_sold_entry
	{
		panel_item item;
		int sale_value = 0;
	};

	// The gold price read-out the shop cards, the shop confirm and the studying spell book share: price < 0 draws
	// nothing (not for sale), 0 draws "Free", > 0 the gold coin + the grouped value, red when not `affordable`.
	class gold_price
	{
	public:
		static void draw(renderer& target, screen_context& ctx, int x, int y, int price, bool affordable = true);
		[[nodiscard]] static int width(screen_context& ctx, int price); // the same width, 0 when nothing draws
		// Any currency item the same way gold draws: its icon (centred on the label line) + the amount, so every
		// currency of a listing reads "<icon> <amount>" on one shared line (HB-0528).
		static void draw_currency(renderer& target, screen_context& ctx, int x, int y, std::uint32_t currency_item_id,
		                          std::string_view amount_text, const color& ink);
		[[nodiscard]] static int currency_width(screen_context& ctx, std::uint32_t currency_item_id,
		                                        std::string_view amount_text);
		// the width of an amount (or a fixed label beside a price) in `face`, measured once per bake (text_memo)
		[[nodiscard]] static int amount_width(font& face, std::string_view amount_text);

	private:
		static constexpr int no_coin_display_id = -1; // coin_display_id when the currency has no items row
		static constexpr int coin_gap = 3; // between the coin and the amount

		[[nodiscard]] static int coin_display_id(screen_context& ctx, std::uint32_t currency_item_id);
		// the icon scaled to the label line height; {0, 0} while its display cannot resolve
		[[nodiscard]] static std::pair<int, int> coin_dims(screen_context& ctx, std::uint32_t currency_item_id);
		static constexpr std::size_t amount_width_cache_cap = 512; // past this many the memo starts over
	};

	// Draws the item's pack sprite fitted inside `area` (down-only, aspect-kept, centred, unclipped), so an item
	// reads at one size across the shop lists and the confirm.
	void draw_shop_item_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
	                         int wearer_sex);

	// The in-game Shop window: Buy (a search + filter header over the ware list, and a buy-back slot), Sell (a
	// drop target listing the buy-back pool) and the optional Repair tab (a drop slot).
	class shop_dialog : public closable_dialog, public item_drop_target
	{
	public:
		// Tab indices with every capability on: Buy + Sell are assumed present (both shipping shops have them),
		// Repair is the one optional tab (the blacksmith's).
		static constexpr int page_buy = 0;
		static constexpr int page_sell = 1;
		static constexpr int page_repair = 2;

		explicit shop_dialog(dialog_id id);
		~shop_dialog() override; // out-of-line: the unique_ptr<text_box> members hold an incomplete type here

		void set_wearer_sex(int sex) { m_wearer_sex = sex; }
		void set_gold(int gold) { m_gold = gold; }
		void set_stock(std::span<const shop_stock_entry> stock);
		void set_sold(std::span<const shop_sold_entry> sold);
		void set_skip_sell_confirm(bool skip) { m_skip_sell_confirm = skip; }
		// which tabs the shop offers (blacksmith = buy+sell+repair, shopkeeper = buy+sell). Buy + Sell are assumed
		// on for now; Repair is hidden when can_repair is false.
		void set_capabilities(bool can_buy, bool can_sell, bool can_repair)
		{
			m_can_buy = can_buy;
			m_can_sell = can_sell;
			m_can_repair = can_repair && can_sell; // a buy-only shop (can_sell 0) also hides Repair
		}

		// The owner sends the real request: sell gets the dropped bag guid, buy_back the sold-pool index, buy the
		// ware index + quantity; skip_change reports the "skip this dialog" tick for the owner to persist.
		void set_sell_handler(std::function<void(std::uint64_t guid)> handler) { m_on_sell = std::move(handler); }
		// A drop the merchant would never pay for (sale value 0): refused before any confirm or packet (HB-0525)
		void set_sell_refused_handler(std::function<void()> handler) { m_on_sell_refused = std::move(handler); }
		void set_buyback_handler(std::function<void(int sold_index)> handler) { m_on_buyback = std::move(handler); }
		void set_buy_handler(std::function<void(int stock_index, int quantity)> handler) { m_on_buy = std::move(handler); }
		void set_skip_change_handler(std::function<void(bool skip)> handler) { m_on_skip_change = std::move(handler); }
		// Resolves a dropped bag guid to the real item + its sale value, so the sell confirm shows the true icon /
		// name / price. Returns false (or unset) => the confirm falls back to the drag payload + the flat sell price.
		void set_sell_item_resolver(std::function<bool(std::uint64_t, panel_item&, int&)> resolver)
		{
			m_resolve_sell_item = std::move(resolver);
		}
		// Repair: a resolver that fills the dropped item + its current/max durability for the Repair slot, plus the
		// per-item and repair-all actions (the owner performs the real repair; phase 2 wires them to the server).
		void set_repair_resolver(std::function<bool(std::uint64_t, panel_item&, int& cur, int& max)> resolver)
		{
			m_resolve_repair_item = std::move(resolver);
		}
		void set_repair_handler(std::function<void(std::uint64_t guid)> handler) { m_on_repair = std::move(handler); }
		void set_repair_all_handler(std::function<void()> handler) { m_on_repair_all = std::move(handler); }
		// the total gold to repair every damaged item, shown beside the "Repair All" button (red when unaffordable)
		void set_repair_all_cost(int cost) { m_repair_all_cost = cost; }
		// the server's pushed shop rates (world_rules), fed each frame
		void set_rates(const hb::shared::game::shop_rates& rates);
		// Re-resolves the slotted item on each inventory snapshot, so a finished repair shows full and an item that
		// left the bag empties the slot. A no-op while the slot is empty.
		void refresh_repair_slot();

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;

		// item_drop_target: only the Sell tab accepts a bag item (-> sell it).
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		[[nodiscard]] int page_header_height(int page) const override;
		void render_page_header(renderer& target, int page, const rect& header, screen_context& ctx) override;
		bool handle_page_header_event(const event& incoming, int page, const rect& header,
		                              screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
		                              screen_context& ctx) override;
		void cancel_page_press() override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override; // filter dropdowns
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void render_cursor_overlay(renderer& target, screen_context& ctx) override; // item tooltip on hover
#ifdef DEF_CLAUDE_TESTING
		// the ACTIVE tab's own kit controls (header search + filters, steppers, Buy / Buy Back buttons, the
		// buy-back and repair slots), so a test clicks them by name
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }
		void clear_hover() override
		{
			m_hover_index = -1;
			m_buyback_hover = false;
			m_hover_cost_valid = false;
			for (kit_button& button : m_card_buttons)
			{
				button.clear_hover();
			}
			for (kit_stepper& stepper : m_card_steppers)
			{
				stepper.clear_hover();
			}
		}

	private:
		// the panel, 25% wider than the Character sheet so ware names have room
		static constexpr int panel_width = 420;
		static constexpr int panel_height = 392;

		// the flat sale value (hb_world items.sell_price default) when the sell resolver cannot price an item
		static constexpr int default_sell_price = 100;

		// --- layout: the entry card, and the row pitch it repeats at ---
		static constexpr int row_h = 64;        // one entry card's row pitch
		// the shortest panel the view fit may cut to: two fewer cards on show, the header, tabs and footer kept whole
		static constexpr int fit_min_panel_height = panel_height - 2 * row_h;
		static constexpr int card_gap = 4; // an even gap above + between cards (each card is row_h - card_gap tall)
		static constexpr int card_pad = 6; // padding inside a card
		static constexpr int card_text_top = 6;  // the price + name line, down from the card top
		static constexpr int icon_dim = 40;
		static constexpr int icon_text_gap = 8;  // between the card icon and its text column
		static constexpr int name_price_gap = 6; // the name stops this short of the price
		static constexpr int subtitle_gap = 3;   // between the name and the "type - sub-type" line
		static constexpr int step_size = 15; // +/- stepper footprint
		static constexpr int stepper_gap = 3; // between each stepper and the quantity box
		static constexpr int qty_box_w = 26; // the numeric quantity box between the steppers
		static constexpr int qty_box_h = 16;
		static constexpr int footer_extra = 12;  // separator + padding around the buy-back slot band
		static constexpr int buyback_slot_top = 6;    // the buy-back slot, down from the footer's separator
		static constexpr int buyback_label_gap = 10;  // the "Buy Back" heading, left of the slot
		static constexpr int scroll_gutter = 10; // mirror the scroll_view rail reserve so the price clears the scrollbar
		static constexpr int empty_hint_lift = 6; // an empty list's hint sits this far above the list's centre

		// the Repair tab: a centre drop box, 50% larger than the original 76 (the icon inside stays native-size)
		static constexpr int repair_box_size = 114;
		static constexpr int repair_box_top = 22;
		static constexpr int repair_icon_inset = 6;
		static constexpr int repair_hint_gap = 12; // the empty slot's hint, below the box
		static constexpr int repair_name_gap = 10; // the slotted item's name, below the box
		static constexpr int repair_line_gap = 6;  // between the name, durability and cost lines
		static constexpr int repair_footer_h = 34; // the Repair All / Repair Item button band
		static constexpr int repair_footer_top_pad = 8;
		static constexpr int repair_cost_gap = 8;   // the Repair All total, right of its button

		// header (Buy tab): one compact row - the search field on the left, the Type + Sub-type dropdowns on the right
		static constexpr int header_pad = 6;
		static constexpr int header_ctrl_h = 18;
		static constexpr int header_gap = 6;
		static constexpr int buy_header_h = header_pad + header_ctrl_h + header_pad;
		static constexpr int sell_header_h = 24; // one instruction line
		static constexpr int search_width_percent = 42; // the search field's share of the header row
		static constexpr int percent_whole = 100;
		static constexpr std::size_t search_max_chars = 24;
		static constexpr std::string_view ellipsis = "..."; // truncate_ellipsis's trailing mark

		// the drop cue reads as a banner over the darkened list, so it is drawn at twice the body-bold size
		static constexpr float sell_overlay_text_scale = 2.0f;

		// One entry card's action controls: the +/- quantity stepper (Buy wares only) + the action button, whose
		// size is its kit frame's (m_card_button_size, measured once).
		struct card_controls
		{
			rect minus{};
			rect qty{};
			rect plus{};
			rect button{};
		};
		[[nodiscard]] card_controls layout_card_controls(const rect& card, bool with_stepper) const;
		// seats a card's kit button (and stepper, when it has one) on the card's laid-out rect
		void place_card_controls(std::size_t index, const rect& card, bool with_stepper, bool button_enabled,
		                         sprite& buttons);

		// One entry card: icon, name, "type - sub-type", the price (red when unaffordable), the action button and,
		// for a Buy ware, the +/- stepper (null for none). Only the button and steppers act.
		// re-checks the shown hover against where the cursor now is (after a scroll, a re-list or a drag)
		void refresh_hover(row_list& rows, screen_context& ctx);
		void render_card(renderer& target, screen_context& ctx, const rect& card, const panel_item& item,
		                 int unit_price, int quantity, const kit_stepper* stepper, bool affordable,
		                 const kit_button& button, std::string_view button_label, bool card_hovered,
		                 const std::vector<shop_cost_entry>* costs = nullptr);
		// The "amount x currency name" chips of a ware's item costs: width of one, and drawing it (icon + text)
		[[nodiscard]] static std::string cost_text(const shop_cost_entry& cost, int quantity);
		[[nodiscard]] static bool costs_affordable(const std::vector<shop_cost_entry>& costs, int quantity);
		static constexpr int cost_chip_gap = 8;  // between two chips, and between the chips and the gold price
		// A Buy ware's stepper shows for a stackable ware with room in its stack; Buy acts while there is room.
		[[nodiscard]] static bool ware_has_stepper(const shop_stock_entry& entry)
		{
			return entry.stackable && entry.purchase_max > 0;
		}
		// truncates `text` with a trailing "..." so it fits within max_width; returns it whole when it already fits
		[[nodiscard]] static std::string truncate_ellipsis(font& f, std::string_view text, int max_width);
		static constexpr int search_hint_inset = 6; // the search placeholder, in from the field's left edge
		// truncate_ellipsis, fitted once per (face bake, width, text) and reused while the list redraws
		[[nodiscard]] const std::string& fitted(font& f, std::string_view text, int max_width) const;
		static constexpr std::size_t fitted_cache_cap = 512; // past this many the memo starts over
		mutable text_memo<std::string> m_fitted{fitted_cache_cap};
		// "Weapon - Dagger" (type + sub-type), or just the type when there is no sub-type
		[[nodiscard]] static std::string entry_subtitle(const panel_item& item);

		void ensure_controls(screen_context& ctx); // build the search field once
		void layout_header_controls(const rect& header); // place the search field + dropdowns (render + event share)
		void rebuild_filter_options();                   // set the Type/Sub-type dropdowns from the stock's contents
		void apply_filter();                             // rebuild m_filtered_stock from the search + dropdowns
		[[nodiscard]] bool passes_filter(const panel_item& item) const;
		// case-insensitive substring test for the live name search
		[[nodiscard]] static bool contains_ci(std::string_view haystack, std::string_view needle);

		void open_sell_confirm(const panel_item& item, int sale_value, std::uint64_t guid);
		void open_buyback_confirm(int sold_index);
		[[nodiscard]] rect buyback_slot_rect(const rect& footer) const;

		// Repair tab helpers
		[[nodiscard]] rect repair_slot_rect(const rect& area) const; // the center drop box
		[[nodiscard]] int repair_cost() const;                       // gold to fully repair the slotted item
		void clear_repair_slot();                                    // return the slotted item to its origin
		// seats the footer's kit buttons: Repair All / Repair on the Repair tab, the buy-back card's on the Buy tab
		void place_footer_controls(int page, const rect& footer, screen_context& ctx);

#ifdef DEF_CLAUDE_TESTING
		// The agent id suffix for one ware / sold row: the item's raw internal name (stable across a re-filter),
		// with `fallback_index` for a nameless item or a duplicate, so an id is never ambiguous in one report.
		[[nodiscard]] static std::string shop_row_key(const panel_item& item, std::size_t fallback_index,
		                                              std::vector<std::string>& used);
#endif

		int m_wearer_sex = 0;
		int m_gold = 0;
		hb::shared::game::shop_rates m_rates; // the buy-back and repair rates, priced exactly as the server debits
		std::vector<shop_stock_entry> m_stock;
		std::vector<shop_sold_entry> m_sold;
		std::vector<int> m_stock_qty; // per-ware buy quantity (parallel to m_stock), default 1
		std::function<void(std::uint64_t)> m_on_sell;
		std::function<void()> m_on_sell_refused;
		std::function<void(int)> m_on_buyback;
		std::function<void(int, int)> m_on_buy;
		std::function<void(bool)> m_on_skip_change;
		std::function<bool(std::uint64_t, panel_item&, int&)> m_resolve_sell_item;

		bool m_can_buy = true;
		bool m_can_sell = true;
		bool m_can_repair = false;

		// Repair tab: one drop slot (m_repair_item.guid != 0 while filled), emptied when the tab is left or the
		// window closes
		panel_item m_repair_item;
		int m_repair_cur = 0;
		int m_repair_max = 0;
		bool m_repair_hover = false; // the cursor is over the filled repair slot (drives the tooltip)
		rect m_repair_box{};         // the center drop box, computed in layout_page (render + event share it)
		std::function<bool(std::uint64_t, panel_item&, int&, int&)> m_resolve_repair_item;
		std::function<void(std::uint64_t)> m_on_repair;
		std::function<void()> m_on_repair_all;
		int m_repair_all_cost = 0; // total to repair every damaged item, shown beside "Repair All"

		// once the user ticks "skip this dialog" on a sell confirm, later sells go straight through
		bool m_skip_sell_confirm = false;

		// Buy-tab header controls: a search field + Type / Sub-type filter dropdowns, all live.
		std::unique_ptr<text_box> m_search;
		dropdown m_type_filter;
		dropdown m_subtype_filter;
		bool m_controls_ready = false;
		std::vector<std::size_t> m_filtered_stock; // indices into m_stock passing the current filter (Buy list)
		std::vector<int> m_filter_type_codes;      // item_type per Type-dropdown option past "All" (index 0)
		std::vector<int> m_filter_subtype_codes;   // item_sub_type per Sub-type-dropdown option past "All"

		// geometry computed in layout_page / the footer (render + event passes share it so hit rects match the art)
		row_list m_stock_rows; // displayed Buy cards (one per filtered ware); its hover is the hovered card
		row_list m_sold_rows;  // displayed Sell cards
		// the displayed cards' controls, parallel to the active list's rows: each card's action button and, for a Buy
		// ware that steps, its quantity stepper
		std::vector<kit_button> m_card_buttons;
		std::vector<kit_stepper> m_card_steppers;
		rect m_card_button_size{}; // the kit M frame's own size, measured once in ensure_controls
		kit_button m_buyback_button{ui_widgets::kit_btn_m_normal}; // the Buy tab's buy-back card
		kit_button m_repair_all{ui_widgets::kit_btn_l_normal};      // "Repair All" is the wider label
		kit_button m_repair_one{ui_widgets::kit_btn_m_normal};
		// the visible content band from layout_page, so the widget report clips its rows to the viewport
		rect m_buyback_slot{};          // Buy tab stationary buy-back slot (last computed footer slot)

		int m_hover_index = -1;    // displayed card under the cursor, -1 = none (drives the tooltip)
		panel_item m_hover_cost;       // the currency chip under the cursor (quantity = its total), for its tooltip
		bool m_hover_cost_valid = false;
		bool m_buyback_hover = false; // the cursor is over the Buy tab's buy-back slot (front sold item)
	};

} // namespace hb::client
