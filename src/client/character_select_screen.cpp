#include "character_select_screen.h"

#include "character_create_screen.h"
#include "in_game_screen.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h"
#include "content_cache.h" // content_localization::resolve (localized map name on the card)
#include "entity_renderer.h"
#include "item_catalog.h" // display_id -> on-character model (dressed slot doll)
#include "lang.h"
#include "login_screen.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/localization.h" // ns_map / field_name (resolve the localized map name on the card)
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr color background_color{0, 0, 0, 255};
		constexpr int view_width = 640;  // the 640x480 logical view (the HD backdrop scales to fill it)
		constexpr int view_height = 480;

		// Diablo-2-LoD-style character grid: 3 columns x 2 rows (max 6) in a plain, semi-transparent content-box
		// panel with a standalone title label plate above it. Each entry shows a standing paper doll facing south, a
		// bold white name and its level beside it. The whole entry-set is inset from the panel border by a content
		// padding so it is not flush; entries sit 1px apart and hug their doll with only a few px of inner padding.
		// The selected entry gets a pulsing 8-slice glow and a hovered one a faint hint of the same glow.
		constexpr int slot_count = 6;
		constexpr int grid_cols = 3;
		constexpr int grid_rows = 2;

		constexpr int side_margin = 14;                // panels use more of the screen width
		constexpr int panel_w = view_width - 2 * side_margin; // 612
		constexpr float grid_fill_opacity = 0.75f;     // 25% transparent so the background shows through
		constexpr float panel_fill_darken = 0.50f;     // then darken the panel interior (50%)

		// the character grid panel (plain: no header / no bottom ornament), kept compact so the status panel can grow
		constexpr rect grid_panel{side_margin, 72, panel_w, 221};
		constexpr int grid_frame_clear = 16; // px to clear the thick frame
		constexpr int content_pad = 15;      // px the whole entry-set is inset from the frame's inner edge (not flush)
		constexpr int grid_inset = grid_frame_clear + content_pad;
		constexpr rect grid_interior{grid_panel.x + grid_inset, grid_panel.y + grid_inset,
		                             grid_panel.width - 2 * grid_inset, grid_panel.height - 2 * grid_inset};

		// entries: each cell sits 1px from its neighbours and hugs the doll with a few px of inner padding
		constexpr int entry_gap = 1;
		constexpr int entry_inner_pad = 9; // a few px of breathing room so equipped dolls do not bleed past the cell
		constexpr int entry_w = (grid_interior.width - (grid_cols - 1) * entry_gap) / grid_cols;
		constexpr int entry_h = (grid_interior.height - (grid_rows - 1) * entry_gap) / grid_rows;
		// the standing doll's measured extent relative to its foot anchor (from the character art)
		constexpr std::uint8_t doll_opaque_alpha = 255; // the card dolls never fade (the corpse fade is an in-world thing)
		constexpr int doll_visible_h = 61;        // standing height in px
		constexpr int doll_top_above_anchor = 55; // visible top is this far above the foot anchor
		constexpr int doll_left_of_anchor = 11;   // visible left is this far left of the foot anchor
		constexpr int doll_right_of_anchor = 12;  // visible right is this far right of the foot anchor
		// within an entry: doll on the left (hugged by the inner padding), name + level stacked to its right
		constexpr int entry_doll_dx = entry_inner_pad + doll_left_of_anchor;                   // doll foot x from entry left
		constexpr int entry_doll_dy = (entry_h - doll_visible_h) / 2 + doll_top_above_anchor;  // foot y (doll centred)
		constexpr int entry_text_dx = entry_doll_dx + doll_right_of_anchor + 8;                // name/level x from entry left
		constexpr int entry_name_dy = entry_h / 2 - 14;                                        // name y from the entry top
		constexpr int entry_level_dy = entry_h / 2 + 4;                                        // level y from the entry top

		// the account status panel (plain), below the grid - enlarged to fill the screen height (account notices)
		constexpr rect status_panel{side_margin, 305, panel_w, 119};

		// the five action buttons, horizontal along the bottom (kit XL width fits the long labels)
		constexpr int button_count = 5;
		constexpr int nav_button_w = 118;
		constexpr int nav_button_h = 18;
		constexpr int nav_button_gap = 6;
		constexpr int nav_button_y = 438;
		constexpr int nav_buttons_total = button_count * nav_button_w + (button_count - 1) * nav_button_gap;
		constexpr int nav_button_first_x = (view_width - nav_buttons_total) / 2;

		constexpr int button_start = 0;
		constexpr int button_new_character = 1;
		constexpr int button_delete_character = 2;
		constexpr int button_change_password = 3;
		constexpr int button_back = 4;
		constexpr std::array<std::string_view, button_count> nav_button_ids{"charselect.btn_start", "charselect.btn_new",
		                                                             "charselect.btn_delete", "charselect.btn_password",
		                                                             "charselect.btn_logout"};

		// the selected entry's glow pulses; a hovered entry shows a faint hint of the same glow; two clicks on an
		// entry within this window are a double-click (enter)
		constexpr double glow_pulse_speed = 3.2;        // rad/s
		constexpr std::uint8_t hover_glow_alpha = 60;   // just a hint of the selection glow on hover
		constexpr double double_click_seconds = 0.35;
		constexpr color name_color{255, 255, 255, 255};  // bold white character name
		constexpr color level_color{214, 198, 168, 255}; // softer level line
		constexpr color subtext_color{176, 168, 152, 255}; // gray/off-white subtext (level + map, smaller than the name)
		constexpr int title_gap = 2; // px the title plate sits above the grid panel's top edge (no overlap)

		// the on-screen rect of a grid entry (0..5, left-to-right top-to-bottom), 1px gaps between
		[[nodiscard]] rect entry_rect(int slot)
		{
			const int col = slot % grid_cols;
			const int row = slot / grid_cols;
			return rect{grid_interior.x + col * (entry_w + entry_gap), grid_interior.y + row * (entry_h + entry_gap),
			            entry_w, entry_h};
		}

		// the on-screen rect of action button `index` (0..4)
		[[nodiscard]] rect nav_button_rect(int index)
		{
			return rect{nav_button_first_x + index * (nav_button_w + nav_button_gap), nav_button_y, nav_button_w,
			            nav_button_h};
		}

		// the grid entry under (x, y) in screen coords, or -1
		[[nodiscard]] int slot_at(int x, int y)
		{
			for (int i = 0; i < slot_count; ++i)
			{
				if (entry_rect(i).contains(x, y))
				{
					return i;
				}
			}
			return -1;
		}

		// the 8-slice pulsing glow around a slot: corners 1:1, edges stretched, all modulated by `alpha`
		void draw_select_glow(renderer& target, sprite& glow, const rect& area, std::uint8_t alpha)
		{
			const color tint{255, 255, 255, alpha};
			const int cw = glow.get_frame(ui_widgets::glow_tl).logical_width();
			const int ch = glow.get_frame(ui_widgets::glow_tl).logical_height();
			const int rx = area.x + area.width - cw;
			const int by = area.y + area.height - ch;
			glow.draw_tinted(target, ui_widgets::glow_tl, area.x, area.y, tint);
			glow.draw_tinted(target, ui_widgets::glow_tr, rx, area.y, tint);
			glow.draw_tinted(target, ui_widgets::glow_bl, area.x, by, tint);
			glow.draw_tinted(target, ui_widgets::glow_br, rx, by, tint);
			glow.draw_tinted_scaled(target, ui_widgets::glow_t, rect{area.x + cw, area.y, area.width - 2 * cw, ch}, tint);
			glow.draw_tinted_scaled(target, ui_widgets::glow_b, rect{area.x + cw, by, area.width - 2 * cw, ch}, tint);
			glow.draw_tinted_scaled(target, ui_widgets::glow_l, rect{area.x, area.y + ch, cw, area.height - 2 * ch}, tint);
			glow.draw_tinted_scaled(target, ui_widgets::glow_r, rect{rx, area.y + ch, cw, area.height - 2 * ch}, tint);
		}

		// both dialogs are content-box panels (thick frame + header 2 label, no bottom ornament), CENTERED on
		// screen, with the same button bottom margin. The kit L button is 74x17.
		constexpr int query_button_width = 74, query_button_height = 17;
		// dialog text reads on the dark content-box interior (the parchment inks are for the page art)
		constexpr color dialog_label = ui_colors::panel_hint;
		constexpr color dialog_value = ui_colors::panel_body;
		constexpr color dialog_good = ui_colors::dialog_good;
		constexpr color dialog_bad = ui_colors::dialog_bad;
		constexpr color dialog_veil{0, 0, 0, 140}; // dims the page behind a modal dialog (matches the overlay)
		constexpr int dialog_content_top = 44;          // first content row below the panel top edge
		constexpr int dialog_button_gap = 24;           // gap inside a pair of dialog buttons
		constexpr int dialog_button_bottom_margin = 22; // button bottom edge to the panel bottom (same for every dialog)

		[[nodiscard]] constexpr rect centered_dialog(int w, int h)
		{
			return rect{(view_width - w) / 2, (view_height - h) / 2, w, h};
		}
		[[nodiscard]] constexpr int dialog_buttons_y(const rect& area)
		{
			return area.y + area.height - dialog_button_bottom_margin - query_button_height;
		}
		[[nodiscard]] constexpr int dialog_pair_left(const rect& area)
		{
			return area.x + (area.width - (2 * query_button_width + dialog_button_gap)) / 2;
		}

		// the delete-character confirm dialog (name line + question, vertically centred; Yes / No)
		constexpr int delete_panel_w = 315, delete_panel_h = 171;
		constexpr rect delete_area = centered_dialog(delete_panel_w, delete_panel_h);
		constexpr int delete_buttons_y = dialog_buttons_y(delete_area);
		constexpr int delete_yes_x = dialog_pair_left(delete_area);
		constexpr int delete_no_x = delete_yes_x + query_button_width + dialog_button_gap;

		// the change-password dialog: account row plus three password inputs, guidance lines, Change / Cancel
		constexpr int password_panel_w = 322, password_panel_h = 255;
		constexpr rect password_area = centered_dialog(password_panel_w, password_panel_h);
		constexpr int password_label_x = password_area.x + 53;
		constexpr int password_value_x = password_area.x + 161;
		constexpr int password_field_x = password_area.x + 157;
		constexpr int password_text_center_x = password_area.x + 161; // ~ panel centre
		constexpr std::array<int, 4> password_row_ys{password_area.y + 43, password_area.y + 67, password_area.y + 91,
		                                       password_area.y + 115};
		constexpr std::array<rect, 3> password_field_rects{{{password_field_x, password_area.y + 63, 115, 20},
		                                             {password_field_x, password_area.y + 87, 115, 20},
		                                             {password_field_x, password_area.y + 111, 115, 20}}};
		constexpr int password_match_y = password_area.y + 142;
		constexpr int password_hint1_y = password_area.y + 160;
		constexpr int password_hint2_y = password_area.y + 175;
		constexpr int password_warning_y = password_area.y + 192;
		constexpr int password_buttons_y = dialog_buttons_y(password_area);
		constexpr int password_change_x = dialog_pair_left(password_area);
		constexpr int password_cancel_x = password_change_x + query_button_width + dialog_button_gap;
		constexpr std::array<std::string_view, 4> password_label_ids{"charselect.password_account", "charselect.password_old",
		                                                       "charselect.password_new", "charselect.password_confirm"};
		constexpr std::size_t password_max = hb::shared::net::account_password_size;


		int button_at(int x, int y)
		{
			for (int i = 0; i < button_count; ++i)
			{
				if (nav_button_rect(i).contains(x, y))
				{
					return i;
				}
			}
			return -1;
		}

		bool inside_button(int x, int y, int button_x, int button_y)
		{
			return rect{button_x, button_y, query_button_width, query_button_height}.contains(x, y);
		}

	} // namespace

	character_select_screen::character_select_screen(screen_context& context)
		: screen(context),
		  m_old_password(password_field_rects[0], context.font_regular, true, password_max),
		  m_new_password(password_field_rects[1], context.font_regular, true, password_max),
		  m_confirm_password(password_field_rects[2], context.font_regular, true, password_max),
		  m_overlay(context.font_regular, context.font_title, context.ui_widgets[ui_widgets::content_box])
	{
		m_password_boxes.add(m_old_password);
		m_password_boxes.add(m_new_password);
		m_password_boxes.add(m_confirm_password);
		rebuild_slot_dolls();
	}

	void character_select_screen::rebuild_slot_dolls()
	{
		namespace game = hb::shared::game;

		m_slot_dolls.clear();
		m_slot_levels.clear();
		m_characters.clear();
		const auto& summaries = m_context.session.characters;
		m_characters.resize(summaries.size());

		for (std::size_t i = 0; i < summaries.size() && i < slot_count; ++i)
		{
			game::player& character = m_characters[i];
			character.look() = summaries[i].look;
			// stand still, facing south (toward the camera); no walking, no rotation
			character.start_action(game::entity_action::stand_peace);
			character.set_direction(4); // 4 = south
			const rect entry = entry_rect(static_cast<int>(i));
			m_slot_dolls.emplace_back(character, entry.x + entry_doll_dx, entry.y + entry_doll_dy);
			const int level = summaries[i].level;
			// already abbreviated ("Lv. N"); drawn in the smaller subtext font under the name, beside the map line
			m_slot_levels.push_back(std::vformat(lang::get("charselect.level"), std::make_format_args(level)));
		}
	}

	void character_select_screen::handle_event(const event& incoming)
	{
		if (m_overlay.handle_event(incoming))
		{
			return;
		}

		// modal panels above the page
		if (m_mode == panel_mode::confirm_delete)
		{
			if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
			{
				close_panel();
				return;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				if (inside_button(incoming.x, incoming.y, delete_yes_x, delete_buttons_y))
				{
					m_context.audio.play_ui_click();
					send_delete(m_delete_name);
				}
				else if (inside_button(incoming.x, incoming.y, delete_no_x, delete_buttons_y))
				{
					m_context.audio.play_ui_click();
					close_panel();
				}
			}
			return;
		}
		if (m_mode == panel_mode::change_password)
		{
			if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
			{
				close_panel();
				return;
			}
			if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
			{
				submit_password_form();
				return;
			}
			if (m_password_boxes.handle_event(incoming))
			{
				return;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				if (inside_button(incoming.x, incoming.y, password_change_x, password_buttons_y))
				{
					m_context.audio.play_ui_click();
					submit_password_form();
				}
				else if (inside_button(incoming.x, incoming.y, password_cancel_x, password_buttons_y))
				{
					m_context.audio.play_ui_click();
					close_panel();
				}
			}
			return;
		}

		// ESC returns to the menu
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			m_context.manager.set_screen<main_menu_screen>();
			return;
		}

		// keyboard navigation of the 3x2 grid; Enter enters the game with the selected character
		if (incoming.type == event_type::key_down)
		{
			const int filled = static_cast<int>(m_slot_dolls.size());
			int col = m_selected_slot % grid_cols;
			int row = m_selected_slot / grid_cols;
			bool moved = false;
			switch (incoming.key)
			{
			case key_code::left:
				col = std::max(0, col - 1);
				moved = true;
				break;
			case key_code::right:
				col = std::min(grid_cols - 1, col + 1);
				moved = true;
				break;
			case key_code::up:
				row = std::max(0, row - 1);
				moved = true;
				break;
			case key_code::down:
				row = std::min(grid_rows - 1, row + 1);
				moved = true;
				break;
			case key_code::enter:
				send_enter_game();
				return;
			default:
				break;
			}
			if (moved)
			{
				const int target = row * grid_cols + col;
				if (target < filled) // only land on a filled slot
				{
					m_selected_slot = target;
				}
				return;
			}
		}

		// click a slot to select; double-click a slot to enter; otherwise a button click acts
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			const int slot = slot_at(incoming.x, incoming.y);
			if (slot >= 0 && static_cast<std::size_t>(slot) < m_slot_dolls.size())
			{
				const bool double_click =
					slot == m_last_click_slot && (m_anim_elapsed - m_last_click_at) <= double_click_seconds;
				m_selected_slot = slot;
				m_last_click_slot = slot;
				m_last_click_at = m_anim_elapsed;
				if (double_click)
				{
					send_enter_game();
				}
				return;
			}
			const int button = button_at(incoming.x, incoming.y);
			if (button >= 0)
			{
				activate_button(button);
			}
		}
	}

	void character_select_screen::activate_button(int button)
	{
		m_context.audio.play_ui_click();
		switch (button)
		{
		case button_new_character:
			m_context.manager.set_screen<character_create_screen>();
			break;
		case button_delete_character:
			open_delete_confirm();
			break;
		case button_change_password:
			open_password_change();
			break;
		case button_start:
			send_enter_game();
			break;
		case button_back:
			m_context.manager.set_screen<main_menu_screen>(); // original: back to the menu
			break;
		default:
			break;
		}
	}

	void character_select_screen::open_delete_confirm()
	{
		const auto& characters = m_context.session.characters;
		if (static_cast<std::size_t>(m_selected_slot) >= characters.size())
		{
			m_overlay.show_message(lang::get("charselect.title"), lang::get("charselect.no_character"));
			return;
		}
		m_delete_name = characters[static_cast<std::size_t>(m_selected_slot)].name;
		m_mode = panel_mode::confirm_delete;
	}

	void character_select_screen::open_password_change()
	{
		m_old_password.clear();
		m_new_password.clear();
		m_confirm_password.clear();
		m_password_boxes.activate(0);
		m_mode = panel_mode::change_password;
	}

	void character_select_screen::close_panel()
	{
		m_mode = panel_mode::none;
		m_old_password.set_active(false);
		m_new_password.set_active(false);
		m_confirm_password.set_active(false);
	}

	void character_select_screen::send_delete(const std::string& name)
	{
		if (m_request.active())
		{
			return;
		}
		hb::shared::net::delete_character_request request;
		request.account = m_context.session.account;
		request.password = m_context.session.password;
		request.name = name;
		m_pending = pending_request::delete_character;
		if (!m_request.begin(request.serialize()))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("charselect.delete_title"), lang::get("charselect.deleting"));
	}

	void character_select_screen::submit_password_form()
	{
		if (m_new_password.get_value() != m_confirm_password.get_value())
		{
			m_overlay.show_message(lang::get("charselect.password_title"),
			                       lang::get("charselect.password_mismatch"));
			return;
		}
		if (m_new_password.get_value().size() < hb::shared::net::account_password_min_size)
		{
			m_overlay.show_message(lang::get("charselect.password_title"),
			                       lang::get("charselect.password_invalid"));
			return;
		}
		send_password_change(m_old_password.get_value(), m_new_password.get_value());
	}

	void character_select_screen::send_password_change(const std::string& old_password,
	                                                   const std::string& new_password)
	{
		if (m_request.active())
		{
			return;
		}
		hb::shared::net::change_password_request request;
		request.account = m_context.session.account;
		request.old_password = old_password;
		request.new_password = new_password;
		m_pending = pending_request::change_password;
		if (!m_request.begin(request.serialize()))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("charselect.password_title"),
		                    lang::get("charselect.password_changing"));
		// remembered on success so subsequent requests re-authenticate correctly
		m_context.session.password = new_password;
	}

	void character_select_screen::send_enter_game()
	{
		if (m_request.active())
		{
			return;
		}
		const auto& characters = m_context.session.characters;
		if (static_cast<std::size_t>(m_selected_slot) >= characters.size())
		{
			m_overlay.show_message(lang::get("charselect.title"), lang::get("charselect.no_character"));
			return;
		}
		hb::shared::net::enter_game_request request;
		request.account = m_context.session.account;
		request.password = m_context.session.password;
		request.character = characters[static_cast<std::size_t>(m_selected_slot)].name;
		m_pending = pending_request::enter_game;
		if (!m_request.begin(request.serialize()))
		{
			finish_request("account.error_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("entergame.title"), lang::get("world.entering"));
	}

	void character_select_screen::finish_request(std::string_view lang_id, bool success)
	{
		m_request.finish();
		if (success)
		{
			close_panel();
		}
		std::string_view title_id = "charselect.title";
		switch (m_pending)
		{
		case pending_request::delete_character:
			title_id = "charselect.delete_title";
			break;
		case pending_request::change_password:
			title_id = "charselect.password_title";
			break;
		case pending_request::enter_game:
			title_id = "entergame.title";
			break;
		case pending_request::none:
			break;
		}
		m_overlay.show_message(lang::get(title_id), lang::get(lang_id));
	}

	void character_select_screen::update(double step_seconds)
	{
		m_overlay.update(step_seconds);
		m_password_boxes.update(step_seconds);
		m_anim_elapsed += step_seconds;
		for (doll& slot_doll : m_slot_dolls)
		{
			slot_doll.update(step_seconds); // advance the standing idle animation (no turning)
		}

		std::vector<hb::shared::net::message> received;
		const server_request::status state = m_request.update(step_seconds, received);
		for (const auto& incoming : received)
		{
			switch (m_pending)
			{
			case pending_request::delete_character:
			{
				const auto response = hb::shared::net::delete_character_response::deserialize(incoming);
				if (!response.has_value())
				{
					continue;
				}
				using result = hb::shared::net::delete_character_result;
				if (response->result == result::ok)
				{
					m_context.session.characters = response->characters;
					rebuild_slot_dolls();
					finish_request("charselect.deleted", true);
				}
				else if (response->result == result::bad_credentials)
				{
					finish_request("login.failed_credentials", false);
				}
				else if (response->result == result::not_found)
				{
					finish_request("charselect.no_character", false);
				}
				else
				{
					finish_request("charselect.delete_failed", false);
				}
				return;
			}
			case pending_request::change_password:
			{
				const auto response = hb::shared::net::change_password_response::deserialize(incoming);
				if (!response.has_value())
				{
					continue;
				}
				using result = hb::shared::net::change_password_result;
				if (response->result == result::ok)
				{
					finish_request("charselect.password_changed", true);
				}
				else if (response->result == result::bad_credentials)
				{
					finish_request("login.failed_credentials", false);
				}
				else if (response->result == result::invalid_input)
				{
					finish_request("charselect.password_invalid", false);
				}
				else
				{
					finish_request("charselect.password_failed", false);
				}
				return;
			}
			case pending_request::enter_game:
			{
				const auto response = hb::shared::net::enter_game_response::deserialize(incoming);
				if (!response.has_value())
				{
					continue;
				}
				using result = hb::shared::net::enter_game_result;
				if (response->result == result::ok)
				{
					m_request.finish();
					m_overlay.hide();
					const std::string character =
						m_context.session.characters[static_cast<std::size_t>(m_selected_slot)].name;
					m_context.manager.set_screen<in_game_screen>(response->world_host, response->world_port,
					                                             response->ticket, character);
					return;
				}
				std::string_view lang_id = "entergame.failed_unknown";
				switch (response->result)
				{
				case result::bad_credentials:
					lang_id = "login.failed_credentials";
					break;
				case result::not_owner:
					lang_id = "entergame.failed_not_owner";
					break;
				case result::position_invalid:
					lang_id = "entergame.failed_position";
					break;
				case result::world_full:
					lang_id = "entergame.failed_world_full";
					break;
				case result::already_in_game:
					lang_id = "entergame.failed_already_in_game";
					break;
				case result::world_unavailable:
					lang_id = "entergame.failed_unavailable";
					break;
				case result::ok:
				case result::server_error:
				default:
					lang_id = "entergame.failed_unknown";
					break;
				}
				finish_request(lang_id, false);
				return;
			}
			case pending_request::none:
				break;
			}
		}
		if (state == server_request::status::failed)
		{
			finish_request("account.error_connect", false);
		}
	}

	void character_select_screen::render_delete_confirm(renderer& target)
	{
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		const rect area = delete_area;
		// the plate stretches to the title it is about to carry (content_box.h), so a long one is never clipped
		draw_content_box(target, box, area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = content_box_title_plate_width(
		                                       box, m_context.font_title, lang::get("charselect.delete_title")),
		                                   .bottom_ornament = false});

		// title on the header label plate
		font& body = m_context.font_regular;
		draw_content_box_title(target, box, area, m_context.font_title, lang::get("charselect.delete_title"));

		// name line + question, vertically centred between the header plate and the buttons
		const std::string_view name_label = lang::get("charselect.delete_name_label");
		const std::string_view question = lang::get("charselect.delete_question");
		const int line_h = body.get_line_height() + 6;
		const int content_top = area.y + dialog_content_top;
		const int row1_y = content_top + (delete_buttons_y - 12 - content_top - (2 * line_h - 6)) / 2;
		const int row2_y = row1_y + line_h;
		const int name_gap = 8;
		const int name_total = body.measure_text(name_label) + name_gap + body.measure_text(m_delete_name);
		const int name_x = area.x + (area.width - name_total) / 2;
		body.draw_text(target, name_label, name_x, row1_y, dialog_label);
		body.draw_text(target, m_delete_name, name_x + body.measure_text(name_label) + name_gap, row1_y,
		               dialog_value);
		body.draw_text(target, question, area.x + (area.width - body.measure_text(question)) / 2, row2_y,
		               dialog_label);

		// Yes / No as kit L buttons, hover-lit with a centered label
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		const std::array<int, 2> btn_xs{delete_yes_x, delete_no_x};
		const std::array<std::string_view, 2> btn_labels{lang::get("charselect.button_yes"),
		                                                 lang::get("charselect.button_no")};
		for (int i = 0; i < 2; ++i)
		{
			const bool hovered = inside_button(m_context.mouse_x, m_context.mouse_y, btn_xs[i], delete_buttons_y);
			draw_kit_button(target, buttons, m_context.font_label,
			                rect{btn_xs[i], delete_buttons_y, query_button_width, query_button_height},
			                btn_labels[i], ui_widgets::kit_btn_l_normal, hovered, false);
		}
	}

	void character_select_screen::render_password_change(renderer& target)
	{
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		const rect area = password_area;
		// the plate stretches to the title it is about to carry (content_box.h), so a long one is never clipped
		draw_content_box(target, box, area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = content_box_title_plate_width(
		                                       box, m_context.font_title, lang::get("charselect.password_title")),
		                                   .bottom_ornament = false});

		font& body = m_context.font_regular;
		// title on the header label plate
		draw_content_box_title(target, box, area, m_context.font_title, lang::get("charselect.password_title"));

		for (int row = 0; row < 4; ++row)
		{
			body.draw_text(target, lang::get(password_label_ids[row]), password_label_x,
			               password_row_ys[row], dialog_label);
		}
		body.draw_text(target, m_context.session.account, password_value_x, password_row_ys[0],
		               dialog_value);
		m_password_boxes.render(target);

		// live feedback and directions between the form and the buttons
		const auto draw_centered = [&](std::string_view text, int y, const color& text_color)
		{
			body.draw_text(target, text, password_text_center_x - body.measure_text(text) / 2, y,
			               text_color);
		};
		if (!m_new_password.get_value().empty() || !m_confirm_password.get_value().empty())
		{
			const bool match = m_new_password.get_value() == m_confirm_password.get_value();
			draw_centered(lang::get(match ? "charselect.password_match" : "charselect.password_nomatch"),
			              password_match_y, match ? dialog_good : dialog_bad);
		}
		draw_centered(lang::get("charselect.password_hint1"), password_hint1_y, dialog_label);
		draw_centered(lang::get("charselect.password_hint2"), password_hint2_y, dialog_label);
		draw_centered(lang::get("charselect.password_warning"), password_warning_y, dialog_bad);

		// Change / Cancel as kit L buttons, hover-lit with a centered label
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		const std::array<int, 2> btn_xs{password_change_x, password_cancel_x};
		const std::array<std::string_view, 2> btn_labels{lang::get("charselect.button_change"),
		                                                 lang::get("account.button_cancel")};
		for (int i = 0; i < 2; ++i)
		{
			const bool hovered =
				inside_button(m_context.mouse_x, m_context.mouse_y, btn_xs[i], password_buttons_y);
			draw_kit_button(target, buttons, m_context.font_label,
			                rect{btn_xs[i], password_buttons_y, query_button_width, query_button_height},
			                btn_labels[i], ui_widgets::kit_btn_l_normal, hovered, false);
		}
	}

	void character_select_screen::render(renderer& target)
	{
		target.clear(background_color);
		// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
		m_context.ui_screens[ui_screens::character_select].draw_screen_cover(target, 0);

		sprite& box = m_context.ui_widgets[ui_widgets::content_box];

		// the character grid panel: a plain thick panel (no header / no bottom ornament), its interior fill
		// semi-transparent so the ornate background shows through
		draw_content_box(target, box, grid_panel,
		                 content_box_style{.thick_frame = true, .header = 0, .bottom_ornament = false,
		                                   .fill_opacity = grid_fill_opacity, .fill_darken = panel_fill_darken});

		// the title on a standalone label plate riding fully above the panel's top edge
		draw_standalone_title_plate(target, box, m_context.font_title, lang::get("charselect.title"),
		                            grid_panel.x + grid_panel.width / 2, grid_panel.y, title_gap);

		sprite& glow = m_context.ui_widgets[ui_widgets::select_glow];

		// a faint hint of the selection glow on a hovered (non-selected, filled) entry, drawn under the doll/text
		const int hover_slot = slot_at(m_context.mouse_x, m_context.mouse_y);
		if (m_mode == panel_mode::none && hover_slot >= 0 && hover_slot != m_selected_slot &&
		    static_cast<std::size_t>(hover_slot) < m_slot_dolls.size())
		{
			draw_select_glow(target, glow, entry_rect(hover_slot), hover_glow_alpha);
		}

		// the selected-entry glow (pulsing intensity), drawn under the doll/text
		if (static_cast<std::size_t>(m_selected_slot) < m_slot_dolls.size())
		{
			const double pulse = 0.65 + 0.35 * std::sin(m_anim_elapsed * glow_pulse_speed);
			const auto alpha = static_cast<std::uint8_t>(std::clamp(pulse, 0.0, 1.0) * 255.0 + 0.5);
			draw_select_glow(target, glow, entry_rect(m_selected_slot), alpha);
		}

		// the character cells: standing paper doll (south) DRESSED in its worn gear, a big white name, then smaller
		// gray level + map lines below it (empty slots blank).
		font& name_font = m_context.font_bold;
		font& sub_font = m_context.font_label; // the smaller face for the level + map subtext
		const auto& characters = m_context.session.characters;
		for (int i = 0; i < slot_count; ++i)
		{
			const std::size_t idx = static_cast<std::size_t>(i);
			if (idx >= m_slot_dolls.size())
			{
				continue;
			}
			const rect entry = entry_rect(i);
			// the dressed doll: resolve each worn piece's display_id to its on-character model, then layer it exactly
			// as in-world - at this south facing the cape hides BEHIND the body (under pass), everything else over it.
			auto& character = m_characters[idx];
			const int doll_x = entry.x + entry_doll_dx;
			const int doll_y = entry.y + entry_doll_dy;
			std::vector<equipped_visual> worn;
			for (const auto& piece : characters[idx].worn)
			{
				const item_catalog::item_display* display = item_catalog::get(piece.display_id);
				if (display != nullptr && !display->model.empty())
				{
					worn.push_back(equipped_visual{display->model, piece.equip_position});
				}
			}
			const auto action = static_cast<std::uint8_t>(character.action());
			const std::size_t frame = character.animation_frame();
			const std::uint8_t facing = character.facing();
			m_context.entities.draw_equipment_under_body(character.look(), worn, action, frame, doll_x, doll_y,
			                                             facing, doll_opaque_alpha);
			m_slot_dolls[idx].render(m_context.entities);
			m_context.entities.draw_equipment(character.look(), worn, action, frame, doll_x, doll_y, facing,
			                                  doll_opaque_alpha);

			// the card text: big white name, then the smaller gray level and map lines stacked under it. map_name is
			// the RAW internal map id (shown as-is until a map-name cache reaches the login phase).
			const int text_x = entry.x + entry_text_dx;
			const int name_y = entry.y + entry_name_dy;
			name_font.draw_text_shadowed(target, characters[idx].name, text_x, name_y, name_color,
			                             ui_colors::text_shadow);
			const int level_y = name_y + name_font.get_line_height() + 1;
			sub_font.draw_text_shadowed(target, m_slot_levels[idx], text_x, level_y, subtext_color,
			                            ui_colors::text_shadow);
			if (!characters[idx].map_name.empty())
			{
				const int map_y = level_y + sub_font.get_line_height();
				// resolve the raw internal map id to its localized name via the content cache (loc_map, now delivered
				// in the login phase); falls back to the raw id until it is cached, mirroring in-world's map label.
				const std::string map_label = m_context.content.localization().resolve(
					hb::shared::game::localization::ns_map, characters[idx].map_name,
					hb::shared::game::localization::field_name, characters[idx].map_name);
				sub_font.draw_text_shadowed(target, map_label, text_x, map_y, subtext_color, ui_colors::text_shadow);
			}
		}

		// the account status panel (plain), below the grid - empty until the server sends notices
		draw_content_box(target, box, status_panel,
		                 content_box_style{.thick_frame = true, .header = 0, .bottom_ornament = false,
		                                   .fill_opacity = grid_fill_opacity, .fill_darken = panel_fill_darken});

		// the five action buttons, horizontal along the bottom
		sprite& nav = m_context.ui_widgets[ui_widgets::buttons];
		for (int i = 0; i < button_count; ++i)
		{
			const rect r = nav_button_rect(i);
			const bool over = m_mode == panel_mode::none && r.contains(m_context.mouse_x, m_context.mouse_y);
			draw_kit_button(target, nav, m_context.font_label, r, lang::get(nav_button_ids[i]),
			                ui_widgets::kit_btn_xl_normal, over, false);
		}

		if (m_mode != panel_mode::none)
		{
			// dim the page (the WHOLE window, not just the 4:3 view) to give focus to the modal dialog
			target.fill_output(dialog_veil);
		}
		if (m_mode == panel_mode::confirm_delete)
		{
			render_delete_confirm(target);
		}
		else if (m_mode == panel_mode::change_password)
		{
			render_password_change(target);
		}

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> character_select_screen::agent_widgets()
	{
		std::vector<agent_widget> out;
		const bool live = !m_overlay.is_active();

		// The two modal panels are drawn OVER the page and consume every event, so when one is up it is the
		// only thing worth clicking: report it, and mark the page behind it disabled. Same order the event
		// handler resolves them in, which is what makes the list read as "what a click reaches first".
		if (m_mode == panel_mode::confirm_delete)
		{
			add_widget(out, "char_select.delete_yes", widget_kind::button, lang::get("charselect.button_yes"),
			           rect{delete_yes_x, delete_buttons_y, query_button_width, query_button_height}, live);
			add_widget(out, "char_select.delete_no", widget_kind::button, lang::get("charselect.button_no"),
			           rect{delete_no_x, delete_buttons_y, query_button_width, query_button_height}, live);
		}
		else if (m_mode == panel_mode::change_password)
		{
			const std::array<const text_box*, 3> fields{&m_old_password, &m_new_password, &m_confirm_password};
			const std::array<std::string_view, 3> field_ids{"char_select.password_old", "char_select.password_new",
			                                                "char_select.password_confirm"};
			for (int i = 0; i < 3; ++i)
			{
				// the labels sit one row ABOVE the fields (row 0 is the account line), matching the draw
				add_widget_value(out, std::string(field_ids[i]), widget_kind::text_field,
				                 lang::get(password_label_ids[i + 1]), fields[i]->bounds(),
				                 field_value(fields[i]->get_value(), fields[i]->is_masked()), live);
			}
			add_widget(out, "char_select.password_change", widget_kind::button,
			           lang::get("charselect.button_change"),
			           rect{password_change_x, password_buttons_y, query_button_width, query_button_height},
			           live);
			add_widget(out, "char_select.password_cancel", widget_kind::button, lang::get("account.button_cancel"),
			           rect{password_cancel_x, password_buttons_y, query_button_width, query_button_height},
			           live);
		}

		// the character grid: a slot with no character in it is drawn but inert, so it is reported disabled
		// rather than omitted - "the roster is short" and "the slot is dead" are different findings. The
		// label is the character's own name, which is server-authored and shown raw on purpose.
		const bool page_live = live && m_mode == panel_mode::none;
		const std::size_t filled = m_slot_dolls.size();
		for (int slot = 0; slot < slot_count; ++slot)
		{
			const bool has_character = static_cast<std::size_t>(slot) < filled;
			const std::string_view name =
				has_character ? std::string_view(m_context.session.characters[static_cast<std::size_t>(slot)].name)
				              : std::string_view{};
			add_widget_value(out, "char_select.slot" + std::to_string(slot), widget_kind::slot, name,
			                 entry_rect(slot), std::string(checkbox_value(slot == m_selected_slot)),
			                 page_live && has_character);
		}
		const std::array<std::string_view, button_count> nav_ids{"char_select.start", "char_select.new",
		                                                   "char_select.delete", "char_select.change_password",
		                                                   "char_select.log_out"};
		for (int i = 0; i < button_count; ++i)
		{
			add_widget(out, std::string(nav_ids[i]), widget_kind::button, lang::get(nav_button_ids[i]),
			           nav_button_rect(i), page_live);
		}
		set_widget_owner(out, 0, "screen:character_select");
		return out;
	}
#endif

} // namespace hb::client