#pragma once

#include "doll.h"
#include "entity_renderer.h"
#include "overlay.h"
#include "screen.h"
#include "sprite_collection.h"
#include "text_box.h"

#include "shared/game/player.h"
#include "shared/net/connection.h"

#include <optional>
#include <string>

namespace hb::client
{

// The create-new-character page, faithful to the original (GameDialog page 9):
// name field, five appearance rows with arrow steppers, six stats fed by a
// 70-point pool (each 10..14), and the live preview - a player entity walking
// in the porthole, turning to show every direction, rendered exactly as it
// will appear in game.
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
	void apply_preview_appearance();
	void on_create();
	void on_cancel();
	void finish_request(std::string_view lang_id, bool success);

	void load_panel_doll();

	entity_renderer m_entities;
	hb::shared::game::player m_preview;
	doll m_preview_doll;
	sprite_collection m_panel_doll; // the equipment-panel portrait (equip_doll_*.pak)
	int m_panel_doll_sex = -1;      // which sex the loaded portrait belongs to
	double m_turn_elapsed = 0.0;

	text_box m_name;
	text_box_group m_boxes;
	overlay m_overlay;
	std::optional<hb::shared::net::connection> m_connection;
	double m_awaiting_elapsed = 0.0;
	bool m_awaiting_response = false;

	int m_gender = 0; // 0 male, 1 female
	int m_skin = 0;
	int m_hair_style = 0;
	int m_hair_color = 0;
	int m_underwear_color = 0;
	int m_stats[6] = {10, 10, 10, 10, 10, 10}; // str, vit, dex, int, mag, chr

	std::string m_autotest_spec;
	bool m_autotest_fired = false;
	int m_mouse_x = 0;
	int m_mouse_y = 0;
};

} // namespace hb::client