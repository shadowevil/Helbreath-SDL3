#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"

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
		explicit connection_lost_dialog(std::function<void()> on_acknowledge);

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
		// wide enough for the message to sit on one or two lines
		static constexpr int content_width = 260;
		// the message is centred within this band above the button
		static constexpr int message_band_height = 44;
		// space between the message band and the button, and under the button to the panel's inner edge
		static constexpr int button_gap = 6;
		static constexpr int bottom_gap = 4;
		static constexpr int line_gap = 2; // extra px between wrapped message lines

		void acknowledge();

		std::function<void()> m_on_acknowledge;
		rich_text::paragraph m_body;      // the message, laid out once in on_open
		int m_block_height = 0;           // the wrapped message's height, centred in the message band
		int m_button_h = 0; // the kit frame's own height, measured once in on_open
		kit_button m_ok{ui_widgets::kit_btn_l_normal, kit_button_role::primary};
		bool m_acknowledged = false; // one acknowledgement only: the screen is already on its way out
	};

} // namespace hb::client
