#pragma once

#include "dialog.h"

#include <cstdint>
#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// The resurrection question on the dead player's screen (spells.md 4.50 item 8): modal, left by Yes, No or the
	// lapse, which closes it unanswered - a timeout is not a "no" (decisions/creatures-and-npcs/combat-identity-and-zones.md).
	class resurrect_offer_dialog : public notification_dialog
	{
	public:
		// `on_answer(true)` = raise me, `on_answer(false)` = no. NEVER called for a lapse.
		explicit resurrect_offer_dialog(std::function<void(bool accept)> on_answer);

		// Show (or REPLACE) the standing offer: a second offer replaces the message and RESTARTS the countdown
		// rather than queueing. `caster_name` is substituted RAW (server-authored content, never localized).
		void set_offer(std::string caster_name, std::uint32_t caster_id, std::uint32_t expires_ms,
		               screen_context& ctx);

		void update(double step_seconds) override;
		void on_open(screen_context& ctx) override;
		[[nodiscard]] bool shows_close_button() const override { return false; }

		// The caster the standing offer came from, for the screen's own bookkeeping (0 = no offer set yet).
		[[nodiscard]] std::uint32_t caster_id() const { return m_caster_id; }

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		void answer(bool accept, screen_context& ctx);
		// re-fits the panel to the message, which only exists once an offer arrives (a long name wraps further)
		void fit(screen_context& ctx);

		// the button row is the widest fixed element; two message lines fit any reasonable caster name
		static constexpr int button_w = 74; // kit_btn_l
		static constexpr int button_h = 17;
		static constexpr int button_gap = 12;
		static constexpr int message_lines = 2;
		static constexpr int content_pad = 6;
		static constexpr int countdown_gap = 4;
		static constexpr int message_line_gap = 2;         // extra px between wrapped message lines
		static constexpr int placeholder_width = 240;      // the size minted with, before fit() sizes it
		static constexpr int placeholder_height = 140;
		static constexpr int placeholder_content_h = 100;
		static constexpr double milliseconds_per_second = 1000.0;

		std::string m_message;                // the composed question (caster name already woven in)
		std::function<void(bool)> m_on_answer;
		std::uint32_t m_caster_id = 0;
		double m_remaining = 0.0;             // seconds left on the DISPLAY countdown (0 = lapsed / not set)
		bool m_answered = false;              // an answer is on the wire: the lapse must not fire behind it
		int m_content_h = placeholder_content_h; // fitted in fit(); drives page_content_height + the panel size
		rect m_yes_rect{};
		rect m_no_rect{};
		bool m_yes_hover = false;
		bool m_no_hover = false;
	};

} // namespace hb::client
