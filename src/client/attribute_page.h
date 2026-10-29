#pragma once

#include "agent_widget.h"       // gated internally by DEF_CLAUDE_TESTING
#include "attribute_labels.h"   // attribute_count + the attribute lang ids
#include "content_box.h"        // kit_button - Apply / Reset
#include "ui_layout.h"          // label_value_row - each attribute's name and value
#include "ui_slots.h"
#include "ui_stepper.h"
#include "ui_text_memo.h"       // face_stamp - the label column measured once per face bake

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	class renderer;
	struct event;
	struct screen_context;

	// THE CHARACTER WINDOW'S ATTRIBUTES TAB (HB-0771): the seven attributes as large rows with a -/+ stepper each,
	// the points left to spend on top, Reset and Apply in the footer band. Points stage locally; Apply sends the
	// batch and the server's answer re-syncs through set_state (see .claude/design/decisions/progression-and-stats.md).
	// The owner (character_sheet_dialog) routes its page calls here.
	class attribute_page
	{
	public:
		using attribute_values = std::array<int, attribute_count>; // one value per attribute, canonical order

		attribute_page();

		// the authoritative attributes, unspent pool, per-stat cap and most the seven may sum to, fed each frame;
		// staging is kept apart, so a re-sync only trims a stage the new limits no longer allow
		void set_state(const attribute_values& attributes, int unspent, int cap, int total_max);
		// the server's own combat_stats numbers shown beside Dexterity and Agility (the client derives neither)
		void set_hints(int hit_ratio, int dodge)
		{
			m_hit_ratio = hit_ratio;
			m_dodge = dodge;
		}
		// submits the staged batch: the owner sends allocate_stats_request with these per-stat deltas
		void set_apply_handler(std::function<void(const attribute_values&)> handler) { m_on_apply = std::move(handler); }

		void measure(screen_context& ctx); // once at open: the footer height
		[[nodiscard]] int footer_height() const { return m_footer_height; }
		void layout(const rect& area, screen_context& ctx);
		void render(renderer& target, screen_context& ctx);
		bool handle_event(const event& incoming, screen_context& ctx);
		void render_footer(renderer& target, const rect& footer, screen_context& ctx);
		bool handle_footer_event(const event& incoming, const rect& footer, screen_context& ctx);

		void update(double step_seconds); // drives the steppers' middle-button hold (one point every 100ms)
		// keep the event stream while a middle-button auto-repeat is live, so the release is delivered off the stud
		[[nodiscard]] bool capturing() const;
		void cancel_press();
#ifdef DEF_CLAUDE_TESTING
		void agent_widgets(std::vector<agent_widget>& out, const rect& footer);
#endif

	private:
		[[nodiscard]] int staged_total() const;     // sum of all staged deltas
		[[nodiscard]] int spend_limit() const;      // the unspent pool, bounded by the room under the total max
		[[nodiscard]] int points_remaining() const; // spend_limit minus what is staged
		// points one +/- click applies: Shift 10, Ctrl 5, Ctrl+Shift all (the pool for +, the stat's stage for -),
		// else 1; the middle-button hold always steps by 1
		[[nodiscard]] int click_step(screen_context& ctx, int stat_index, bool is_plus) const;
		void stage_plus(int stat_index, int amount);  // stage up to `amount` points onto a stat (clamped to pool + cap)
		void stage_minus(int stat_index, int amount); // refund up to `amount` staged points from a stat
		[[nodiscard]] bool can_add(std::size_t index) const;
		[[nodiscard]] std::string hint_text(std::size_t index) const; // "Hit Ratio 55" beside DEX, "Dodge 70" beside AGI
		void place_buttons(const rect& footer);

		static constexpr int default_cap = 200; // the per-stat cap before the first authoritative set_state
		static constexpr int default_total_max = default_cap * static_cast<int>(attribute_count); // no extra bound
		static constexpr int shift_step = 10;
		static constexpr int ctrl_step = 5;
		static constexpr int plain_step = 1;
		static constexpr int attribute_rows = static_cast<int>(attribute_count);
		// canonical order (str vit dex int mag spi agi): the rows that carry a combat hint
		static constexpr std::size_t dexterity_row = 2;
		static constexpr std::size_t agility_row = 6;

		static constexpr int pane_pad = 8;         // inner air of the rows pane
		static constexpr int header_gap = 6;       // between the points line and the first row
		static constexpr int row_h_max = 48;       // a row never grows past this on a tall window
		static constexpr int stepper_size = 20;    // +/- stud, scaled from the shared 30px art (as the old Level-Up window)
		static constexpr int stepper_gap = 6;      // between the - and + studs
		static constexpr int column_gap = 10;      // between the label, value, steppers and hint columns
		static constexpr int button_gap = 8;       // Apply / Reset sit closer than a modal's answer pair
		static constexpr std::string_view value_sample = "000 (+00)"; // the widest value read-out, for the column

		attribute_values m_attributes{};
		int m_unspent = 0;
		int m_cap = default_cap;
		int m_total_max = default_total_max;
		attribute_values m_staged{}; // per-stat points staged this session (not yet submitted)
		int m_hit_ratio = 0;
		int m_dodge = 0;
		std::function<void(const attribute_values&)> m_on_apply;

		rect m_box{};
		rect m_points_line{};
		std::array<rect, attribute_count> m_rows{};
		std::array<int, attribute_count> m_value_right{}; // each value read-out's right edge
		int m_hint_right = 0;                              // the hints' right edge
		int m_label_column = 0;                            // the widest attribute name
		int m_value_width = 0;                             // the widest value read-out
		face_stamp m_label_stamp;
		face_stamp m_value_stamp;
		label_value_row m_value_line; // every attribute's name and value

		std::array<kit_stepper, attribute_count> m_steppers{};
		kit_button m_apply{ui_widgets::button_width::l};
		kit_button m_reset{ui_widgets::button_width::l};
		int m_footer_height = 0;
	};

} // namespace hb::client
