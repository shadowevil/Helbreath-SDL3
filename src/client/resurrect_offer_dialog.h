#pragma once

#include "dialog.h"

#include <cstdint>
#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// THE RESURRECTION QUESTION (.claude/design/plans/spells.md 4.50 item 8), shown on the DEAD player's screen and
	// nobody else's. Resurrection is "a request revive not a forced revive" (the user), so the cast puts a
	// question on the target's screen and the answer is theirs: Yes raises them where they lie, No clears the
	// offer and nothing happens. The caster is told neither outcome - they watch the body stand up or they do
	// not - so this dialog reports to the server and to no one else.
	//
	// A notification_dialog, so it is modal, dims the screen and has no close (X): the two buttons and the
	// lapse are the only ways out. That is deliberate for a prompt with a deadline - an X would be a third,
	// silent answer that looks like "not now" and is really "no".
	//
	// THE LAPSE IS NEVER ANNOUNCED, which is the one thing this dialog must do for itself. The server sweeps
	// its own offers and sends nothing when one runs out (an answer to a lapsed offer is simply dropped), so
	// a dialog waiting to be told would stand on a dead player's screen forever. It therefore runs its own
	// countdown off the offer's expires_ms and closes itself at zero, WITHOUT answering - a timeout is not a
	// "no", it is the absence of an answer, and the two must not be conflated on the wire.
	//
	// expires_ms IS A DISPLAY HINT, NOT THE AUTHORITY. The server decides whether an offer is still live; this
	// countdown only decides when to stop showing it. The two can disagree by a round trip and it does not
	// matter, because pressing Yes a moment late is answered by the server dropping it, not by this dialog
	// guessing.
	class resurrect_offer_dialog : public notification_dialog
	{
	public:
		// `on_answer(true)` = raise me, `on_answer(false)` = no. NEVER called for a lapse.
		explicit resurrect_offer_dialog(std::function<void(bool accept)> on_answer);

		// Show (or REPLACE) the standing offer. A second offer replaces the first server-side, so the dialog
		// replaces its message and RESTARTS its countdown rather than queueing: the newest offer's caster is
		// the one most likely still standing over the body, and refusing a second offer would turn one cast on
		// a corpse into a lock on it. `caster_name` is substituted RAW - a character name is server-authored
		// content and is never localized.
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
