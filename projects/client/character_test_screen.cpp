#include "character_test_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "appearance_colors.h"
#include "autotest.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <format>
#include <fstream>
#include <utility>

namespace hb::client
{
namespace
{

namespace game = hb::shared::game;

// soft gray: enough contrast against both dark strands and bright highlights, and
// far from any sprite color so blending mistakes are obvious (user spec)
constexpr color background_color{124, 124, 124, 255};
constexpr color label_color{36, 36, 40, 255};
constexpr color label_shadow{208, 208, 208, 255};
constexpr color status_color{24, 24, 28, 255};

// 4 x 3 grid of action cells condensed to the left; the panel doll owns the right
// edge. Characters anchor at the cell's foot point.
constexpr int grid_columns = 4;
constexpr int cell_width = 125;
constexpr int cell_height = 138;
constexpr int grid_top = 16;
constexpr int anchor_offset_y = 96; // foot anchor inside the cell
constexpr int label_offset_y = 104;
constexpr int view_height = 480;    // UI view height; the paper doll centres vertically within it
constexpr int status_label_y = 444; // the bottom status line
constexpr int status_help_y = 462;  // the help line under the status

constexpr const char* action_lang_ids[game::entity_action_count] = {
	"test.action_stand_peace", "test.action_stand_combat", "test.action_walk_peace",
	"test.action_walk_combat", "test.action_run", "test.action_attack_peace",
	"test.action_attack_combat", "test.action_bow_attack", "test.action_spell_charge",
	"test.action_pickup", "test.action_hit", "test.action_dying"};

} // namespace

character_test_screen::character_test_screen(screen_context& context, std::string autotest_spec)
	: screen(context), m_doll("doll"),
	  m_weapon("weapon"), m_armor("armor"), m_atlases("atlases")
{
	const std::filesystem::path sprites = m_context.asset_root / "sprites";
	// "!<model>" at the end of the autotest spec equips that item pak in the weapon
	// layer instead of the default demo pair (batch item verification)
	std::string item_override;
	const std::size_t bang = autotest_spec.find('!');
	if (bang != std::string::npos)
	{
		item_override = autotest_spec.substr(bang + 1);
		autotest_spec = autotest_spec.substr(0, bang);
	}
	const std::string weapon_pak = item_override.empty() ? "longsword" : item_override;
	static_cast<void>(m_weapon.load_pak(m_context.target,
	                                    sprites / "items" / (weapon_pak + ".pak")));
	static_cast<void>(m_armor.load_pak(m_context.target, sprites / "items" / "chainmail.pak"));
	static_cast<void>(m_atlases.load_pak(m_context.target, sprites / "item_atlases.pak"));

	// resolve the verified item's atlas views from the runtime item map, PER SEX:
	// gendered counterpart items are separate rows with their own icons (the
	// original server shipped each item's sprite/frame individually), so a male
	// row (gender 1) feeds only the male views, a female row (gender 2) only the
	// female views, and unisex rows (gender 0) feed both
	try
	{
		std::ifstream map_file(m_context.asset_root / "data" / "items.json");
		const nlohmann::json map = nlohmann::json::parse(map_file, nullptr, true, true);
		// items.json is the deduped DISPLAY catalog: one entry per look, keyed by model, each
		// carrying a `male` and `female` view {ground_frame, pack_frame, equip_frame} (either may be
		// null for a gender-locked piece). Pull the matching model's two views into the per-sex slots.
		for (const auto& display : map.at("displays"))
		{
			if (!display.contains("model") || display.at("model").is_null() ||
			    display.at("model").get<std::string>() != weapon_pak)
			{
				continue;
			}
			const auto take_view = [](const nlohmann::json& view, int& ground, int& pack, int& equip)
			{
				if (view.is_null())
				{
					return;
				}
				const auto grab = [&view](const char* key, int& out)
				{
					if (out < 0 && view.contains(key) && !view.at(key).is_null())
					{
						out = view.at(key).get<int>();
					}
				};
				grab("ground_frame", ground);
				grab("pack_frame", pack);
				grab("equip_frame", equip);
			};
			if (display.contains("male"))
			{
				take_view(display.at("male"), m_item_ground[0], m_item_pack[0], m_item_equip[0]);
			}
			if (display.contains("female"))
			{
				take_view(display.at("female"), m_item_ground[1], m_item_pack[1], m_item_equip[1]);
			}
			break; // one display per model
		}
	}
	catch (const std::exception& error)
	{
		log::warning("items.json unavailable for the test screen: {}", error.what());
	}

	// one player per action, presented by a stationary doll at its grid cell
	m_players.resize(game::entity_action_count);
	m_dolls.reserve(game::entity_action_count);
	for (std::size_t action = 0; action < game::entity_action_count; ++action)
	{
		m_players[action].start_action(static_cast<game::entity_action>(action));
		const int column = static_cast<int>(action) % grid_columns;
		const int row = static_cast<int>(action) / grid_columns;
		m_dolls.emplace_back(m_players[action], column * cell_width + cell_width / 2,
		                     grid_top + row * cell_height + anchor_offset_y);
	}

	// "u3h2c5s1g1d6f2" presets the settings (any subset, any order); a bare 'f'
	// freezes at step 0 because the key itself zeroes m_frozen_step (-1 = animate)
	int sex = 0;
	const autotest::letter_target targets[] = {{'u', &m_underwear_color}, {'h', &m_hair_style},
	                                           {'c', &m_hair_color},      {'s', &m_skin},
	                                           {'g', &sex},               {'d', &m_direction},
	                                           {'w', &m_equip_state},     {'f', &m_frozen_step}};
	autotest::parse_letter_spec(autotest_spec, targets);
	m_female = (sex == 1);
	m_equip_state %= 4;
	m_underwear_color %= game::appearance_underwear_color_count;
	m_hair_style %= game::appearance_hair_style_count;
	m_hair_color %= game::appearance_hair_color_count;
	m_skin %= game::appearance_skin_count;
	m_direction %= static_cast<int>(game::direction_count);

	apply_appearance();
	apply_frozen_step();
	load_panel_doll(m_female);
}

void character_test_screen::apply_appearance()
{
	for (auto& player : m_players)
	{
		game::appearance& look = player.look();
		look.sex = m_female ? 1 : 0;
		look.skin = static_cast<std::uint8_t>(m_skin);
		look.hair_style = static_cast<std::uint8_t>(m_hair_style);
		look.hair_color = static_cast<std::uint8_t>(m_hair_color);
		look.underwear_color = static_cast<std::uint8_t>(m_underwear_color);
		player.set_direction(static_cast<std::uint8_t>(m_direction));
	}
}

void character_test_screen::apply_frozen_step()
{
	if (m_frozen_step < 0)
	{
		return;
	}
	// park each entity's clock in the middle of the requested frame
	for (std::size_t action = 0; action < m_players.size(); ++action)
	{
		const game::action_timing& timing = game::timing_of(static_cast<game::entity_action>(action));
		m_players[action].start_action(static_cast<game::entity_action>(action));
		m_players[action].advance((m_frozen_step + 0.5) * timing.frame_period_ms / 1000.0);
	}
}

void character_test_screen::load_panel_doll(bool female)
{
	const std::filesystem::path sprites = m_context.asset_root / "sprites";
	m_doll.clear();
	static_cast<void>(m_doll.load_pak(
		m_context.target, sprites / std::format("equip_doll_{}.pak", female ? "female" : "male")));
}

void character_test_screen::handle_event(const event& incoming)
{
	if (incoming.type != event_type::key_down)
	{
		return;
	}
	switch (incoming.key)
	{
	case key_code::escape:
		m_context.manager.set_screen<main_menu_screen>();
		break;
	case key_code::u:
		m_underwear_color = (m_underwear_color + 1) % game::appearance_underwear_color_count;
		break;
	case key_code::h:
		m_hair_style = (m_hair_style + 1) % game::appearance_hair_style_count;
		break;
	case key_code::c:
		m_hair_color = (m_hair_color + 1) % game::appearance_hair_color_count;
		break;
	case key_code::s:
		m_skin = (m_skin + 1) % game::appearance_skin_count;
		break;
	case key_code::g:
		m_female = !m_female;
		load_panel_doll(m_female);
		break;
	case key_code::w:
		m_equip_state = (m_equip_state + 1) % 4;
		break;
	case key_code::left:
		m_direction = (m_direction + static_cast<int>(game::direction_count) - 1) %
		              static_cast<int>(game::direction_count);
		break;
	case key_code::right:
		m_direction = (m_direction + 1) % static_cast<int>(game::direction_count);
		break;
	default:
		break;
	}
	apply_appearance();
}

void character_test_screen::update(double step_seconds)
{
	if (m_frozen_step >= 0)
	{
		return; // parked for deterministic captures
	}
	for (std::size_t action = 0; action < m_players.size(); ++action)
	{
		m_players[action].advance(step_seconds);
		// the test grid showcases every action on a loop, so one-shot actions
		// restart when they finish (exercising the finish event each cycle)
		if (m_players[action].action_finished())
		{
			m_players[action].start_action(static_cast<game::entity_action>(action));
		}
	}
}

void character_test_screen::render(renderer& target)
{
	target.clear(background_color);
	font& body_font = m_context.font_regular;

	for (std::size_t action = 0; action < m_players.size(); ++action)
	{
		const int column = static_cast<int>(action) % grid_columns;
		const int row = static_cast<int>(action) / grid_columns;
		const int anchor_x = column * cell_width + cell_width / 2;
		const int anchor_y = grid_top + row * cell_height + anchor_offset_y;

		m_dolls[action].render(m_context.entities);

		// demo item layers: sprite = action (+12 female); placeholder slots (single
		// tiny frame) mean "no art for this action" and are skipped. These move into
		// entity_renderer when equipment joins the shared appearance data.
		const std::size_t frame = m_players[action].animation_frame();
		const std::size_t item_sprite = action + (m_female ? 12u : 0u);
		const bool wear_armor = (m_equip_state == 2 || m_equip_state == 3);
		const bool wear_weapon = (m_equip_state == 1 || m_equip_state == 2);
		if (wear_armor && m_armor[item_sprite].get_frame_count() >= game::direction_count)
		{
			m_armor[item_sprite].draw(target, frame, anchor_x, anchor_y);
		}
		if (wear_weapon && m_weapon[item_sprite].get_frame_count() >= game::direction_count)
		{
			m_weapon[item_sprite].draw(target, frame, anchor_x, anchor_y);
		}

		const std::string_view label = lang::get(action_lang_ids[action]);
		body_font.draw_text_shadowed(target, label,
		                             anchor_x - body_font.measure_text(label) / 2,
		                             grid_top + row * cell_height + label_offset_y, label_color,
		                             label_shadow);
	}

	// the same appearance lookup the world renderer uses (one panel-doll appearance
	// for the whole grid; player 0 carries it like every other player)
	const appearance::appearance_tints tints = appearance::tints_for(m_players[0].look());

	// the equipment-panel paper doll on the right edge, vertically centered, driven
	// by the same appearance settings. The frames carry the original's panel-position
	// pivots; offset by the body pivot so the doll sits where we want while the
	// layers keep their mutual alignment.
	{
		constexpr int doll_center_x = 570;
		constexpr std::size_t doll_body = 0;
		constexpr std::size_t doll_underwear = 1;
		constexpr std::size_t doll_hair = 2;

		const hb::shared::pak::sprite_frame body_frame = m_doll[doll_body].get_frame(0);
		const int doll_left = doll_center_x - body_frame.width / 2;
		const int doll_top = (view_height - body_frame.height) / 2;
		const int base_x = doll_left - body_frame.pivot_x;
		const int base_y = doll_top - body_frame.pivot_y;

		m_doll[doll_body].draw_tinted(target, 0, base_x, base_y, tints.skin);
		m_doll[doll_underwear].draw_tinted(target, 0, base_x, base_y, tints.underwear);
		m_doll[doll_hair].draw_tinted(target, static_cast<std::size_t>(m_hair_style), base_x, base_y,
		                              tints.hair);

		// the equip overlay at its faithful per-slot anchor (DrawDialogBox_Character:
		// the doll draws at dialog point (171,290); body-worn pieces share it, held
		// and worn-apart pieces have their own anchors per sex)
		const int equip_frame = m_item_equip[m_female ? 1 : 0];
		if (m_equip_state != 0 && equip_frame >= 0)
		{
			struct slot_anchor
			{
				int male_x, male_y, female_x, female_y;
			};
			// indexed by equip position 1..12; doll anchor = (171, 290)
			static constexpr slot_anchor anchors[13] = {
				{171, 290, 171, 290}, // 0 (unused)
				{72, 135, 72, 139},   // 1 head
				{171, 290, 171, 290}, // 2 body
				{171, 290, 171, 290}, // 3 arms
				{171, 290, 171, 290}, // 4 pants
				{171, 290, 171, 290}, // 5 leggings/boots
				{35, 120, 35, 120},   // 6 neck
				{90, 170, 84, 175},   // 7 left hand (shield)
				{57, 186, 60, 191},   // 8 right hand (weapon)
				{57, 186, 60, 191},   // 9 two-hand (bow)
				{32, 193, 32, 193},   // 10 right finger
				{98, 182, 98, 182},   // 11 left finger
				{41, 137, 45, 143},   // 12 back (cape)
			};
			const int pos = (m_item_equip_pos >= 1 && m_item_equip_pos <= 12) ? m_item_equip_pos : 0;
			const slot_anchor& anchor = anchors[pos];
			const int dx = (m_female ? anchor.female_x : anchor.male_x) - 171;
			const int dy = (m_female ? anchor.female_y : anchor.male_y) - 290;
			m_atlases[2].draw(target, static_cast<std::size_t>(equip_frame), base_x + dx, base_y + dy);
		}

		const std::string_view doll_label = lang::get("test.doll");
		body_font.draw_text_shadowed(target, doll_label,
		                             doll_center_x - body_font.measure_text(doll_label) / 2,
		                             doll_top + body_frame.height + 8, label_color, label_shadow);

		// ground and pack views below the doll, pivot-cancelled into a tidy strip
		const auto draw_view = [&](std::size_t atlas_sprite, int atlas_frame, int x, int y)
		{
			if (atlas_frame < 0)
			{
				return;
			}
			const hb::shared::pak::sprite_frame view =
				m_atlases[atlas_sprite].get_frame(static_cast<std::size_t>(atlas_frame));
			m_atlases[atlas_sprite].draw(target, static_cast<std::size_t>(atlas_frame),
			                             x - view.pivot_x, y - view.pivot_y);
		};
		const int view_y = doll_top + body_frame.height + 26;
		draw_view(0, m_item_ground[m_female ? 1 : 0], doll_center_x - 34, view_y);
		draw_view(1, m_item_pack[m_female ? 1 : 0], doll_center_x + 14, view_y);
	}

	const std::string status =
		std::format("{}   {} {}   {} {}   {} {}   {} {}   {} {}   {} {}", lang::get(m_female ? "test.female" : "test.male"),
	                lang::get("test.skin"), m_skin, lang::get("test.underwear"), m_underwear_color,
	                lang::get("test.hair_style"), m_hair_style, lang::get("test.hair_color"),
	                m_hair_color, lang::get("test.direction"), m_direction,
	                lang::get("test.equip"), m_equip_state);
	body_font.draw_text_shadowed(target, status, 8, status_label_y, status_color, label_shadow);
	body_font.draw_text_shadowed(target, lang::get("test.help"), 8, status_help_y, status_color, label_shadow);
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
