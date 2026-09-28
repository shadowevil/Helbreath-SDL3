#pragma once

#include "dialog.h"

#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// A modal "drop this item?" confirmation: a message, a "Don't ask again" checkbox, and Drop / Cancel
	// buttons. The outcome (whether the drop was confirmed, and the checkbox state) is delivered through the
	// callback the in-game screen wires at registration; the per-drop message is set after the dialog opens.
	// A notification_dialog, so it is modal (dims + blocks the screen) and has no close (X) button - the two
	// buttons are the only way out.
	class drop_confirm_dialog : public notification_dialog
	{
	public:
		explicit drop_confirm_dialog(std::function<void(bool confirmed, bool dont_ask_again)> on_result);

		void set_message(std::string message) { m_message = std::move(message); }
		void on_open(screen_context& ctx) override;
		// no close (X) button - Drop / Cancel are the only way out
		[[nodiscard]] bool shows_close_button() const override { return false; }

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// panel geometry, shared by on_open (fitting) and layout_page (placing) so the two never drift apart
		static constexpr int btn_w = 74; // kit_btn_l
		static constexpr int btn_h = 17;
		static constexpr int btn_gap = 12;
		static constexpr int checkbox_h = 18;

		std::string m_message;
		std::function<void(bool, bool)> m_on_result;
		int m_content_h = 100; // fitted in on_open (message + checkbox + buttons); drives page_content_height + size
		rect m_drop_rect{};
		rect m_cancel_rect{};
		rect m_checkbox_rect{};
		bool m_drop_hover = false;
		bool m_cancel_hover = false;
		bool m_dont_ask = false; // the "Don't ask again" checkbox (applied only when the drop is confirmed)
	};

} // namespace hb::client
