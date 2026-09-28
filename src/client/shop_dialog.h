#pragma once

#include "dialog.h"           // dialog base + dropdown (via ui_controls.h)
#include "drag_payload.h"     // drag_payload + drag_source_kind (the Sell tab's drop gate)
#include "inventory_panel.h"  // panel_item (the shared item-surface unit) + render_item_tooltip
#include "item_drop_target.h" // the Sell tab opts INTO receiving a dropped bag item (-> sell)

#include "shared/game/shop.h" // the shared economy rules (buy-back markup, repair formula, pool cap)
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	struct screen_context;
	class font;
	class text_box;

	// Gold is a plain currency item (server item id 12, display_id 32); it has no dedicated HUD icon - its coin
	// picture is just the pack frame its display_id resolves to, like any item. The price read-out resolves the
	// live display_id from the items cache (gold_item_id); this constant is the FALLBACK for a cache-less run
	// (before the cache handshake lands - it also covered the retired dev shop-test screen).
	inline constexpr int gold_display_id = 32;

	// The placeholder sale value (world.db items.sell_price default = 100). The real per-item value rides the
	// items cache row (panel_item.sell_price); this flat price is what a cache-less path falls back to - the
	// drag payload the sell confirm gets when the sell-item resolver cannot price the item, and the repair
	// read-out's starting sell value.
	inline constexpr int shop_default_sell_price = 100;

	// The square the confirm modal fits an item sprite into.
	inline constexpr int shop_item_box = 34;

	// The economy rules (buy-back markup, the repair-cost formula, the pool cap, the stepper cap) live in
	// shared/game/shop.h so the price the player sees here is always the price the server charges.

	// One item on offer in the Buy tab's ware list: the item to draw + its unit buy price. The price-display rules
	// (see draw_gold_price): -1 = not buyable / no price shown, 0 = "Free", > 0 = the gold coin + the value.
	struct shop_stock_entry
	{
		panel_item item;
		int buy_price = -1;
	};

	// One previously-sold item in the buy-back pool: the item to draw + what it sold for. The Sell tab lists
	// these (buy them back); the Buy tab's stationary slot offers the front one back as a quick shortcut.
	struct shop_sold_entry
	{
		panel_item item;
		int sale_value = 0;
	};

	// Draws a price readout starting at (x, y): price < 0 draws nothing (not for sale), 0 draws "Free", > 0 draws
	// the gold coin icon + the grouped value. The value ink is gold when `affordable`, red when not (a buy the
	// player can't pay for). gold_price_width measures the same width (0 when nothing draws) for right-aligning.
	void draw_gold_price(renderer& target, screen_context& ctx, int x, int y, int price, bool affordable = true);
	[[nodiscard]] int gold_price_width(screen_context& ctx, int price);

	// The item's display name at render time: the localized 'item.<internal>.name' when the content cache has
	// delivered it, else the raw internal name - the same resolve the item tooltip does, so every shop surface
	// (card, repair slot, confirm) and the tooltip always agree.
	[[nodiscard]] std::string item_display_name(screen_context& ctx, const panel_item& item);

	// Draws the item's pack sprite scaled to fit inside `area` (down-only, aspect-preserved, centred, no box + no
	// clipping), so an item reads at a consistent size in an entry / the confirm. Shared by the shop lists + the
	// confirm modal so the fit math lives in one place.
	void draw_shop_item_icon(renderer& target, screen_context& ctx, const rect& area, const panel_item& item,
	                         int wearer_sex);

	// The in-game Shop window, built on the dialog system: a header-2 title plate + two bottom tabs, Buy and Sell.
	// The Buy tab has a fixed header (search field + Type / Sub-type filter dropdowns, live) over a scrollable
	// ware list (each ware: a "Buy" button + a +/- quantity stepper + the running price) plus a stationary
	// buy-back slot. The Sell tab has a fixed "drag to sell" instruction, a scrollable list of previously-sold
	// items (each with a "Buy Back" button), and is a drop target - a bag item dropped on it is sold. One tabbed
	// window serves both roles (the retired dev test screen opened two instances, one focused per tab).
	class shop_dialog : public closable_dialog, public item_drop_target
	{
	public:
		// Tab indices when all capabilities are on. A shop hides tabs via set_capabilities; Buy + Sell are assumed
		// present for now (the two shipping shops both buy + sell), so these fixed indices hold, and Repair is the
		// one optional tab (the blacksmith has it, the shopkeeper does not).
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
			m_can_repair = can_repair;
		}

		// The owner performs the actual money/inventory move (phase 1 mutated local state in the dev test screen;
		// phase 2, which is what ships, sends a request to the server). sell is handed the bag guid dropped on the Sell tab; buy_back the sold-pool index of the
		// card / slot whose button was clicked; buy the ware index + quantity. skip_change reports the "skip this
		// dialog" tick so the owner can persist it + feed it back via set_skip_sell_confirm.
		void set_sell_handler(std::function<void(std::uint64_t guid)> handler) { m_on_sell = std::move(handler); }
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
		// Re-runs the repair resolver on the slotted item so the slot tracks the live inventory (a finished
		// repair shows full durability; an item that left the bag empties the slot). The owner calls it on each
		// inventory snapshot; a no-op while the slot is empty.
		void refresh_repair_slot();

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;

		// item_drop_target: only the Sell tab accepts a bag item (-> sell it).
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;

