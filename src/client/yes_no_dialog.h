#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"
#include "ui_controls.h" // checkbox_label_gap
#include "ui_message_popup.h" // message_popup_body - the kit popup layout

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace hb::client
{

	struct screen_context;

	// What a Yes/No confirm shows: its id, the lang ids of its title and buttons, and whether it offers "Don't ask again".
	struct yes_no_spec
	{
		dialog_id id = dialog_id::drop_confirm;
		std::string_view title_id;
		std::string_view yes_id;
		std::string_view no_id;
		std::string_view dont_ask_id; // empty = no "Don't ask again" row
	};

	// The modal Yes/No confirm (drop an item, request citizenship): message, the optional "Don't ask again" checkbox,
	// a bold Yes and a No (Escape does what No does), reporting to the in-game screen's callback
	// (see .claude/design/decisions/dialog-base-and-routing.md)
	class yes_no_dialog : public notification_dialog
	{
	public:
		yes_no_dialog(yes_no_spec spec, std::function<void(bool confirmed, bool dont_ask_again)> on_result);

		// a lang.json template and its arguments (an item name: server content, inserted as data, never parsed), with
		// an optional ink per argument (HB-0840: the name in its tint; empty = the body's ink)
		void set_message(std::string message, std::vector<std::string> arguments = {},
		                 std::vector<std::optional<color>> argument_inks = {})
		{
			m_message = std::move(message);
			m_arguments = std::move(arguments);
			m_argument_inks = std::move(argument_inks);
			m_fitted = false; // fit_content re-measures the wrapped body before the next draw
		}
		void on_open(screen_context& ctx) override;
		void fit_content(screen_context& ctx) override;
		// no close (X) button - Yes / No (or Escape) are the way out
		[[nodiscard]] bool shows_close_button() const override { return false; }

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// one answer, by button or Escape: the callback, then close (don't-ask-again rides a confirmed answer only)
		void answer(bool confirmed);
		[[nodiscard]] bool has_dont_ask() const { return !m_spec.dont_ask_id.empty(); }

		// panel geometry, shared by on_open (fitting) and layout_page (placing) so the two never drift apart; the
		// buttons are button_width::l, sized from their frame
		static constexpr ui_widgets::button_width answer_width = ui_widgets::button_width::l;
		static constexpr int checkbox_h = 18;
		static constexpr int checkbox_to_button_gap = 6;
		static constexpr int checkbox_side_inset = 8;   // the checkbox row's inset from each side of the content
		static constexpr int placeholder_width = 240;   // the size minted with, before on_open fits it
		static constexpr int placeholder_height = 140;
		static constexpr int placeholder_content_h = 100;

		yes_no_spec m_spec;
		std::string m_message;
		std::vector<std::string> m_arguments;
		std::vector<std::optional<color>> m_argument_inks;
		message_popup_body m_body;
		std::function<void(bool, bool)> m_on_result;
		int m_content_h = placeholder_content_h; // fitted in fit_content (message + optional checkbox + buttons); drives page_content_height + size
		kit_button m_yes{answer_width, kit_button_role::primary};
		kit_button m_no{answer_width, kit_button_role::secondary};
		bool m_fitted = false; // m_content_h matches the current message, line height and UI scale
		int m_fitted_line = 0;
		float m_fitted_scale = 0.0f;
		toggle m_dont_ask; // the "Don't ask again" checkbox (applied only on a confirm)
	};

} // namespace hb::client
