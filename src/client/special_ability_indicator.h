#pragma once

#include "inventory_panel.h" // panel_item
#include "renderer.h"        // rect
#include "tooltip_style.h"   // scope - the tooltip draws at the UI scale (HB-0872)

#include "shared/net/protocol.h" // special_ability_state

#include <chrono>
#include <cstdint>
#include <string>

// HB-0857: the worn special-ability item's timer. It keeps the server's last state as an ABSOLUTE deadline (the
// message carries a remaining time; no periodic refresh follows) and draws the kit cooldown slot above the action bar.
namespace hb::client
{

	struct screen_context;
	class content_cache;

	class special_ability_indicator
	{
	public:
		// The server's state, received at `received_at`; remaining_ms becomes the deadline. `span_seconds` is the
		// window the bar or pie is measured against (the effect's lifetime or cooldown); 0 = measure from this
		// message's own remaining time.
		void apply(const hb::shared::net::special_ability_state& state,
		           std::chrono::steady_clock::time_point received_at, double span_seconds);
		void clear();

		// what the slot shows now: a cooling state past its deadline reads ready, an active one holds at empty
		[[nodiscard]] hb::shared::net::special_ability_phase phase_at(std::chrono::steady_clock::time_point now) const;
		[[nodiscard]] double remaining_seconds_at(std::chrono::steady_clock::time_point now) const;
		[[nodiscard]] std::uint16_t item_id() const { return m_item_id; }
		[[nodiscard]] bool shown() const;

		// Draws the slot with its top edge `bottom_gap` above `bar_top` and centred in the output width.
		void render(renderer& target, screen_context& ctx, int bar_top, int wearer_sex);

		// HB-0869: the hover tooltip - item name, state, time left and the ability's effect line - drawn last, over
		// the HUD, while the cursor is on the slot drawn by the latest render().
		// `worn` is the equipped copy carrying the ability (nullptr = none found): its dye and affix colour the name.
		void render_tooltip(renderer& target, screen_context& ctx, const tooltip_style::scope& tip,
		                    const panel_item* worn) const;

	private:
		hb::shared::net::special_ability_phase m_phase = hb::shared::net::special_ability_phase::none;
		std::uint16_t m_item_id = 0;
		std::uint16_t m_effect_id = 0;
		std::chrono::steady_clock::time_point m_deadline{};
		double m_span_seconds = 0.0;
		panel_item m_icon{}; // the item's look for the slot, filled once its cache row is known
		int m_countdown_value = -1;         // the figure m_countdown_text was built for (-1 = none yet)
		bool m_countdown_minutes = false;   // and its unit
		std::string m_countdown_text;       // rebuilt only when either changes
		rect m_box{};      // where the latest render() drew the slot (the hover test); empty before the first
	};

} // namespace hb::client
