#pragma once

#include "inventory_panel.h" // panel_item
#include "renderer.h"        // rect

#include <cstdint>
#include <string_view>

// HB-0857: the kit cooldown slot - an item well holding an item's icon, with the item's timer drawn on it: a veil
// pie while it cools, a lit rim when it is ready, a draining bar while it is on. The special-ability indicator is
// its first user; any item with a use cooldown (a quick-use slot) draws the same.
namespace hb::client
{

	struct screen_context;

	enum class cooldown_slot_phase : std::uint8_t
	{
		cooling, // the pie veils the share of the wait still to run
		ready,   // the well's lit rim; nothing is left to wait for
		active,  // the item's effect is on: a bar drains the share of its window still to run
	};

	// The slot's edge in logical px; the owner places the square.
	inline constexpr int cooldown_slot_size = 36;

	// `remaining_fraction` is 0..1 of the wait (cooling) or of the window (active) still to run; ready ignores it.
	// `wearer_sex` picks the item's atlas view, as for every item icon.
	// `countdown`, when not empty, is the time left in the player's words, drawn centred on the slot (font_general_label)
	// (HB-0869); the owner builds it from lang units.
	void draw_cooldown_slot(renderer& target, screen_context& ctx, const rect& box, const panel_item& item,
	                        int wearer_sex, cooldown_slot_phase phase, double remaining_fraction,
	                        std::string_view countdown = {});
} // namespace hb::client
