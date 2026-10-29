#include "character_create_screen.h"

#include "appearance_colors.h"
#include "ui_slots.h"
#include "character_select_screen.h"
#include "content_box.h"
#include "content_cache.h"
#include "entity_renderer.h"
#include "lang.h"
#include "panel.h"
#include "player_renderer.h" // player_female_sex
#include "screen_manager.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_count_stepper.h" // draw_count_readout - the derived points

#include "shared/game/animation_table.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	int character_create_screen::band_at(int y, std::span<const int> tops, int height)
	{
		for (std::size_t row = 0; row < tops.size(); ++row)
		{
			if (y >= tops[row] && y <= tops[row] + height)
			{
				return static_cast<int>(row);
			}
		}
		return -1;
	}

	rect character_create_screen::derived_box_rect(int row)
	{
		return rect{derived_value_x - derived_box_inset_x, derived_ys[row] - derived_box_inset_y, derived_box_w,
		            derived_box_h};
	}

	character_create_screen::character_create_screen(screen_context& context)
		: screen(context),
		  m_preview_doll(m_preview, preview_x, preview_y), m_panel_doll("doll"),
		  m_name(name_rect, context.font_general, false, name_max_length),
		  m_overlay(context)
	{

		m_boxes.add(m_name);
		// letters and digits only, rejected at the keyboard so nothing invalid travels the wire (the server
		// re-validates)
		m_name.set_alphanumeric_only(true);
		m_boxes.activate(0);

		m_preview.start_action(hb::shared::game::entity_action::walk_peace);
		m_preview.set_direction(facing_south);
		// start NEUTRAL: every stat at base, the whole pool unspent (the archetypes are optional). The presets are
		// the cache's (hb_world, synced at login); with none, no buttons are laid out and the stats stay manual.
		m_presets = m_context.content.archetype_presets();
		layout_preset_buttons();
		m_appearance_steppers.fill(kit_stepper{stepper_glyphs::arrows});
		layout_steppers();

		// Create / Cancel centred as a pair in the hint panel
		kit_button::place_centred_pair(m_create, m_cancel, hint_panel,
		                               button_y, action_gap);

		apply_preview_appearance();
	}

	int character_create_screen::points_left() const
	{
		int spent = 0;
		for (const int value : m_stats)
		{
			spent += value;
		}
		return stat_pool - spent;
	}

	std::string character_create_screen::preset_label(std::size_t index) const
	{
		// the name localized through the content cache ('archetype.<internal>.name'), raw until loc_archetype
		// is delivered (plans/partial/cache-system.md)
		return m_context.content.localization().resolve(
			hb::shared::game::localization::ns_archetype, m_presets[index].name,
			hb::shared::game::localization::field_name, m_presets[index].name);
	}

	void character_create_screen::layout_preset_buttons()
	{
		m_preset_buttons.assign(m_presets.size(), kit_button{ui_widgets::button_width::l});
		const int count = static_cast<int>(m_presets.size());
		if (count == 0)
		{
			return;
		}
		// a uniform grid: as many buttons per row as fit, wrapping to more rows, rows stacked up from the band's
		// bottom; each button is its frame's own size
		const rect size = kit_button::frame_size(ui_widgets::button_width::l);
		const int usable = form_panel.width - 2 * preset_band_edge;
		const int per_row = std::max(1, (usable + preset_btn_gap) / (size.width + preset_btn_gap));
		const int rows = (count + per_row - 1) / per_row;
		const int top_y = preset_band_bottom - rows * size.height - (rows - 1) * preset_row_gap;

		for (int i = 0; i < count; ++i)
		{
			const int row = i / per_row;
			const int col = i % per_row;
			const int in_row = std::min(per_row, count - row * per_row); // buttons on THIS row (last may be short)
			const int row_total = in_row * size.width + (in_row - 1) * preset_btn_gap;
			const int row_x = form_panel.x + (form_panel.width - row_total) / 2;
			m_preset_buttons[static_cast<std::size_t>(i)].place(row_x + col * (size.width + preset_btn_gap),
			                                                    top_y + row * (size.height + preset_row_gap));
		}
	}

	void character_create_screen::layout_steppers()
	{
		// each stud drawn centred on its row's text line, hit over the row's whole stepper band
		const int line_height = m_context.font_general.get_line_height();
		const auto stud = [line_height](int cx, int text_y)
		{ return rect{cx - stepper_size / 2, text_y + (line_height - stepper_size) / 2, stepper_size, stepper_size}; };
		const auto band = [line_height](int x0, int x1, int text_y) { return rect{x0, text_y, x1 - x0, line_height}; };
		for (std::size_t row = 0; row < appearance_row_count; ++row)
		{
			const int y = appearance_label_ys[row];
			m_appearance_steppers[row].place(stud(left_stepper_cx, y), stud(right_stepper_cx, y),
			                                 band(left_arrow_x0, left_arrow_x1, y),
			                                 band(right_arrow_x0, right_arrow_x1, y));
		}
		// stat rows: + left, - right (the original polarity)
		for (std::size_t row = 0; row < m_stat_steppers.size(); ++row)
		{
			const int y = stat_label_ys[row];
			m_stat_steppers[row].place(stud(right_stepper_cx, y), stud(left_stepper_cx, y),
			                           band(right_arrow_x0, right_arrow_x1, y), band(left_arrow_x0, left_arrow_x1, y));
		}
		refresh_stat_steppers();
	}

	void character_create_screen::refresh_stat_steppers()
	{
		for (std::size_t row = 0; row < m_stat_steppers.size(); ++row)
		{
			m_stat_steppers[row].set_enabled(m_stats[row] > stat_minimum,
			                                 points_left() > 0 && m_stats[row] < stat_maximum);
		}
	}

	void character_create_screen::apply_archetype(int index)
	{
		if (index < 0 || index >= static_cast<int>(m_presets.size()))
		{
			return;
		}
		for (int stat = 0; stat < stat_count; ++stat)
		{
			m_stats[stat] = static_cast<int>(m_presets[static_cast<std::size_t>(index)].stats[static_cast<std::size_t>(stat)]);
		}
		refresh_stat_steppers();
	}

	std::string_view character_create_screen::hover_hint_id() const
	{
		const int x = m_context.mouse_x;
		const int y = m_context.mouse_y;
		const int line_height = m_context.font_general.get_line_height();

		// the Create / Cancel row
		if (m_create.bounds().contains(x, y))
		{
			return "charcreate.hint_create";
		}
		if (m_cancel.bounds().contains(x, y))
		{
			return "charcreate.hint_cancel";
		}

		for (const kit_button& button : m_preset_buttons)
		{
			if (button.bounds().contains(x, y))
			{
				return "charcreate.hint_archetype";
			}
		}

		// the derived points (labels and values): how each is calculated
		if (x >= derived_label_x && x <= derived_value_x + derived_hover_width)
		{
			constexpr std::array<std::string_view, derived_row_count> derived_ids{
				"charcreate.hint_health", "charcreate.hint_mana", "charcreate.hint_stamina"};
			const int row = band_at(y, derived_ys, derived_row_height);
			if (row >= 0)
			{
				return derived_ids[row];
			}
		}

		// the form rows (label through stepper studs)
		if (x >= name_label_x && x <= right_arrow_x1)
		{
			if (y >= name_rect.y && y <= name_rect.y + name_rect.height)
			{
				return "charcreate.hint_name";
			}
			constexpr std::array<std::string_view, appearance_row_count> appearance_ids{
				"charcreate.hint_gender", "charcreate.hint_skin", "charcreate.hint_hair_style",
				"charcreate.hint_hair_color", "charcreate.hint_underwear"};
			const int appearance_row = band_at(y, appearance_label_ys, line_height);
			if (appearance_row >= 0)
			{
				return appearance_ids[appearance_row];
			}
			constexpr std::array<std::string_view, hb::shared::net::character_stat_count> stat_ids{
				"charcreate.hint_strength", "charcreate.hint_vitality", "charcreate.hint_dexterity",
				"charcreate.hint_intelligence", "charcreate.hint_magic", "charcreate.hint_spirit",
				"charcreate.hint_agility"};
			const int stat_row = band_at(y, stat_label_ys, line_height);
			if (stat_row >= 0)
			{
				return stat_ids[stat_row];
			}
		}

		// nothing hovered: fall back to the focused widget (the name box)
		if (m_name.is_active())
		{
			return "charcreate.hint_name";
		}
		return {};
	}

	std::uint8_t character_create_screen::palette_id(hb::shared::game::appearance_usage usage, int position)
	{
		const std::vector<std::uint16_t> ids = appearance::ids_of(usage);
		if (ids.empty())
		{
			return first_palette_id; // no palette yet: ids start at 1, and the server settles one it lacks
		}
		return static_cast<std::uint8_t>(ids[static_cast<std::size_t>(position) % ids.size()]);
	}

	void character_create_screen::apply_preview_appearance()
	{
		hb::shared::game::appearance& look = m_preview.look();
		look.sex = static_cast<std::uint8_t>(m_gender);
		// the colour rows step through the palette's ids (HB-0442); the stored value is the id at that position
		look.skin = palette_id(hb::shared::game::appearance_usage::skin, m_skin);
		look.hair_style = static_cast<std::uint8_t>(m_hair_style);
		look.hair_color = palette_id(hb::shared::game::appearance_usage::hair, m_hair_color);
		look.underwear_color = palette_id(hb::shared::game::appearance_usage::underwear, m_underwear_color);
		load_panel_doll();
	}

	void character_create_screen::load_panel_doll()
	{
		if (m_panel_doll_sex == m_gender)
		{
			return;
		}
		m_panel_doll_sex = m_gender;
		m_panel_doll.clear();
		static_cast<void>(m_panel_doll.load_group(
			m_context.target, m_context.archives,
			m_gender == player_female_sex ? panel_doll_group_female : panel_doll_group_male));
	}

	void character_create_screen::handle_event(const event& incoming)
	{
		// the overlay is modal; on success its dismiss callback returns to character select
		if (m_overlay.is_active())
		{
			// a press held when the overlay rose lets go without firing
			cancel_controls_press();
			m_overlay.handle_event(incoming);
			return;
		}

		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			on_cancel();
			return;
		}

		if (m_boxes.handle_event(incoming))
		{
			return;
		}
		handle_controls(incoming);
	}

	void character_create_screen::cancel_controls_press()
	{
		for (kit_stepper& stepper : m_appearance_steppers)
		{
			stepper.cancel_press();
		}
		for (kit_stepper& stepper : m_stat_steppers)
		{
			stepper.cancel_press();
		}
		for (kit_button& button : m_preset_buttons)
		{
			button.cancel_press();
		}
		m_create.cancel_press();
		m_cancel.cancel_press();
	}

	void character_create_screen::step_appearance(std::size_t row, int direction)
	{
		namespace game = hb::shared::game;
		// the colour rows count the palette's ids of their usage (HB-0442); never 0, so the wrap stays defined
		const auto palette_count = [](game::appearance_usage usage)
		{
			return std::max(1, static_cast<int>(appearance::ids_of(usage).size()));
		};
		const std::array<int, appearance_row_count> counts{
			game::appearance_sex_count, palette_count(game::appearance_usage::skin),
			game::animations().hair_style_count, palette_count(game::appearance_usage::hair),
			palette_count(game::appearance_usage::underwear)};
		const std::array<int*, appearance_row_count> values{&m_gender, &m_skin, &m_hair_style, &m_hair_color,
		                                                    &m_underwear_color};
		*values[row] = (*values[row] + counts[row] + direction) % counts[row];
		apply_preview_appearance();
	}

	bool character_create_screen::handle_controls(const event& incoming)
	{
		// every control hears every pointer event, so a release lets go of whichever took the press
		bool consumed = false;
		stepper_step step;
		// appearance cyclers: < previous, > next, each wrapping
		for (std::size_t row = 0; row < appearance_row_count; ++row)
		{
			consumed = m_appearance_steppers[row].handle_event(incoming, step) || consumed;
			if (step.direction != 0)
			{
				step_appearance(row, step.direction);
			}
		}
		// stat steppers: each stat base..creation_stat_max, drawing from the pool
		for (std::size_t row = 0; row < m_stat_steppers.size(); ++row)
		{
			kit_stepper& stepper = m_stat_steppers[row];
			stepper.set_enabled(m_stats[row] > stat_minimum, points_left() > 0 && m_stats[row] < stat_maximum);
			consumed = stepper.handle_event(incoming, step) || consumed;
			m_stats[row] += step.direction;
			if (step.direction != 0)
			{
				refresh_stat_steppers(); // the pool moved: every row's studs, not just this one
			}
		}
		// an archetype button fills the stats with its suggested spread (still editable)
		bool activated = false;
		for (std::size_t i = 0; i < m_preset_buttons.size(); ++i)
		{
			consumed = m_preset_buttons[i].handle_event(incoming, m_context.audio, activated) || consumed;
			if (activated)
			{
				apply_archetype(static_cast<int>(i));
			}
		}
		consumed = m_create.handle_event(incoming, m_context.audio, activated) || consumed;
		if (activated)
		{
			on_create();
		}
		consumed = m_cancel.handle_event(incoming, m_context.audio, activated) || consumed;
		if (activated)
		{
			on_cancel(); // leaves the screen: nothing below may touch it
			return true;
		}
		return consumed;
	}

	void character_create_screen::on_create()
	{
		if (m_request.active() || m_name.get_value().empty() || points_left() != 0)
		{
			return;
		}

		// optimistic send: the server re-validates and answers with a verdict plus the refreshed character list
		hb::shared::net::character_create_request request;
		request.account = m_context.session.account;
		request.password = m_context.session.password;
		request.name = m_name.get_value();
		request.look = m_preview.look();
		for (std::size_t i = 0; i < request.stats.size(); ++i)
		{
			request.stats[i] = static_cast<std::uint8_t>(m_stats[i]);
		}
		const auto sign = [request](std::int32_t window_offset) mutable
		{
			request.build =
				hb::shared::net::make_build_token(hb::shared::net::character_create_request::id, window_offset);
			return request.serialize();
		};
		if (!m_request.begin_signed(sign, m_context.session))
		{
			finish_request("charcreate.failed_connect", false);
			return;
		}
		// the wait's Cancel drops the request (a late answer has no connection to arrive on); the form stays as built
		m_overlay.show_busy(lang::get("charcreate.title"), lang::get("charcreate.creating"),
		                    [this]() { m_request.finish(); });
	}

	void character_create_screen::on_cancel()
	{
		m_context.manager.set_screen<character_select_screen>();
	}

	void character_create_screen::finish_request(std::string_view lang_id, bool success)
	{
		m_request.finish();
		if (success)
		{
			m_overlay.show_message(lang::get("charcreate.title"), lang::get(lang_id),
			                       [this]() { m_context.manager.set_screen<character_select_screen>(); });
		}
		else
		{
			m_overlay.show_message(lang::get("charcreate.title"), lang::get(lang_id));
		}
	}

	void character_create_screen::update(double step_seconds)
	{
		m_overlay.update(step_seconds);
		m_boxes.update(step_seconds);

		m_preview_doll.subject().advance(step_seconds);
		m_turn_elapsed += step_seconds;
		if (m_turn_elapsed >= preview_turn_seconds)
		{
			m_turn_elapsed -= preview_turn_seconds;
			m_preview.turn(1);
		}

		std::vector<hb::shared::net::message> received;
		const server_request::status state = m_request.update(step_seconds, received);
		for (const auto& incoming : received)
		{
			const auto response = hb::shared::net::character_create_response::deserialize(incoming);
			if (!response.has_value())
			{
				continue;
			}
			using result = hb::shared::net::character_create_result;
			if (response->result == result::clock_skew)
			{
				const auto retry = m_request.retry_after_skew(response->server_window);
				if (retry == server_request::skew_retry::retried)
				{
					return; // resent once with the server's window
				}
				if (retry == server_request::skew_retry::connect_failed)
				{
					finish_request("charcreate.failed_connect", false);
					return;
				}
			}
			if (response->result == result::ok)
			{
				m_context.session.characters = response->characters;
			}
			switch (response->result)
			{
			case result::ok:
				finish_request("charcreate.created", true);
				break;
			case result::name_taken:
				finish_request("charcreate.failed_exists", false);
				break;
			case result::invalid_input:
				finish_request("charcreate.failed_invalid", false);
				break;
			case result::account_full:
				finish_request("charcreate.failed_full", false);
				break;
			case result::bad_credentials:
				finish_request("login.failed_credentials", false);
				break;
			case result::build_mismatch:
			case result::clock_skew:
				finish_request("login.error_build_mismatch", false);
				break;
			case result::server_error:
			default:
				finish_request("charcreate.failed_server", false);
				break;
			}
			return;
		}
		if (state == server_request::status::failed)
		{
			finish_request("charcreate.failed_connect", false);
		}
	}

	void character_create_screen::render_derived_points(renderer& target)
	{
		font& body_font = m_context.font_general;
		const int health = m_stats[stat_vitality] * health_per_vitality + level_one_bonus + m_stats[stat_strength] / 2;
		const int mana = m_stats[stat_magic] * mana_per_magic + level_one_bonus + m_stats[stat_intelligence] / 2;
		const int stamina = m_stats[stat_strength] * stamina_per_strength + level_one_bonus;
		constexpr std::array<std::string_view, derived_row_count> derived_ids{"charcreate.health", "charcreate.mana",
		                                                                      "charcreate.stamina"};
		const std::array<int, derived_row_count> derived_values{health, mana, stamina};
		for (std::size_t row = 0; row < derived_row_count; ++row)
		{
			body_font.draw_text(target, lang::get(derived_ids[row]), derived_label_x, derived_ys[row], ui_colors::panel_hint);
			// the kit's read-only count box
			draw_count_readout(target, body_font, derived_box_rect(static_cast<int>(row)), derived_values[row]);
		}
	}

	void character_create_screen::render_form_status(renderer& target)
	{
		// what the form still needs, under the stats
		std::string status;
		const color* status_color = &ui_colors::panel_hint;
		if (m_name.get_value().empty())
		{
			status = lang::get("charcreate.status_name");
		}
		else if (points_left() > 0)
		{
			const int remaining_points = points_left();
			status = lang::format("charcreate.status_points", {std::to_string(remaining_points)});
		}
		else
		{
			status = lang::get("charcreate.status_ready");
			status_color = &ui_colors::dialog_good;
		}
		m_context.font_general.draw_wrapped_centered(target, status, status_left, status_right - status_left,
		                                             status_y, hint_line_height, *status_color);
	}

	void character_create_screen::render_panel_doll(renderer& target)
	{
		// the equipment-panel portrait beside the preview, driven by the same appearance
		const appearance::appearance_tints tints = appearance::tints_for(m_preview.look());
		const hb::shared::sprite_sheet::sprite_frame body_frame = m_panel_doll[body_layer].get_frame(0);
		const int base_x = panel_doll_center_x - body_frame.width / 2 - body_frame.pivot_x;
		const int base_y = panel_doll_center_y - body_frame.height / 2 - body_frame.pivot_y;
		m_panel_doll[body_layer].draw_tinted(target, 0, base_x, base_y, tints.skin);
		m_panel_doll[underwear_layer].draw_tinted(target, 0, base_x, base_y, tints.underwear);
		m_panel_doll[hair_layer].draw_tinted(target, static_cast<std::size_t>(m_hair_style), base_x, base_y,
		                                     tints.hair);
	}

	void character_create_screen::render(renderer& target)
	{
		target.clear(ui_colors::screen_backdrop);
		m_context.ui_screens[ui_screens::character_create].draw_screen_cover(target, 0);

		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		const content_box_style panel_style{.thick_frame = true,
		                                     .header = 0,
		                                     .bottom_ornament = false,
		                                     .fill_opacity = panel_fill_opacity,
		                                     .fill_darken = panel_fill_darken};
		draw_content_box(target, box, form_panel, panel_style);
		draw_content_box(target, box, preview_panel, panel_style);
		draw_content_box(target, box, hint_panel, panel_style);

		font& body_font = m_context.font_general;

		// the title on a standalone label plate above the panels (same spot as character select)
		draw_standalone_title_plate(target, box, m_context.font_title, lang::get("charcreate.title"), native_width / 2,
		                            top_panel_y, title_gap);

		// the form's labels keep its hint ink (the stat and appearance rows beside it)
		draw_field_label(target, body_font, lang::get("charcreate.name"), name_rect, name_label_x, {.ink = ui_colors::panel_hint});
		m_boxes.render(target);

		sprite& steppers = m_context.ui_widgets[ui_widgets::steppers];

		// appearance rows: label, current value (shown 1-based), < / > steppers
		const std::string_view gender_value =
			m_gender == player_female_sex ? "charcreate.gender_female" : "charcreate.gender_male";
		const std::array<std::string, appearance_row_count> values{
			std::string(lang::get(gender_value)), std::format("{}", m_skin + 1), std::format("{}", m_hair_style + 1),
			std::format("{}", m_hair_color + 1), std::format("{}", m_underwear_color + 1)};
		// the form's values start at a fixed column laid against the panel art
		const label_value_style form_style{.label_ink = ui_colors::panel_hint, .value_ink = ui_colors::panel_body, .align = value_align::left};
		const int line_h = body_font.get_line_height();
		for (std::size_t row = 0; row < appearance_row_count; ++row)
		{
			m_form_line.draw(target, body_font, lang::get(appearance_lang_ids[row]), body_font, values[row],
			                 rect{label_x, appearance_label_ys[row], appearance_value_x - label_x, line_h},
			                 appearance_value_x, form_style);
			m_appearance_steppers[row].render(target, steppers);
		}

		const int remaining = points_left();
		const std::string points =
			lang::format("charcreate.points_left", {std::to_string(remaining)});
		body_font.draw_text(target, points,
		                    label_x + (value_x - label_x) / 2 - body_font.measure_text(points) / 2 + points_nudge_x,
		                    points_y, ui_colors::panel_hint);

		// stat rows: label, value, + / - steppers (left = +, right = -, the original polarity)
		for (int row = 0; row < stat_count; ++row)
		{
			m_form_line.draw(target, body_font, lang::get(stat_lang_ids[row]), body_font, std::format("{}", m_stats[row]),
			                 rect{label_x, stat_label_ys[row], value_x - label_x, line_h}, value_x, form_style);
			m_stat_steppers[static_cast<std::size_t>(row)].render(target, steppers);
		}

		render_derived_points(target);
		render_form_status(target);

		// hover context in the hint panel: what the pointed-at thing does
		if (const std::string_view hint_id = hover_hint_id(); !hint_id.empty())
		{
			body_font.draw_wrapped_centered(target, lang::get(hint_id), hint_left, hint_right - hint_left, hint_y,
			                                hint_line_height, ui_colors::panel_hint);
		}

		// the live preview: a player entity walking in the porthole, exactly as in game
		m_preview_doll.render(m_context.entities);
		render_panel_doll(target);

		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];

		// the archetype buttons (optional: the player may ignore them and allocate by hand)
		for (std::size_t i = 0; i < m_preset_buttons.size(); ++i)
		{
			m_preset_buttons[i].render(target, buttons, m_context.font_general_label, preset_label(i));
		}

		// Create / Cancel in the hint panel
		m_create.render(target, buttons, m_context.font_general_label, lang::get("charcreate.button_create"));
		m_cancel.render(target, buttons, m_context.font_general_label, lang::get("charcreate.button_cancel"));

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> character_create_screen::agent_widgets()
	{
		// every rect is the one handle_event tests: a stepper band [x0, x1] x [row top, + line height] as a rect
		// (rect::contains is inclusive on all edges, so it is the same box, not an approximation)
		const bool live = !m_overlay.is_active();

		std::vector<agent_widget> out;
		add_widget_value(out, "char_create.name", widget_kind::text_field, lang::get("charcreate.name"),
		                 m_name.bounds(), field_value(m_name.get_value(), m_name.is_masked()), live);

		// appearance rows: a prev / next stepper each, wrapping - so neither is ever inert
		const std::array<std::string_view, appearance_row_count> appearance_ids{
			"char_create.gender", "char_create.skin", "char_create.hair_style", "char_create.hair_color",
			"char_create.underwear"};
		const std::array<int, appearance_row_count> appearance_values{m_gender, m_skin, m_hair_style, m_hair_color,
		                                                              m_underwear_color};
		for (std::size_t row = 0; row < appearance_row_count; ++row)
		{
			const std::string_view label = lang::get(appearance_lang_ids[row]);
			add_widget_value(out, std::string(appearance_ids[row]) + "_prev", widget_kind::button, label,
			                 m_appearance_steppers[row].decrement_bounds(),
			                 std::format("{}", appearance_values[row]), live);
			add_widget_value(out, std::string(appearance_ids[row]) + "_next", widget_kind::button, label,
			                 m_appearance_steppers[row].increment_bounds(),
			                 std::format("{}", appearance_values[row]), live);
		}

		// stat rows: LEFT is +, RIGHT is -, each inert at its bound and reported disabled (not omitted), since
		// "the pool is empty" is what a stuck test needs told
		const std::array<std::string_view, hb::shared::net::character_stat_count> stat_ids{
			"char_create.str", "char_create.vit", "char_create.dex", "char_create.int", "char_create.mag",
			"char_create.spi", "char_create.agi"};
		const int remaining = points_left();
		for (int row = 0; row < stat_count; ++row)
		{
			const std::string_view label = lang::get(stat_lang_ids[row]);
			const std::string value = std::format("{}", m_stats[row]);
			add_widget_value(out, std::string(stat_ids[row]) + "_up", widget_kind::button, label,
			                 m_stat_steppers[static_cast<std::size_t>(row)].increment_bounds(), value,
			                 live && remaining > 0 && m_stats[row] < stat_maximum);
			add_widget_value(out, std::string(stat_ids[row]) + "_down", widget_kind::button, label,
			                 m_stat_steppers[static_cast<std::size_t>(row)].decrement_bounds(), value,
			                 live && m_stats[row] > stat_minimum);
		}

		// the archetype buttons in their laid-out order, labelled exactly as they are drawn
		for (std::size_t i = 0; i < m_preset_buttons.size(); ++i)
		{
			add_widget(out, "char_create.preset" + std::to_string(i), widget_kind::button, preset_label(i),
			           m_preset_buttons[i].bounds(), live);
		}

		// Create is a SILENT no-op with an empty name or unspent points, so it reports its real enabled state
		add_widget(out, "char_create.create", widget_kind::button, lang::get("charcreate.button_create"),
		           m_create.bounds(),
		           live && !m_name.get_value().empty() && remaining == 0);
		add_widget(out, "char_create.cancel", widget_kind::button, lang::get("charcreate.button_cancel"),
		           m_cancel.bounds(), live);
		set_widget_owner(out, 0, "screen:character_create");
		m_overlay.agent_widgets(out);
		return out;
	}
#endif

} // namespace hb::client
