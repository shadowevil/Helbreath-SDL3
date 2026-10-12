#pragma once

#include "dialog.h"
#include "ui_controls.h" // checkbox_label_gap

#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// The modal "drop this item?" confirm: message, "Don't ask again" checkbox, a bold Drop and Cancel (Escape does
	// what Cancel does), reporting to the in-game screen's callback (see .claude/design/decisions/dialog-base-and-routing.md)
	class drop_confirm_dialog : public notification_dialog
	{
	public:
		explicit drop_confirm_dialog(std::function<void(bool confirmed, bool dont_ask_again)> on_result);

		// a lang.json template and its arguments (an item name: server content, inserted as data, never parsed)
		void set_message(std::string message, std::vector<std::string> arguments = {})
		{
			m_message = std::move(message);
			m_arguments = std::move(arguments);
		}
		void on_open(screen_context& ctx) override;
		// no close (X) button - Drop / Cancel (or Escape) are the way out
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
		// one answer, by button or Escape: the callback, then close (don't-ask-again rides a confirmed drop only)
		void answer(bool drop, screen_context& ctx);

		// panel geometry, shared by on_open (fitting) and layout_page (placing) so the two never drift apart
		static constexpr int btn_w = 74; // kit_btn_l
		static constexpr int btn_h = 17;
		static constexpr int btn_gap = 12;
		static constexpr int checkbox_h = 18;
		static constexpr int message_lines = 2;         // sized for the worst case: the message is set after open
		static constexpr int content_top_pad = 6;
		static constexpr int message_line_gap = 2;      // extra px between wrapped message lines
		static constexpr int message_to_checkbox_gap = 8;
		static constexpr int checkbox_to_button_gap = 6;
		static constexpr int btn_bottom_pad = 4;
		static constexpr int checkbox_side_inset = 8;   // the checkbox row's inset from each side of the content
		static constexpr int placeholder_width = 240;   // the size minted with, before on_open fits it
		static constexpr int placeholder_height = 140;
		static constexpr int placeholder_content_h = 100;

		std::string m_message;
		std::vector<std::string> m_arguments;
		rich_text::paragraph m_body;
		std::function<void(bool, bool)> m_on_result;
		int m_content_h = placeholder_content_h; // fitted in on_open (message + checkbox + buttons); drives page_content_height + size
		rect m_drop_rect{};
		rect m_cancel_rect{};
		rect m_checkbox_rect{};
		bool m_drop_hover = false;
		bool m_cancel_hover = false;
		bool m_checkbox_hover = false; // the cursor is on the checkbox row: the box brightens
		bool m_dont_ask = false; // the "Don't ask again" checkbox (applied only when the drop is confirmed)
	};

} // namespace hb::client
