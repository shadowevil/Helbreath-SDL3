#pragma once

#include "dialog.h"

#include <cstdint>
#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// THE RESURRECTION QUESTION (.claude/design/plans/spells.md 4.50 item 8), shown only on the DEAD player's
	// screen. A notification_dialog (modal, no close X): the two buttons and the lapse are the only ways out.
	// The lapse is a client-owned display countdown off expires_ms (a hint, not the authority); it closes the
	// dialog without answering, since a timeout is the absence of an answer, not a "no"
	// (see decisions/creatures-and-npcs/combat-identity-and-zones.md).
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
		// Re-fits the panel to the current message. Called from on_open and from every set_offer, because the
		// message only exists after the offer arrives and a longer caster name wraps to another line.
		void fit(screen_context& ctx);

		// The button row is the widest fixed element, exactly as on the drop confirmation. message_lines is how
		// many wrapped lines the panel is sized for: two is what the question needs with a name of any
		// reasonable length; a third would leave a blank band under every ordinary offer.
		static constexpr int button_w = 74; // kit_btn_l
		static constexpr int button_h = 17;
		static constexpr int button_gap = 12;
		static constexpr int message_lines = 2;
		static constexpr int content_pad = 6;
		static constexpr int countdown_gap = 4;
		static constexpr double milliseconds_per_second = 1000.0;

		std::string m_message;                // the composed question (caster name already woven in)
		std::function<void(bool)> m_on_answer;
		std::uint32_t m_caster_id = 0;
		double m_remaining = 0.0;             // seconds left on the DISPLAY countdown (0 = lapsed / not set)
		bool m_answered = false;              // an answer is on the wire: the lapse must not fire behind it
		int m_content_h = 100;                // fitted in fit(); drives page_content_height + the panel size
		rect m_yes_rect{};
		rect m_no_rect{};
		bool m_yes_hover = false;
		bool m_no_hover = false;
	};

} // namespace hb::client
