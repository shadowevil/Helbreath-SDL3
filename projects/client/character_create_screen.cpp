#include "character_create_screen.h"

#include "appearance_colors.h"
#include "asset_ids.h"
#include "character_select_screen.h"
#include "lang.h"
#include "screen_manager.h"
#include "ui_colors.h"

#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <format>
#include <utility>

namespace hb::client
{
namespace
{

namespace game = hb::shared::game;

// layout from the original page (Game.cpp:23489-23656); the parchment art bakes
// the field plate, the arrow studs and the row separators
constexpr rect name_rect{193, 108, 105, 18}; // user-tuned to the baked field plate
// every left-panel label shares one column, user-tuned
constexpr int label_x = 80;
constexpr int name_label_x = label_x;
constexpr int name_max_length = 10;
constexpr int value_x = 204;
constexpr int appearance_value_x = 190; // user-tuned: keeps "Female" clear of the studs
constexpr int appearance_label_ys[5] = {156, 172, 188, 204, 220}; // user-tuned, 16px rows
constexpr int appearance_row_ys[5] = {152, 168, 184, 200, 216};
constexpr int stat_label_ys[6] = {275, 291, 307, 323, 339, 355}; // 16px rows (user-tuned)
constexpr int stat_row_ys[6] = {276, 292, 308, 324, 340, 356};
constexpr int arrow_row_height = 13;
constexpr int left_arrow_x0 = 236, left_arrow_x1 = 257;
constexpr int right_arrow_x0 = 259, right_arrow_x1 = 280;
constexpr int points_y = 245;

constexpr int create_x = 384, cancel_x = 500, button_y = 448; // user-tuned (+3)
constexpr int button_width = 74, button_height = 20;

// the three class presets (original cases 26-28): Warrior, Magician, Master fill
// the stat pool with the original's distributions (str, vit, dex, int, mag, chr)
constexpr int preset_xs[3] = {59, 144, 229}; // warrior, magician, master (user-tuned -1)
constexpr int preset_stats[3][6] = {
	{14, 12, 14, 10, 10, 10}, // warrior
	{10, 12, 10, 14, 14, 10}, // magician
	{14, 10, 10, 12, 12, 14}, // master (the original's PRIEST preset)
};

// the preview walks in the porthole, turning to show every direction; the
// equipment-panel portrait stands to its left inside the same framed box
constexpr int preview_x = 500, preview_y = 166; // user-tuned
constexpr int panel_doll_center_x = 410; // user-tuned
constexpr int panel_doll_center_y = 162;
constexpr double preview_turn_seconds = 1.1;
constexpr double request_timeout_seconds = hb::shared::net::request_timeout_seconds;

// the login server lives on loopback during development; the client config file
// arrives with the cache/login slice
constexpr const char* login_server_host = "127.0.0.1";

constexpr int stat_minimum = 10;
constexpr int stat_maximum = 14;
constexpr int stat_pool = 70;

constexpr const char* appearance_lang_ids[5] = {"charcreate.gender", "charcreate.skin",
                                                "charcreate.hair_style", "charcreate.hair_color",
                                                "charcreate.underwear"};
constexpr const char* stat_lang_ids[6] = {"charcreate.strength", "charcreate.vitality",
                                          "charcreate.dexterity", "charcreate.intelligence",
                                          "charcreate.magic", "charcreate.charisma"};

// dark ink on parchment, like the original's RGB(5,5,5) labels
constexpr color ink{5, 5, 5, 255};
constexpr color value_ink{25, 35, 25, 255};
constexpr color status_ready_ink{20, 90, 20, 255};

// the form-state lines fill the space under the stats (centered in the column,
// like the original's PutAlignedString 64..282); the hover-context area is the
// original's own hint spot (370..580), kept inside the box's visual inset
constexpr int status_left = 64, status_right = 282;
constexpr int status_y = 384;
constexpr int hint_left = 375, hint_right = 575;
constexpr int hint_y = 330;
constexpr int hint_line_height = 16;

// derived-points layout (shared by the draw and the hover test)
constexpr int derived_label_x = 445;
constexpr int derived_value_x = 550;
constexpr int derived_ys[3] = {192, 208, 224};

} // namespace

character_create_screen::character_create_screen(screen_context& context, std::string autotest_spec)
	: screen(context), m_entities(context.target, context.asset_root),
	  m_preview_doll(m_preview, preview_x, preview_y), m_panel_doll("doll"),
	  m_name(name_rect, context.font_regular, false, name_max_length),
	  m_overlay(context.font_regular, context.font_medieval,
	            context.ui_widgets[ui_widgets::overlay_panel]),
	  m_autotest_spec(std::move(autotest_spec))
{
	m_boxes.add(m_name);
	// names are letters and digits only - rejected here at the keyboard so invalid
	// characters (unicode included) never travel the wire; the server re-validates
	m_name.set_alphanumeric_only(true);
	// autotest runs keep the box inactive so live keystrokes (the developer typing
	// while a headless capture grabs focus) can never leak into the name
	if (m_autotest_spec.empty())
	{
		m_boxes.activate(0);
	}

	m_preview.start_action(game::entity_action::walk_peace);
	m_preview.set_direction(4);

#ifdef DEF_CLAUDE_TESTING
	// "g1s2h3c4u5!Name@account:password" presets appearance, name and session
	// credentials, then triggers Create (autotest)
	std::string spec = m_autotest_spec;
	const std::size_t bang = spec.find('!');
	if (bang != std::string::npos)
	{
		std::string name_part = spec.substr(bang + 1);
		spec = spec.substr(0, bang);
		const std::size_t at = name_part.find('@');
		if (at != std::string::npos)
		{
			const std::string credentials = name_part.substr(at + 1);
			name_part = name_part.substr(0, at);
			const std::size_t colon = credentials.find(':');
			m_context.session.account = credentials.substr(0, colon);
			m_context.session.password =
				(colon != std::string::npos) ? credentials.substr(colon + 1) : "";
		}
		m_name.set_value(name_part);
	}
	int* current = nullptr;
	for (const char character : spec)
	{
		switch (character)
		{
		case 'g':
			current = &m_gender;
			break;
		case 's':
			current = &m_skin;
			break;
		case 'h':
			current = &m_hair_style;
			break;
		case 'c':
			current = &m_hair_color;
			break;
		case 'u':
			current = &m_underwear_color;
			break;
		default:
			if (current != nullptr && character >= '0' && character <= '9')
			{
				*current = *current * 10 + (character - '0');
			}
			continue;
		}
		*current = 0;
	}
	m_gender %= game::appearance_sex_count;
	m_skin %= game::appearance_skin_count;
	m_hair_style %= game::appearance_hair_style_count;
	m_hair_color %= game::appearance_hair_color_count;
	m_underwear_color %= game::appearance_underwear_color_count;
#endif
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

const char* character_create_screen::hover_hint_id() const
{
	const int x = m_mouse_x;
	const int y = m_mouse_y;

	// bottom button row: presets, create, cancel
	if (y >= button_y && y <= button_y + button_height)
	{
		constexpr const char* preset_ids[3] = {"charcreate.hint_warrior", "charcreate.hint_magician",
		                                       "charcreate.hint_master"};
		for (int preset = 0; preset < 3; ++preset)
		{
			if (x >= preset_xs[preset] && x <= preset_xs[preset] + button_width)
			{
				return preset_ids[preset];
			}
		}
		if (x >= create_x && x <= create_x + button_width)
		{
			return "charcreate.hint_create";
		}
		if (x >= cancel_x && x <= cancel_x + button_width)
		{
			return "charcreate.hint_cancel";
		}
	}

	// the derived points (labels and values): how each is calculated
	if (x >= derived_label_x && x <= derived_value_x + 40)
	{
		constexpr const char* derived_ids[3] = {"charcreate.hint_health", "charcreate.hint_mana",
		                                        "charcreate.hint_stamina"};
		for (int row = 0; row < 3; ++row)
		{
			if (y >= derived_ys[row] && y <= derived_ys[row] + 14)
			{
				return derived_ids[row];
			}
		}
	}

	// the form rows (label through stepper studs)
	if (x >= name_label_x && x <= right_arrow_x1)
	{
		if (y >= name_rect.y && y <= name_rect.y + name_rect.height)
		{
			return "charcreate.hint_name";
		}
		constexpr const char* appearance_ids[5] = {"charcreate.hint_gender", "charcreate.hint_skin",
		                                           "charcreate.hint_hair_style",
		                                           "charcreate.hint_hair_color",
		                                           "charcreate.hint_underwear"};
		for (int row = 0; row < 5; ++row)
		{
			if (y >= appearance_row_ys[row] && y <= appearance_row_ys[row] + arrow_row_height)
			{
				return appearance_ids[row];
			}
		}
		constexpr const char* stat_ids[6] = {"charcreate.hint_strength", "charcreate.hint_vitality",
		                                     "charcreate.hint_dexterity",
		                                     "charcreate.hint_intelligence", "charcreate.hint_magic",
		                                     "charcreate.hint_charisma"};
		for (int row = 0; row < 6; ++row)
		{
			if (y >= stat_row_ys[row] && y <= stat_row_ys[row] + arrow_row_height)
			{
				return stat_ids[row];
			}
		}
	}

	// nothing hovered: fall back to the focused widget (the name box)
	if (m_name.is_active())
	{
		return "charcreate.hint_name";
	}
	return nullptr;
}

void character_create_screen::apply_preview_appearance()
{
	game::appearance& look = m_preview.look();
	look.sex = static_cast<std::uint8_t>(m_gender);
	look.skin = static_cast<std::uint8_t>(m_skin);
	look.hair_style = static_cast<std::uint8_t>(m_hair_style);
	look.hair_color = static_cast<std::uint8_t>(m_hair_color);
	look.underwear_color = static_cast<std::uint8_t>(m_underwear_color);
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
	static_cast<void>(m_panel_doll.load_pak(
		m_context.target, m_context.asset_root / "sprites" /
		                      std::format("equip_doll_{}.pak", m_gender == 1 ? "female" : "male")));
}

void character_create_screen::handle_event(const event& incoming)
{
	if (incoming.type == event_type::mouse_move)
	{
		m_mouse_x = incoming.x;
		m_mouse_y = incoming.y;
	}

	// the overlay is modal: while visible it consumes everything; on success its
	// dismiss callback navigates back to character select
	if (m_overlay.handle_event(incoming))
	{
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

	if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
	{
		return;
	}
	const int x = incoming.x;
	const int y = incoming.y;

	// appearance steppers: < at the left stud, > at the right
	constexpr int counts[5] = {game::appearance_sex_count, game::appearance_skin_count,
	                           game::appearance_hair_style_count, game::appearance_hair_color_count,
	                           game::appearance_underwear_color_count};
	int* values[5] = {&m_gender, &m_skin, &m_hair_style, &m_hair_color, &m_underwear_color};
	for (int row = 0; row < 5; ++row)
	{
		if (y < appearance_row_ys[row] || y > appearance_row_ys[row] + arrow_row_height)
		{
			continue;
		}
		if (x >= left_arrow_x0 && x <= left_arrow_x1)
		{
			*values[row] = (*values[row] + counts[row] - 1) % counts[row];
			apply_preview_appearance();
			return;
		}
		if (x >= right_arrow_x0 && x <= right_arrow_x1)
		{
			*values[row] = (*values[row] + 1) % counts[row];
			apply_preview_appearance();
			return;
		}
	}

	// stat steppers: + left, - right (each stat 10..14 from the 70-point pool)
	for (int row = 0; row < 6; ++row)
	{
		if (y < stat_row_ys[row] || y > stat_row_ys[row] + arrow_row_height)
		{
			continue;
		}
		if (x >= left_arrow_x0 && x <= left_arrow_x1 && points_left() > 0 &&
		    m_stats[row] < stat_maximum)
		{
			++m_stats[row];
			return;
		}
		if (x >= right_arrow_x0 && x <= right_arrow_x1 && m_stats[row] > stat_minimum)
		{
			--m_stats[row];
			return;
		}
	}

	if (y >= button_y && y <= button_y + button_height)
	{
		for (int preset = 0; preset < 3; ++preset)
		{
			if (x >= preset_xs[preset] && x <= preset_xs[preset] + button_width)
			{
				for (int stat = 0; stat < 6; ++stat)
				{
					m_stats[stat] = preset_stats[preset][stat];
				}
				return;
			}
		}
		if (x >= create_x && x <= create_x + button_width)
		{
			on_create();
		}
		else if (x >= cancel_x && x <= cancel_x + button_width)
		{
			on_cancel();
		}
	}
}

void character_create_screen::on_create()
{
	if (m_awaiting_response || m_name.get_value().empty() || points_left() != 0)
	{
		return;
	}

	hb::shared::net::tcp_socket socket;
	if (!socket.connect_begin(login_server_host, hb::shared::net::login_server_port))
	{
		finish_request("charcreate.failed_connect", false);
		return;
	}
	m_connection.emplace(std::move(socket));

	// optimistic send: the server re-validates everything and answers with a
	// verdict plus the refreshed character list
	hb::shared::net::character_create_request request;
	request.account = m_context.session.account;
	request.password = m_context.session.password;
	request.name = m_name.get_value();
	request.look = m_preview.look();
	for (std::size_t i = 0; i < request.stats.size(); ++i)
	{
		request.stats[i] = static_cast<std::uint8_t>(m_stats[i]);
	}
	m_connection->queue_message(request.serialize());

	m_awaiting_response = true;
	m_awaiting_elapsed = 0.0;
	m_overlay.show_busy(lang::get("charcreate.title"), lang::get("charcreate.creating"));
}

void character_create_screen::on_cancel()
{
	m_context.manager.set_screen<character_select_screen>();
}

void character_create_screen::finish_request(std::string_view lang_id, bool success)
{
	m_awaiting_response = false;
	if (m_connection.has_value())
	{
		m_connection->close();
		m_connection.reset();
	}
#ifdef DEF_CLAUDE_TESTING
	if (!m_autotest_spec.empty())
	{
		log::info("charcreate autotest result: {} ({})", lang_id, success ? "success" : "failure");
	}
#endif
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

	m_preview_doll.update(step_seconds);
	m_turn_elapsed += step_seconds;
	if (m_turn_elapsed >= preview_turn_seconds)
	{
		m_turn_elapsed -= preview_turn_seconds;
		m_preview.turn(1);
	}

#ifdef DEF_CLAUDE_TESTING
	if (!m_autotest_fired && !m_autotest_spec.empty())
	{
		m_autotest_fired = true;
		// spend the pool evenly so Create validates (10 points -> +2,+2,+2,+2,+1,+1)
		if (!m_name.get_value().empty())
		{
			int remaining = points_left();
			for (int row = 0; remaining > 0; row = (row + 1) % 6)
			{
				if (m_stats[row] < stat_maximum)
				{
					++m_stats[row];
					--remaining;
				}
			}
			on_create();
		}
	}
#endif

	if (!m_awaiting_response)
	{
		return;
	}
	m_awaiting_elapsed += step_seconds;

	std::vector<hb::shared::net::message> received;
	const bool alive = m_connection->pump_receive(received);
	for (const auto& incoming : received)
	{
		const auto response = hb::shared::net::character_create_response::deserialize(incoming);
		if (!response.has_value())
		{
			continue;
		}
		using result = hb::shared::net::character_create_result;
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
		case result::server_error:
		default:
			finish_request("charcreate.failed_server", false);
			break;
		}
		return;
	}
	if (!alive || !m_connection->flush() || m_awaiting_elapsed > request_timeout_seconds)
	{
		finish_request("charcreate.failed_connect", false);
	}
}

void character_create_screen::render(renderer& target)
{
	m_context.ui_screens[ui_screens::character_create].draw(target, 0, 0, 0);
	font& body_font = m_context.font_regular;

	body_font.draw_text(target, lang::get("charcreate.name"), name_label_x, 110, ink);
	m_boxes.render(target);

	// appearance rows: label, current value
	const char* gender_value = m_gender == 1 ? "charcreate.gender_female" : "charcreate.gender_male";
	const std::string values[5] = {std::string(lang::get(gender_value)),
	                               std::format("{}", m_skin + 1), std::format("{}", m_hair_style + 1),
	                               std::format("{}", m_hair_color + 1),
	                               std::format("{}", m_underwear_color + 1)};
	for (int row = 0; row < 5; ++row)
	{
		body_font.draw_text(target, lang::get(appearance_lang_ids[row]), label_x,
		                    appearance_label_ys[row], ink);
		body_font.draw_text(target, values[row], appearance_value_x, appearance_label_ys[row],
		                    value_ink);
	}

	const int remaining = points_left();
	const std::string points =
		std::vformat(std::string(lang::get("charcreate.points_left")), std::make_format_args(remaining));
	body_font.draw_text(target, points,
	                    label_x + (value_x - label_x) / 2 - body_font.measure_text(points) / 2 + 40,
	                    points_y, ink);

	for (int row = 0; row < 6; ++row)
	{
		body_font.draw_text(target, lang::get(stat_lang_ids[row]), label_x, stat_label_ys[row], ink);
		body_font.draw_text(target, std::format("{}", m_stats[row]), value_x, stat_label_ys[row],
		                    value_ink);
	}

	// derived points in the three fields under the preview box, computed live with
	// the original's level-1 formulas (Game.cpp:23557-23565)
	{
		const int health = m_stats[1] * 3 + 2 + m_stats[0] / 2;
		const int mana = m_stats[4] * 2 + 2 + m_stats[3] / 2;
		const int stamina = m_stats[0] * 2 + 2;
		constexpr const char* derived_ids[3] = {"charcreate.health", "charcreate.mana",
		                                        "charcreate.stamina"};
		const int derived_values[3] = {health, mana, stamina};
		for (int row = 0; row < 3; ++row)
		{
			body_font.draw_text(target, lang::get(derived_ids[row]), derived_label_x,
			                    derived_ys[row], ink);
			body_font.draw_text(target, std::format("{}", derived_values[row]), derived_value_x,
			                    derived_ys[row], value_ink);
		}
	}

	// the form's current state, under the stats: what is still required
	{
		std::string status;
		const color* status_color = &ink;
		if (m_name.get_value().empty())
		{
			status = lang::get("charcreate.status_name");
		}
		else if (points_left() > 0)
		{
			const int remaining_points = points_left();
			status = std::vformat(std::string(lang::get("charcreate.status_points")),
			                      std::make_format_args(remaining_points));
		}
		else
		{
			status = lang::get("charcreate.status_ready");
			status_color = &status_ready_ink;
		}
		int line_y = status_y;
		for (const std::string& line :
		     body_font.wrap_text(status, status_right - status_left))
		{
			body_font.draw_text(target, line,
			                    status_left +
			                        (status_right - status_left - body_font.measure_text(line)) / 2,
			                    line_y, *status_color);
			line_y += hint_line_height;
		}
	}

	// hover context in the original's hint area: what the pointed-at thing does
	if (const char* hint_id = hover_hint_id(); hint_id != nullptr)
	{
		int line_y = hint_y;
		for (const std::string& line :
		     body_font.wrap_text(lang::get(hint_id), hint_right - hint_left))
		{
			body_font.draw_text(target, line,
			                    hint_left + (hint_right - hint_left - body_font.measure_text(line)) / 2,
			                    line_y, ink);
			line_y += hint_line_height;
		}
	}

	// the live preview: a player entity walking in the porthole, exactly as in game
	m_preview_doll.render(target, m_entities);

	// the equipment-panel portrait beside it, driven by the same appearance
	{
		const color skin_tint =
			appearance::skin_tints[static_cast<std::size_t>(m_skin)];
		const color underwear_tint =
			m_gender == 1
				? appearance::underwear_tints_female[static_cast<std::size_t>(m_underwear_color)]
				: appearance::underwear_tints_male[static_cast<std::size_t>(m_underwear_color)];
		const color hair_tint = appearance::hair_tints[static_cast<std::size_t>(m_hair_color)];

		const hb::shared::pak::sprite_frame body_frame = m_panel_doll[0].get_frame(0);
		const int base_x = panel_doll_center_x - body_frame.width / 2 - body_frame.pivot_x;
		const int base_y = panel_doll_center_y - body_frame.height / 2 - body_frame.pivot_y;
		m_panel_doll[0].draw_tinted(target, 0, base_x, base_y, skin_tint);
		m_panel_doll[1].draw_tinted(target, 0, base_x, base_y, underwear_tint);
		m_panel_doll[2].draw_tinted(target, static_cast<std::size_t>(m_hair_style), base_x, base_y,
		                            hair_tint);
	}

	// buttons from the atlas, (idle, hover) pairs: the three class presets at the
	// left, Create / Cancel at the right - all on the original's button row
	sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
	const bool in_button_row = m_mouse_y >= button_y && m_mouse_y <= button_y + button_height;
	const auto over = [&](int x)
	{ return in_button_row && m_mouse_x >= x && m_mouse_x <= x + button_width; };
	constexpr std::size_t preset_idles[3] = {ui_widgets::warrior_idle, ui_widgets::magician_idle,
	                                         ui_widgets::master_idle};
	for (int preset = 0; preset < 3; ++preset)
	{
		buttons.draw(target, preset_idles[preset] + (over(preset_xs[preset]) ? 1u : 0u),
		             preset_xs[preset], button_y);
	}
	buttons.draw(target, over(create_x) ? ui_widgets::create_hover : ui_widgets::create_idle,
	             create_x, button_y);
	buttons.draw(target, over(cancel_x) ? ui_widgets::cancel_hover : ui_widgets::cancel_idle,
	             cancel_x, button_y);

	m_overlay.render(target);
}

} // namespace hb::client