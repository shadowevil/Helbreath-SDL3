#pragma once

#include "dialog.h"

#include <array>
#include <functional>

namespace hb::client
{

	struct screen_context;

	// The Level-Up window, opened from the Character sheet's Level-Up button. A movable, closable, NORMAL-tier
	// window: the player stages point spends locally (+ adds a point from the unspent pool onto a stat, - refunds
	// a point they staged this session, never one already committed), sees the running pool, then submits the
	// whole batch with Apply. Only the batch crosses the wire (allocate_stats_request); the server validates,
	// recomputes vitals, persists, and answers with the authoritative stats, which the owner feeds back in via
	// set_state - so a rejected batch simply re-syncs. No respec: - only unwinds staged points, so a committed
	// point can never be pulled back here (the wire supports it for the future; the UI does not offer it yet).
	class stat_allocate_dialog : public closable_dialog
	{
	public:
		stat_allocate_dialog();

		void on_open(screen_context& ctx) override; // centre in the live UI width before the first render
		void update(double step_seconds) override;  // drives the middle-button auto-repeat (+1 every 100ms)

		// the authoritative state, fed each frame by the owner (the seven attributes in canonical order, the
		// unspent pool, and the per-stat cap). Staging is kept independent, so a live level-up or a post-Apply
		// re-sync updates the numbers without disturbing an in-progress stage.
		void set_state(const std::array<int, 7>& attributes, int unspent, int cap);
		// submits the staged batch: the owner sends allocate_stats_request with these per-stat deltas.
		void set_apply_handler(std::function<void(const std::array<int, 7>&)> handler)
		{
			m_on_apply = std::move(handler);
		}

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		// keep the event stream while a middle-button auto-repeat is live, so the release is delivered even if the
		// cursor drifts off the stud
		[[nodiscard]] bool page_is_capturing() const override { return m_middle_plus >= 0 || m_middle_minus >= 0; }
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		[[nodiscard]] int staged_total() const; // sum of all staged deltas
		[[nodiscard]] int points_remaining() const; // unspent pool minus what is staged
		// how many points a single +/- click applies, from the held modifiers: Shift = 10, Ctrl = 5, Ctrl+Shift =
		// all (the whole remaining pool for +, or all staged on the stat for -), none = 1. The middle-button hold
		// ignores this and always steps by 1.
		[[nodiscard]] int click_step(screen_context& ctx, int stat_index, bool is_plus) const;
		void stage_plus(int stat_index, int amount);  // stage up to `amount` points onto a stat (clamped to pool + cap)
		void stage_minus(int stat_index, int amount); // refund up to `amount` staged points from a stat

		std::array<int, 7> m_attributes{};
		int m_unspent = 0;
		int m_cap = 200;
		std::array<int, 7> m_staged{}; // per-stat points staged this session (not yet submitted)

		std::function<void(const std::array<int, 7>&)> m_on_apply;

		// hit rects computed in layout_page (shared by render + event). One +/- per row, then Apply / Reset.
		std::array<rect, 7> m_plus_rects{};
		std::array<rect, 7> m_minus_rects{};
		rect m_apply_rect{};
		rect m_reset_rect{};
		int m_hover_plus = -1;
		int m_hover_minus = -1;
		bool m_apply_hover = false;
		bool m_reset_hover = false;

		// middle-button auto-repeat: the stud index being held (-1 = none) and the time accrued toward the next
		// +1 step. Only one of plus/minus is ever active at a time.
		int m_middle_plus = -1;
		int m_middle_minus = -1;
		double m_repeat_accum = 0.0;
	};

} // namespace hb::client
