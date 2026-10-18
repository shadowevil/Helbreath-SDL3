#pragma once

#include "content_box.h" // kit_button
#include "overlay.h"
#include "particle_system.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"
#include "ui_colors.h"
#include "ui_controls.h" // checkbox_label_gap
#include "ui_effects.h"
#include "ui_press_state.h"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace hb::client
{

	// The login screen: account and password fields, a "remember username" checkbox, Login / Return. Login
	// walks the connection stages on the overlay, fetches the char-select cache, then enters character select.
	class login_screen final : public screen
	{
	public:
		explicit login_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

	private:
		static constexpr color background_color = ui_colors::screen_backdrop;

		// The panel (reduced 25% from 300x250, dropped to the lower centre); everything inside is relative to it.
		static constexpr rect panel_area{207, 193, 225, 188};

		// the account / password fields and their labels
		static constexpr int field_inset_x = 24;
		static constexpr int field_x = panel_area.x + field_inset_x;
		static constexpr int field_width = panel_area.width - 2 * field_inset_x;
		static constexpr int field_height = 18;
		static constexpr int account_label_y = panel_area.y + 16;
		static constexpr int account_field_y = panel_area.y + 32;
		static constexpr int password_label_y = panel_area.y + 58;
		static constexpr int password_field_y = panel_area.y + 74;
		static constexpr int password_box_index = 1; // m_boxes order: account, password

		// the remember-username checkbox, its label to the right
		static constexpr int checkbox_x = panel_area.x + field_inset_x;
		static constexpr int checkbox_y = panel_area.y + 100;
		// the click target stays the old 18 px square (the box is smaller than that) with the box centred in it
		static constexpr int checkbox_hit_size = 18;

		// Login / Return as kit L buttons, a centred row near the bottom of the panel
		static constexpr int button_gap = 16;
		static constexpr int button_y = panel_area.y + 141;
		static constexpr color label_color = ui_colors::gold_label;
		static constexpr color label_shadow_color = ui_colors::text_shadow;

		// The two wall lanterns, in SOURCE-IMAGE pixels of the 1920x1080 login art, followed through the cover
		// fit (estimated from the art); 25% dimmer than the menu's torches.
		static constexpr std::array<backdrop_flame, 2> lanterns{{
			{580, 250, 0.0},
			{1340, 250, 2.5},
		}};
		static constexpr int glow_texture_size = 128;
		static constexpr backdrop_flame_style lantern_style{.tint = ui_colors::backdrop_flame_tint,
		                                                    .min_intensity = 0.375,           // the menu's 0.5 x 0.75
		                                                    .max_intensity = 0.75};           // the menu's 1.0 x 0.75

		// the remembered username, stored in the client's base directory (the asset root)
		static constexpr std::string_view remembered_file_name = "remembered_account.txt";

		[[nodiscard]] static std::filesystem::path remembered_file(const std::filesystem::path& root);
		[[nodiscard]] static std::string read_remembered(const std::filesystem::path& root);
		static void write_remembered(const std::filesystem::path& root, const std::string& name);
		static void delete_remembered(const std::filesystem::path& root);

		void on_connect();
		void on_return();
		// the wait's Cancel: abandons the login (and any cache sync) and leaves the form idle
		void cancel_login();
		void toggle_remember();
		// After login: fetch the char-select cache (plans/partial/cache-system.md), then enter character select;
		// success, failure and timeout all funnel through enter_character_select.
		void begin_cache_sync();
		void enter_character_select();
		void update_cache_sync(double step_seconds);
		void update_login(double step_seconds);

		[[nodiscard]] rect checkbox_rect();
		void cancel_controls_press(); // a press held when the overlay rose lets go without firing
		// (re)builds the dust for the output size; called on construction and whenever the window changes
		void build_effects(int out_w, int out_h);

		text_box m_account;
		text_box m_password;
		text_box_group m_boxes;
		overlay m_overlay;

		std::unique_ptr<texture> m_glow;         // radial lantern-glow sprite
		int m_glow_size = 0;
		std::unique_ptr<particle_system> m_dust; // ambient dust
		int m_fx_out_w = 0; // the output size m_dust was built for
		int m_fx_out_h = 0;
		double m_elapsed = 0.0; // drives the lantern flicker and dust

		server_request m_request;
		// the second request, after login succeeds: it hash-validates the char-select cache before we leave
		server_request m_cache_request;
		bool m_fetching_cache = false;
		bool m_waiting_shown = false; // the overlay advanced from Connecting to Waiting

		// Login / Return, seated once in the constructor; the remember checkbox's pointer (it toggles on the release)
		kit_button m_login{ui_widgets::kit_btn_l_normal};
		kit_button m_return{ui_widgets::kit_btn_l_normal};
		press_state m_remember_press;

		bool m_remember = false;       // the remember-username checkbox state
		std::string m_remembered_name; // the name currently saved to disk (empty = none)
	};

} // namespace hb::client
