#pragma once

#include "attribute_labels.h" // attribute_count + the attribute lang ids
#include "content_box.h"      // kit_button
#include "dialog.h"

#include <array>
#include <functional>
#include <string_view>

namespace hb::client
{

	struct screen_context;

	// The Level-Up window: points stage locally, Apply sends the batch, set_state brings the server's answer back
	// (see .claude/design/decisions/progression-and-stats.md)
	class stat_allocate_dialog : public closable_dialog
	{
	public:
		using attribute_values = std::array<int, attribute_count>; // one value per attribute, canonical order

		stat_allocate_dialog();

		[[nodiscard]] bool is_popup() const override { return true; } // a normal-tier prompt the manager keeps centred
		void update(double step_seconds) override;  // drives the middle-button auto-repeat (+1 every 100ms)

		// the authoritative attributes, unspent pool, per-stat cap and most the seven may sum to, fed each frame;
		// staging is kept apart, so a re-sync only trims a stage the new limits no longer allow
		void set_state(const attribute_values& attributes, int unspent, int cap, int total_max);
		// submits the staged batch: the owner sends allocate_stats_request with these per-stat deltas.
		void set_apply_handler(std::function<void(const attribute_values&)> handler)
		{
			m_on_apply = std::move(handler);
		}

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		// keep the event stream while a middle-button auto-repeat is live, so the release is delivered even if the
		// cursor drifts off the stud
		[[nodiscard]] bool page_is_capturing() const override { return m_middle_plus >= 0 || m_middle_minus >= 0; }
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		[[nodiscard]] int staged_total() const; // sum of all staged deltas
		[[nodiscard]] int spend_limit() const;      // the unspent pool, bounded by the room under the total max
		[[nodiscard]] int points_remaining() const; // spend_limit minus what is staged
		// points one +/- click applies: Shift 10, Ctrl 5, Ctrl+Shift all (the pool for +, the stat's stage for -),
		// else 1; the middle-button hold always steps by 1
		[[nodiscard]] int click_step(screen_context& ctx, int stat_index, bool is_plus) const;
		void stage_plus(int stat_index, int amount);  // stage up to `amount` points onto a stat (clamped to pool + cap)
		void stage_minus(int stat_index, int amount); // refund up to `amount` staged points from a stat

		static constexpr int panel_width = 236;
		static constexpr int panel_height = 268;

		static constexpr int content_pad = 6;   // inner padding from the content-rect edges
		static constexpr int points_line_h = 16; // the "points to spend" header line
		static constexpr int header_gap = 6;
		static constexpr int row_h = 18;         // one stat row
		static constexpr int stepper_size = 14;  // +/- stud, scaled from the shared 30px art (like character creation)
		static constexpr int stepper_gap = 6;    // between the + and - studs
		static constexpr int btn_gap = 8; // Apply / Reset sit closer than a modal's answer pair
		static constexpr int btn_bottom_pad = 8;
		static constexpr int default_cap = 200; // the per-stat cap before the first authoritative set_state
		static constexpr int default_total_max = default_cap * static_cast<int>(attribute_count); // no extra bound

		// the modifier steps click_step applies
		static constexpr int shift_step = 10;
		static constexpr int ctrl_step = 5;
		static constexpr int plain_step = 1;
		static constexpr double repeat_interval = 0.1; // the middle-button hold steps by 1 every 100ms

		static constexpr int attribute_rows = static_cast<int>(attribute_count);

		attribute_values m_attributes{};
		int m_unspent = 0;
		int m_cap = default_cap;
		int m_total_max = default_total_max;
		attribute_values m_staged{}; // per-stat points staged this session (not yet submitted)

		std::function<void(const attribute_values&)> m_on_apply;

		// hit rects computed in layout_page (shared by render + event). One +/- per row, then Apply / Reset.
		std::array<rect, attribute_count> m_plus_rects{};
		std::array<rect, attribute_count> m_minus_rects{};
		kit_button m_apply{ui_widgets::kit_btn_l_normal};
		kit_button m_reset{ui_widgets::kit_btn_l_normal};
		int m_hover_plus = -1;
		int m_hover_minus = -1;

		// middle-button auto-repeat: the stud index being held (-1 = none) and the time accrued toward the next
		// +1 step. Only one of plus/minus is ever active at a time.
		int m_middle_plus = -1;
		int m_middle_minus = -1;
		double m_repeat_accum = 0.0;
	};

} // namespace hb::client
