#pragma once

#include "doll.h"
#include "overlay.h"
#include "screen.h"
#include "server_request.h"
#include "sprite_collection.h"
#include "text_box.h"

#include "shared/game/player.h"
#include "shared/net/protocol.h"

#include <memory>
#include <string>
#include <vector>

namespace hb::client
{

// The create-new-character page: name field, five appearance rows with arrow
// steppers, an archetype selector that fills the seven stats with a starting
// spread, the seven stats each starting at the base floor with a fixed pool of
// creation points to distribute (still editable after picking an archetype), and
// the live preview - a player entity walking in the porthole, turning to show
// every direction, rendered exactly as it will appear in game.
//
// autotest_spec ("g<n>s<n>h<n>c<n>u<n>!<name>" via --start-screen charcreate:...)
// presets the appearance, sets the name and presses Create automatically.
class character_create_screen final : public screen
{
public:
	explicit character_create_screen(screen_context& context, std::string autotest_spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	int points_left() const;
	const char* hover_hint_id() const;
	void build_presets();          // adopt the server-sent archetype presets, or the built-in fallback
	void layout_preset_buttons();  // flow the optional archetype buttons across the form panel's bottom band
	void apply_archetype(int index); // fill m_stats from the preset at index (a no-op if out of range)
	void apply_preview_appearance();
	void on_create();
	void on_cancel();
	void finish_request(std::string_view lang_id, bool success);

	void load_panel_doll();

	hb::shared::game::player m_preview;
	doll m_preview_doll;
	sprite_collection m_panel_doll; // the equipment-panel portrait (equip_doll_*.pak)
	int m_panel_doll_sex = -1;      // which sex the loaded portrait belongs to
	double m_turn_elapsed = 0.0;

	text_box m_name;
	text_box_group m_boxes;
	overlay m_overlay;
	server_request m_request;

	int m_gender = 0; // 0 male, 1 female
	int m_skin = 0;
	int m_hair_style = 0;
	int m_hair_color = 0;
	int m_underwear_color = 0;
	// the seven primary stats (str, vit, dex, int, mag, spi, agi); each starts at the base floor and the
	// creation-point pool is distributed on top. The player may allocate freely, or click an OPTIONAL
	// archetype button to fill them with a suggested spread (and then still adjust).
	int m_stats[7] = {10, 10, 10, 10, 10, 10, 10};
	// the archetype presets offered as optional buttons: from the login response (dev-authored in world.db)
	// or the built-in fallback. The name is the raw INTERNAL name, shown as-is (localization is a future-cache
	// job). m_preset_rects holds each button's laid-out rect (parallel to m_presets).
	std::vector<hb::shared::net::archetype_preset> m_presets;
	std::vector<rect> m_preset_rects;

	bool m_mouse_down = false; // left button held, so steppers/buttons can show a pressed state

	std::string m_autotest_spec;
	bool m_autotest_fired = false;
};

} // namespace hb::client