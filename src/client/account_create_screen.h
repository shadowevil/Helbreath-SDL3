#pragma once

#include "content_box.h" // kit_button
#include "overlay.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"
#include "ui_colors.h"

#include "shared/net/protocol.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace hb::client
{

	// Account creation: a panel of four fields (username, password, confirm, email) and Create / Clear /
	// Cancel. Create talks to the login server; progress and the answer show on the modal overlay.
	class account_create_screen final : public screen
	{
	public:
		explicit account_create_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

	private:
		enum form_button : int
		{
			button_create,
			button_clear,
			button_cancel,
			button_count,
		};

		static constexpr color background_color = ui_colors::screen_backdrop;
		static constexpr color label_color = ui_colors::gold_label;
		static constexpr color label_shadow_color = ui_colors::text_shadow;

		// the panel sits right of centre so the background art stays visible
		static constexpr rect panel_area{310, 84, 300, 330};

		static constexpr std::size_t field_count = 4;
		static constexpr int field_x = 340;
		static constexpr int field_width = 240;
		static constexpr int field_height = 20;
		static constexpr int label_to_box = 16;
		static constexpr std::array<int, field_count> field_ys{146, 194, 242, 290}; // box tops; labels sit above

		// Create / Clear / Cancel as kit L buttons (their frame's own size), a row near the bottom of the panel
		static constexpr int button_y = 374;
		static constexpr std::array<int, button_count> button_xs{337, 423, 509};
		static constexpr std::array<std::string_view, button_count> button_label_ids{
			"account.button_create", "account.button_clear", "account.button_cancel"};

		// field caps come from the wire format, so the text boxes cannot overfill it
		static constexpr std::size_t username_max = hb::shared::net::account_name_size;
		static constexpr std::size_t password_max = hb::shared::net::account_password_size;
		static constexpr std::size_t email_max = hb::shared::net::account_email_size;

		void activate(form_button button);
		void cancel_controls_press(); // a press held when the overlay rose lets go without firing
		void on_create();
		void on_clear();
		void on_cancel();
		void finish_request(std::string_view lang_id, bool success);

		text_box m_username;
		text_box m_password;
		text_box m_confirm;
		text_box m_email;
		text_box_group m_boxes;
		overlay m_overlay;
		server_request m_request;
		std::array<kit_button, button_count> m_buttons{kit_button{ui_widgets::kit_btn_l_normal},
		                                               kit_button{ui_widgets::kit_btn_l_normal},
		                                               kit_button{ui_widgets::kit_btn_l_normal}};
		// the password cap, said on the label row (HB-0107): built and right-aligned to the field once
		std::string m_password_hint;
		int m_password_hint_x = field_x;
	};

} // namespace hb::client
