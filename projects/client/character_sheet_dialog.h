#pragma once

#include "dialog.h"
#include "inventory_panel.h" // panel_item
#include "sprite_collection.h"
#include "ui_controls.h" // scroll_view, dropdown

#include "shared/game/appearance.h"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

// The in-game Character window, built on the dialog system (ornate header straddles above the panel; the
// bottom Character tab is placed by the chrome). Its single page lays out, top to bottom: a banner (name +
// citizenship + map/coords), the equipment paper-doll inside a bounding box with the 11 equip slots at its
// far edges, and a stats box of TWO columns - each a WoW-style category dropdown over an independently
// scrolling content area that fills the column. The owner feeds it the live look + items and the unequip cb.
class character_sheet_dialog : public closable_dialog
{
public:
	character_sheet_dialog();

	void set_look(const hb::shared::game::appearance& look) { m_look = look; }
	void set_items(std::span<const panel_item> items);
	void set_unequip_handler(std::function<void(std::uint64_t)> handler) { m_on_unequip = std::move(handler); }
	// the live banner identity + location (the owner feeds the real values each frame; empty/unset falls back
	// to the sample strings so the dev host still shows a populated banner)
	void set_identity(std::string name, std::string faction)
	{
		m_char_name = std::move(name);
		m_char_faction = std::move(faction);
	}
	void set_location(std::string map_name, int x, int y)
	{
		m_char_map = std::move(map_name);
		m_char_x = x;
		m_char_y = y;
		m_has_location = true;
	}
	// the live stat values shown in the "stats at a glance" columns - real data fed by the owner. Only the
	// values we actually have today: level, experience (into the level / what the next needs), and the HP / MP
	// / SP pools. Attributes and damage/defense are omitted until the stat + combat systems land.
	struct sheet_stats
	{
		int level = 1;
		std::uint64_t exp = 0;
		std::uint64_t exp_next = 0;
		int hp = 0, max_hp = 0;
		int mp = 0, max_mp = 0;
		int sp = 0, max_sp = 0;
	};
	void set_stats(const sheet_stats& stats) { m_stats = stats; }

protected:
	[[nodiscard]] int header_kind() const override { return 1; } // the ornate banner header
	[[nodiscard]] std::vector<std::string> tab_labels() const override;
	[[nodiscard]] int page_content_height(int page) const override;
	void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
	void render_page(renderer& target, int page, const rect& area, screen_context& ctx) override;
	void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
	void render_unscaled_overlay(renderer& target, screen_context& ctx) override; // equip-slot tooltip
	[[nodiscard]] bool page_has_open_popup(int page) const override;
	bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
	void update(double step_seconds) override;

private:
	void ensure_doll(screen_context& ctx);
	void ensure_stats_init(); // set the two category dropdowns' option lists once
	struct doll_metrics
	{
		int base_x = 0, base_y = 0, left = 0, top = 0, width = 0, height = 0;
	};
	doll_metrics draw_doll(renderer& target, screen_context& ctx, int anchor_x, int anchor_y);
	[[nodiscard]] const panel_item* equipped_in(int equip_position) const;
	void place_slots(const rect& box, const doll_metrics& dm);

	void draw_banner(renderer& target, screen_context& ctx, const rect& area, int& content_top);
	void draw_slot(renderer& target, screen_context& ctx, const rect& cell, int equip_position, bool weapon);
	// draws the selected category's stat rows inside a column's scroll view
	void draw_stat_column(renderer& target, screen_context& ctx, scroll_view& scroll, const rect& content_box,
	                      int category_index);

	sprite_collection m_doll; // equip_doll_{male,female}.pak (body / underwear / hair masks)
	int m_doll_sex = -1;

	hb::shared::game::appearance m_look{};
	std::vector<panel_item> m_items;
	std::function<void(std::uint64_t)> m_on_unequip;

	// live banner data (fed by the owner); falls back to the sample strings when unset
	std::string m_char_name;
	std::string m_char_faction;
	std::string m_char_map;
	int m_char_x = 0;
	int m_char_y = 0;
	bool m_has_location = false;
	sheet_stats m_stats{};

	int m_hover_slot = -1; // the equip slot under the cursor (-1 = none), for the hover highlight

	struct slot_rect
	{
		rect area;
		int equip_position = 0;
		bool weapon = false;
	};
	std::array<slot_rect, 11> m_slot_rects{};

	// geometry computed in layout_page (the render + event passes share it so hit rects match the art)
	int m_content_top = 0;
	int m_doll_anchor_x = 0;
	int m_doll_anchor_y = 0;
	doll_metrics m_dm{};
	rect m_equip_box{}; // bordered box wrapping the doll + the equip slots
	rect m_stats_box{}; // bordered box holding the two stat columns
	rect m_left_content{};
	rect m_right_content{};

	// two stat columns: a category dropdown over an independently-scrolling content area (the page never
	// scrolls). The player sees two categories (sets of stats) at a time, one per column.
	dropdown m_cat_left;
	dropdown m_cat_right;
	scroll_view m_stats_left;
	scroll_view m_stats_right;
	bool m_stats_init = false;

	// double-click detection (no native double-click event): a second left-press close in time + space.
	double m_double_click_timer = 0.0;
	int m_double_click_x = 0;
	int m_double_click_y = 0;
};

} // namespace hb::client
