#pragma once

#include "content_box.h" // kit_button
#include "doll.h"
#include "overlay.h"
#include "rich_text.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"
#include "ui_colors.h"

#include "shared/game/direction.h"
#include "shared/game/player.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class sprite;

	// Character selection (original UpdateScreen_OnSelectCharacter, Game.cpp:19963+): a grid of the account's
	// characters as dressed dolls, five action buttons, and the delete-confirm and change-password dialogs.
	class character_select_screen final : public screen
	{
	public:
		explicit character_select_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

	private:
		enum class panel_mode : std::uint8_t
		{
			none,
			confirm_delete,
			change_password,
		};

		// which response the in-flight request expects (one request at a time)
		enum class pending_request : std::uint8_t
		{
			none,
			delete_character,
			change_password,
			entry_login, // HB-0886: the fresh login that mints the ledger row this entry spends
			enter_game,
		};

		enum nav_button : int
		{
			button_start,
			button_new_character,
			button_delete_character,
			button_change_password,
			button_back,
			button_count,
		};

		static constexpr int no_slot = -1;

		// The character grid: 3 x 2 cards in a plain translucent panel with a title plate above. Each card is a
		// standing doll facing south with the name and level beside it; the selected card pulses a glow.
		static constexpr int slot_count = 6;
		static constexpr int grid_cols = 3;
		static constexpr int grid_rows = 2;

		static constexpr int side_margin = 14;                         // panels use more of the screen width
		static constexpr int panel_w = native_width - 2 * side_margin; // 612
		static constexpr float grid_fill_opacity = 0.75f;              // 25% transparent so the backdrop shows
		static constexpr float panel_fill_darken = 0.50f;              // then darken the panel interior (50%)
		static constexpr int title_gap = 2; // px the title plate sits above the grid panel's top edge

		// the grid panel (plain: no header, no ornament), kept compact so the status panel can grow
		static constexpr rect grid_panel{side_margin, 72, panel_w, 221};
		static constexpr int grid_frame_clear = 16; // px to clear the thick frame
		static constexpr int content_pad = 15;      // px the cards are inset from the frame (not flush)
		static constexpr int grid_inset = grid_frame_clear + content_pad;
		static constexpr rect grid_interior{grid_panel.x + grid_inset, grid_panel.y + grid_inset,
		                                    grid_panel.width - 2 * grid_inset, grid_panel.height - 2 * grid_inset};

		// cards sit 1px apart and hug the doll with a few px of padding
		static constexpr int entry_gap = 1;
		static constexpr int entry_inner_pad = 9; // so equipped dolls do not bleed past the card
		static constexpr int entry_w = (grid_interior.width - (grid_cols - 1) * entry_gap) / grid_cols;
		static constexpr int entry_h = (grid_interior.height - (grid_rows - 1) * entry_gap) / grid_rows;

		// the standing doll's measured extent around its foot anchor (from the character art)
		static constexpr std::uint8_t doll_opaque_alpha = 255; // card dolls never fade (the corpse fade is in-world)
		static constexpr std::uint8_t facing_south = static_cast<std::uint8_t>(hb::shared::game::direction::south);
		static constexpr int doll_visible_h = 61;        // standing height in px
		static constexpr int doll_top_above_anchor = 55; // visible top is this far above the foot anchor
		static constexpr int doll_left_of_anchor = 11;   // visible left is this far left of the foot anchor
		static constexpr int doll_right_of_anchor = 12;  // visible right is this far right of the foot anchor

		// within a card: the doll left, the name and level stacked to its right
		static constexpr int doll_text_gap = 8;
		static constexpr int name_above_centre = 14;
		static constexpr int entry_doll_dx = entry_inner_pad + doll_left_of_anchor;                  // doll foot x
		static constexpr int entry_doll_dy = (entry_h - doll_visible_h) / 2 + doll_top_above_anchor; // foot y
		static constexpr int entry_text_dx = entry_doll_dx + doll_right_of_anchor + doll_text_gap;   // name/level x
		static constexpr int entry_name_dy = entry_h / 2 - name_above_centre;
		static constexpr int level_line_gap = 1; // between the name and the level line

		// the account status panel (plain) below the grid, enlarged to fill the screen height
		static constexpr rect status_panel{side_margin, 305, panel_w, 119};

		// the five action buttons along the bottom (kit XL width fits the long labels), a centred row
		static constexpr int nav_button_gap = 6;
		static constexpr int nav_button_y = 438;
		static constexpr std::array<std::string_view, button_count> nav_button_ids{
			"charselect.btn_start", "charselect.btn_new", "charselect.btn_delete", "charselect.btn_password",
			"charselect.btn_logout"};

		// the selected card's glow pulses, a hovered card shows a hint of it; two clicks inside
		// double_click_seconds on one card enter the game
		static constexpr double glow_pulse_speed = 3.2;      // rad/s
		static constexpr double glow_pulse_base = 0.65;      // the pulse swings base +/- depth
		static constexpr double glow_pulse_depth = 0.35;
		static constexpr double full_alpha = 255.0;
		static constexpr double round_to_nearest = 0.5;
		static constexpr int glow_reach = 8; // logical px inside the card; the cards sit 1 px apart, so it stays inside
		static constexpr std::uint8_t hover_glow_alpha = 60; // just a hint of the selection glow on hover
		static constexpr double double_click_seconds = 0.35;
		static constexpr double never_clicked_at = -10.0;    // far enough back that no first click is a double

		// The two dialogs: centred content-box panels (header 2 label, no ornament) sharing a button margin; each
		// answers with a pair of kit L buttons.
		static constexpr int dialog_content_top = 44;          // first content row below the panel top edge
		static constexpr int dialog_button_gap = 24;           // gap inside a pair of dialog buttons
		static constexpr int dialog_button_bottom_margin = 22; // button bottom edge to the panel bottom

		// the delete-confirm dialog: the name line and the question, vertically centred; Yes / No
		static constexpr int delete_panel_w = 315;
		static constexpr int delete_panel_h = 171;
		static constexpr rect delete_area{(native_width - delete_panel_w) / 2, (native_height - delete_panel_h) / 2,
		                                  delete_panel_w, delete_panel_h};
		static constexpr int delete_row_leading = 6;       // extra space under each text row
		static constexpr int delete_buttons_clearance = 12; // the text block stays this far above the buttons
		// after the name label: the character name (argument {}) in the value colour (text_colors "parchment")
		static constexpr std::string_view delete_name_markup = " [parchment]{}[/]";

		// the change-password dialog: the account row, three password inputs, guidance lines; Change / Cancel
		static constexpr int password_panel_w = 322;
		static constexpr int password_panel_h = 255;
		static constexpr rect password_area{(native_width - password_panel_w) / 2,
		                                    (native_height - password_panel_h) / 2, password_panel_w,
		                                    password_panel_h};
		static constexpr int password_label_x = password_area.x + 53;
		static constexpr int password_value_x = password_area.x + 161;
		static constexpr int password_field_x = password_area.x + 157;
		static constexpr int password_text_center_x = password_area.x + 161; // ~ panel centre
		static constexpr int password_field_w = 115;
		static constexpr int password_field_h = 20;
		static constexpr std::size_t password_row_count = 4;
		// the account row's read-only value sits where a field would, one row above the first input
		static constexpr rect password_account_rect{password_field_x, password_area.y + 39, password_field_w,
		                                            password_field_h};
		static constexpr std::array<rect, 3> password_field_rects{{
			{password_field_x, password_area.y + 63, password_field_w, password_field_h},
			{password_field_x, password_area.y + 87, password_field_w, password_field_h},
			{password_field_x, password_area.y + 111, password_field_w, password_field_h}}};
		static constexpr int password_match_y = password_area.y + 142;
		static constexpr int password_hint1_y = password_area.y + 160;
		static constexpr int password_hint2_y = password_area.y + 175;
		static constexpr int password_warning_y = password_area.y + 192;
		static constexpr std::array<std::string_view, password_row_count> password_label_ids{
			"charselect.password_account", "charselect.password_old", "charselect.password_new",
			"charselect.password_confirm"};
		static constexpr std::size_t password_max = hb::shared::net::account_password_size;

		// Page geometry: a card is 0..5 left-to-right, top-to-bottom; a button is 0..4.
		[[nodiscard]] static rect entry_rect(int slot);
		[[nodiscard]] static int slot_at(int x, int y);   // no_slot when none
		void layout_buttons(); // seat every kit button once (the 4:3 view and both dialogs never move)
		void cancel_controls_press(); // a press held when a dialog or the overlay rose lets go without firing
		// Start and Delete Character act on the selected card, so an empty one leaves them disabled (HB-0104)
		[[nodiscard]] bool has_selected_character() const;
		[[nodiscard]] bool nav_button_enabled(int button) const;

		// Input: the modal dialogs first, then the grid and the action buttons.
		void handle_delete_confirm_event(const event& incoming);
		void handle_password_change_event(const event& incoming);
		void handle_grid_key(key_code key);
		void handle_page_click(int x, int y);
		void activate_button(int button);

		void rebuild_slot_dolls();
		void open_delete_confirm();
		void open_password_change();
		void close_panel();

		// Requests and their answers (one in flight at a time).
		void send_delete(const std::string& name);
		void send_password_change(const std::string& old_password, const std::string& new_password);
		// `force_logout` true only from the player's click on the already-in-game popup's Force logout (HB-0900)
		void send_enter_game(bool force_logout = false);
		// The account already has a character in the world: name it and offer Force logout / Cancel.
		void offer_force_logout(const std::string& in_use_character);
		// HB-0886: a ledger id admits one world entry, so every entry first logs in afresh for a new one
		void send_entry_request();
		bool on_entry_login_response(const hb::shared::net::message& incoming);
		void submit_password_form();
		void finish_request(std::string_view lang_id, bool success);
		// a wait's Cancel: abandons the request in flight and returns to the idle page
		void cancel_request();
		[[nodiscard]] std::string_view pending_title_id() const;
		// HB-0573 v2: true = the clock_skew reply is consumed (resent, or the connect failed and was shown)
		[[nodiscard]] bool resend_after_skew(std::uint32_t server_window);
		// each returns false when `incoming` is not its response, so the caller keeps looking
		bool on_delete_response(const hb::shared::net::message& incoming);
		bool on_password_response(const hb::shared::net::message& incoming);
		bool on_enter_game_response(const hb::shared::net::message& incoming);
		[[nodiscard]] static std::string_view enter_game_failure_id(hb::shared::net::enter_game_result result);

		void render_character_cards(renderer& target);
		void render_delete_confirm(renderer& target);
		void render_password_change(renderer& target);

		// the action row, then each dialog's answer pair; all fire on a release inside their own press
		std::array<kit_button, button_count> m_nav_buttons{
			kit_button{ui_widgets::button_width::xl}, kit_button{ui_widgets::button_width::xl},
			kit_button{ui_widgets::button_width::xl}, kit_button{ui_widgets::button_width::xl},
			kit_button{ui_widgets::button_width::xl}};
		kit_button m_delete_yes{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_delete_no{ui_widgets::button_width::l};
		kit_button m_password_change{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_password_cancel{ui_widgets::button_width::l};

		std::vector<hb::shared::game::player> m_characters; // one per filled slot
		std::vector<doll> m_slot_dolls;
		std::vector<std::string> m_slot_levels; // formatted once per roster change

		panel_mode m_mode = panel_mode::none;
		std::string m_delete_name; // the character the query is about
		std::array<rich_text::paragraph, 2> m_delete_text;   // the name line and the question, laid out once
		std::array<rich_text::paragraph, 4> m_password_text; // match line, two hints, the warning
		text_box m_old_password;
		text_box m_new_password;
		text_box m_confirm_password;
		text_box_group m_password_boxes;

		server_request m_request;
		pending_request m_pending = pending_request::none;
		bool m_force_logout_next = false; // the next enter_game_request carries force_logout (set by the player's click only)
		std::string m_pending_password; // a password change's new password, adopted into the session on success

		overlay m_overlay;
		double m_anim_elapsed = 0.0;     // drives the selected-slot glow pulse and double-click timing
		int m_last_click_slot = no_slot; // last slot clicked, for double-click (select + enter) detection
		double m_last_click_at = never_clicked_at;
		int m_selected_slot = 0; // sticky like the original's focus
	};

} // namespace hb::client