#ifdef DEF_CLAUDE_TESTING
		// capture hook: spawn the sell (with the Skip checkbox) or buy-back confirm from placeholder / pool data,
		// so a bridge capture can screenshot the modal without a live drag or click.
		void preview_confirm(bool sell);
		// capture hook: force the Sell tab's "drag to sell" darken + overlay on, so it can be screenshotted without
		// a live drag hovering the window.
		void set_force_sell_cue(bool on) { m_force_sell_cue = on; }
		// capture hook: drop a broken item into the Repair slot so the filled Repair tab can be screenshotted.
		void preview_repair_item();
#endif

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
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override; // filter dropdowns
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void render_cursor_overlay(renderer& target, screen_context& ctx) override; // item tooltip on hover
#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge widget discovery: the ACTIVE tab's own controls - the Buy header's search field and
		// two filter dropdowns, each visible ware's -/+ stepper and Buy button, each Sell row's Buy Back,
		// the Buy tab's stationary buy-back slot, and the Repair tab's slot + its two buttons. All of them
		// are plain kit controls with their own rects, not the item GRID the playbook documents as
		// unenumerable, so a test clicks them by name instead of measuring a screenshot.
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }
		void clear_hover() override
		{
			m_hover_index = -1;
			m_buyback_hover = false;
		}

	private:
		// --- layout: the entry card, and the row pitch it repeats at ---
		static constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window
		static constexpr int row_h = 64;        // one entry card's row pitch
		static constexpr int card_gap = 4; // an even gap above + between cards (each card is row_h - card_gap tall)
		static constexpr int card_pad = 6; // padding inside a card
		static constexpr int icon_dim = 40;
		static constexpr int btn_w = 53; // kit_btn_m
		static constexpr int btn_h = 18;
		static constexpr int step_size = 15; // +/- stepper footprint
		static constexpr int qty_box_w = 26; // the numeric quantity box between the steppers
		static constexpr int qty_box_h = 16;
		static constexpr int footer_extra = 12;  // separator + padding around the buy-back slot band
		static constexpr int scroll_gutter = 10; // mirror the scroll_view rail reserve so the price clears the scrollbar
		static constexpr int repair_footer_h = 34; // the Repair All / Repair Item button band

		// header (Buy tab): one compact row - the search field on the left, the Type + Sub-type dropdowns on the right
		static constexpr int header_pad = 6;
		static constexpr int header_ctrl_h = 18;
		static constexpr int header_gap = 6;
		static constexpr int buy_header_h = header_pad + header_ctrl_h + header_pad;
		static constexpr int sell_header_h = 24; // one instruction line

		static constexpr color card_fill{38, 35, 30, 215};
		static constexpr color card_border{92, 82, 66, 255};
		static constexpr color card_border_hover{210, 180, 120, 255};
		static constexpr color name_color{238, 228, 205, 255};
		static constexpr color subtitle_color{152, 144, 128, 255};
		static constexpr color heading_color{206, 190, 150, 255};
		static constexpr color hint_color{150, 142, 124, 255};
		static constexpr color separator_color{90, 78, 60, 180};
		static constexpr color qty_box_fill{22, 20, 18, 235};
		static constexpr color qty_box_border{110, 100, 84, 255};
		static constexpr color qty_text_color{232, 224, 206, 255};
		static constexpr color drag_veil{6, 6, 8, 165};             // darken the Sell content while an item is dragged over
		static constexpr color drag_text_color{212, 200, 180, 205}; // dim "Sell Item" overlay
		// the drop cue reads as a banner over the darkened list, so it is drawn at twice the body-bold size
		static constexpr float sell_overlay_text_scale = 2.0f;
		static constexpr color search_hint_color{120, 114, 100, 255};
		static constexpr color durability_ok_color{176, 198, 150, 255}; // the durability read-out when not broken (broken = red)

		// One entry card's action controls: the +/- quantity stepper (Buy wares only) + the action button.
		struct card_controls
		{
			rect minus;
			rect qty;
			rect plus;
			rect button;
		};
		[[nodiscard]] card_controls layout_card_controls(const rect& card, bool with_stepper) const;

		// Draws one entry card: icon, name, "type - sub-type", the price top-right (red when unaffordable), the
		// action button bottom-right, and - for a Buy ware - the +/- quantity stepper bottom-left. Only the button
		// and steppers act; the card body is inert.
		void render_card(renderer& target, screen_context& ctx, const rect& card, const panel_item& item,
		                 int unit_price, int quantity, bool with_stepper, bool affordable, std::string_view button_label,
		                 bool card_hovered);
		// truncates `text` with a trailing "..." so it fits within max_width; returns it whole when it already fits
		[[nodiscard]] static std::string truncate_ellipsis(font& f, std::string_view text, int max_width);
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
		struct repair_buttons
		{
			rect all;
			rect one;
		};
		[[nodiscard]] repair_buttons layout_repair_buttons(const rect& footer) const;

