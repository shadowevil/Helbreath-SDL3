#include "character_sheet_test_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "autotest.h"
#include "main_menu_screen.h"
#include "screen_manager.h"

#include "shared/game/item.h"

#include <memory>

namespace hb::client
{
namespace
{
namespace game = hb::shared::game;
constexpr color background_color{52, 50, 56, 255};
} // namespace

character_sheet_test_screen::character_sheet_test_screen(screen_context& context, std::string spec)
	: screen(context)
{
	int sex = 0;
	int skin = 0;
	int hair = 2;
	int hair_color = 5;
	int underwear = 0;
	const autotest::letter_target targets[] = {{'g', &sex}, {'h', &hair}, {'c', &hair_color},
	                                           {'s', &skin}, {'u', &underwear}};
	autotest::parse_letter_spec(spec, targets);
	m_look.sex = static_cast<std::uint8_t>(sex % 2);
	m_look.skin = static_cast<std::uint8_t>(skin % game::appearance_skin_count);
	m_look.hair_style = static_cast<std::uint8_t>(hair % game::appearance_hair_style_count);
	m_look.hair_color = static_cast<std::uint8_t>(hair_color % game::appearance_hair_color_count);
	m_look.underwear_color = static_cast<std::uint8_t>(underwear % game::appearance_underwear_color_count);

	// mock equipped gear so the doll + slots show something: a dagger in the main hand, a shield off-hand
	panel_item dagger;
	dagger.guid = 1;
	dagger.display_id = 1;
	dagger.location = static_cast<int>(game::item_location::equipped);
	dagger.equip_position = static_cast<int>(game::equip_position::right_hand);
	panel_item shield;
	shield.guid = 2;
	shield.display_id = 22;
	shield.location = static_cast<int>(game::item_location::equipped);
	shield.equip_position = static_cast<int>(game::equip_position::left_hand);
	m_mock_items = {dagger, shield};

	// the dialog system only opens REGISTERED ids; register the configured sheet, then open it by id
	m_dialogs.register_dialog(dialog_id::character_sheet, [this]()
	                          {
		                          auto sheet = std::make_unique<character_sheet_dialog>();
		                          sheet->set_look(m_look);
		                          sheet->set_items(m_mock_items);
		                          // mock live stats: vitals + the seven attributes (str,vit,dex,int,mag,spi,agi) + unspent
		                          sheet->set_stats({12, 1240, 5000, 118, 120, 76, 80, 55, 60,
		                                            {45, 60, 38, 22, 15, 18, 30}, 6});
		                          sheet->center_in(m_context.target.ui_width(), 480);
		                          return sheet;
	                          });
	m_dialogs.open(dialog_id::character_sheet);
}

void character_sheet_test_screen::handle_event(const event& incoming)
{
	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		m_context.manager.set_screen<main_menu_screen>();
		return;
	}
	m_dialogs.handle_event(incoming, m_context);
}

void character_sheet_test_screen::update(double step_seconds)
{
	m_dialogs.update(step_seconds, m_context);
}

void character_sheet_test_screen::render(renderer& target)
{
	target.clear(background_color);
	m_dialogs.render_under_hud(target, m_context);
	m_dialogs.render_drag_overlay(target, m_context); // show the floating icon when dragging a worn item off
	m_dialogs.render_over_hud(target, m_context);
	m_dialogs.render_tooltip_overlay(target, m_context); // item tooltips moved to their own pass (drawn last)
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
