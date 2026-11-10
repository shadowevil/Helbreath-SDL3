#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"
#include "ui_message_popup.h" // message_popup_body - the kit popup layout

#include "renderer.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// The "connection lost" notice: a modal centred over the frozen world behind a 50% scrim, with one OK
	// button at the bottom centre. OK, Enter and Escape all run the same acknowledgement callback.
	class connection_lost_dialog : public notification_dialog
	{
	public:
		// `body_id` is the lang.json key of the notice text (the drop's cause picks it)
		connection_lost_dialog(std::function<void()> on_acknowledge, std::string body_id);

		void on_open(screen_context& ctx) override; // fits + centres against the live UI width, once
		[[nodiscard]] bool shows_close_button() const override { return false; } // OK is the only way out
		[[nodiscard]] std::optional<color> modal_backdrop() const override; // the 50% scrim, not the standard veil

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
		void acknowledge();

		std::function<void()> m_on_acknowledge;
		std::string m_body_id;
		message_popup_body m_body; // the message, laid out once in on_open
		kit_button m_ok{ui_widgets::button_width::l, kit_button_role::primary};
		bool m_acknowledged = false; // one acknowledgement only: the screen is already on its way out
	};

} // namespace hb::client