#ifdef DEF_CLAUDE_TESTING
		// The id suffix that names ONE ware / sold row for the agent-bridge report: the item's raw internal
		// name where it has one (survives a re-filtered or re-ordered list, unlike a row index), with
		// `fallback_index` covering a cache-miss item that arrived nameless and a genuine duplicate (the
		// buy-back pool can hold two of the same thing) so an id is never silently ambiguous in one report.
		[[nodiscard]] static std::string shop_row_key(const panel_item& item, std::size_t fallback_index,
		                                              std::vector<std::string>& used);
#endif

		int m_wearer_sex = 0;
		int m_gold = 0;
		std::vector<shop_stock_entry> m_stock;
		std::vector<shop_sold_entry> m_sold;
		std::vector<int> m_stock_qty; // per-ware buy quantity (parallel to m_stock), default 1
		std::function<void(std::uint64_t)> m_on_sell;
		std::function<void(int)> m_on_buyback;
		std::function<void(int, int)> m_on_buy;
		std::function<void(bool)> m_on_skip_change;
		std::function<bool(std::uint64_t, panel_item&, int&)> m_resolve_sell_item;

		bool m_can_buy = true;
		bool m_can_sell = true;
		bool m_can_repair = false;

		// Repair tab: a single center drop slot. m_repair_item.guid != 0 while an item sits in the slot; it is
		// returned (cleared) when the tab is left or the window closes. Full lock/ghost-in-origin is a later pass.
		panel_item m_repair_item;
		int m_repair_cur = 0;
		int m_repair_max = 0;
		bool m_repair_hover = false; // the cursor is over the filled repair slot (drives the tooltip)
		rect m_repair_box{};         // the center drop box, computed in layout_page (render + event share it)
		std::function<bool(std::uint64_t, panel_item&, int&, int&)> m_resolve_repair_item;
		std::function<void(std::uint64_t)> m_on_repair;
		std::function<void()> m_on_repair_all;
		int m_repair_all_cost = 0; // total to repair every damaged item, shown beside "Repair All"

		// once the user ticks "skip this dialog" on a sell confirm, later sells go straight through. Session-only
		// for phase 1; phase 3 persists it to client.json like the drop-confirm preference.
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
		std::vector<rect> m_stock_rows; // displayed Buy cards (one per filtered ware)
		std::vector<rect> m_sold_rows;  // displayed Sell cards
		// The active page's VISIBLE content band, as layout_page was handed it. Kept so the widget report can
		// clip its rows to the same viewport the scroll view draws through - a list longer than the window
		// would otherwise report rows sitting above and below the panel, which read as clickable and are not.
		rect m_content_area{};
		rect m_buyback_slot{};          // Buy tab stationary buy-back slot (last computed footer slot)

		int m_hover_index = -1;    // displayed card under the cursor, -1 = none (drives the tooltip)
		bool m_buyback_hover = false; // the cursor is over the Buy tab's buy-back slot (front sold item)
		// capture-only override for the drag-to-sell overlay. It is READ by the Sell tab's draw and set by
		// set_force_sell_cue, which nothing calls today - the three capture hooks above are wired to no bridge
		// command, so a release build never sets it and neither does a debug one.
		bool m_force_sell_cue = false;
	};

} // namespace hb::client
