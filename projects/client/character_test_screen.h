#pragma once

#include "shared/util/claude_testing.h"
#ifdef DEF_CLAUDE_TESTING

#include "doll.h"
#include "entity_renderer.h"
#include "screen.h"
#include "sprite_collection.h"

#include "shared/game/player.h"

#include <string>
#include <vector>

namespace hb::client
{

// Developer test screen (--start-screen test): twelve player entities - one per
// action - presented by stationary dolls in a grid, all driven by the shared
// entity simulation (action state machine, timing tables, frame math). Keys:
// U underwear color, H hair style, C hair color, S skin tone, G body
// (male/female), W equip demo items, left/right rotate all, Escape to the menu.
//
// autotest_spec ("u<n>h<n>c<n>s<n>g<n>d<n>f<n>" via --start-screen test:...)
// presets the settings for headless screenshot verification; "!<model>" equips
// that item pak in the weapon layer.
class character_test_screen final : public screen
{
public:
	explicit character_test_screen(screen_context& context, std::string autotest_spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	void apply_appearance();
	void apply_frozen_step();
	void load_panel_doll(bool female);

	std::vector<hb::shared::game::player> m_players; // one per action
	std::vector<doll> m_dolls;                       // stationary presenters, one per cell

	sprite_collection m_doll;    // the equipment-panel paper doll (equip_doll_*.pak)
	sprite_collection m_weapon;  // the verified item (default longsword, "!model" override)
	sprite_collection m_armor;   // demo item: chainmail.pak (items/)
	sprite_collection m_atlases; // item_atlases.pak (ground / pack / equip views)
	int m_equip_state = 0;       // W cycles: none / weapon / weapon+armor / armor
	// atlas frames for the verified item, resolved from assets/client/data/items.json per sex
	// ([0] = male, [1] = female): the display's male and female views supply
	// their own frames (either view may be null; -1 = none)
	int m_item_ground[2] = {-1, -1};
	int m_item_pack[2] = {-1, -1};
	int m_item_equip[2] = {-1, -1};
	int m_item_equip_pos = 8; // doll anchor slot; equip_pos left the display map, dev assumes held-weapon
	bool m_female = false;
	int m_skin = 0;
	int m_underwear_color = 0;
	int m_hair_style = 0;
	int m_hair_color = 0;
	int m_direction = 4; // face the camera (original direction order: 4 = down)
	int m_frozen_step = -1; // autotest "f<N>": freeze every animation at step N
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
