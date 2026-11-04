#pragma once

#include "inventory_panel.h" // panel_item
#include "renderer.h"        // rect

#include "shared/net/protocol.h" // special_ability_state

#include <chrono>
#include <cstdint>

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

	private:
		hb::shared::net::special_ability_phase m_phase = hb::shared::net::special_ability_phase::none;
		std::uint16_t m_item_id = 0;
		std::uint16_t m_effect_id = 0;
		std::chrono::steady_clock::time_point m_deadline{};
		double m_span_seconds = 0.0;
		panel_item m_icon{}; // the item's look for the slot, filled once its cache row is known
	};

} // namespace hb::client
