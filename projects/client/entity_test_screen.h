#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "camera.h"
#include "creature_renderer.h"
#include "screen.h"
#include "tile_atlas.h"

#include "shared/game/entity.h"
#include "shared/game/entity_registry.h"
#include "shared/game/map_file.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hb::client
{

// Client-side entity test screen (DEF_CLAUDE_TESTING only). Drives a REAL entity (built through the
// entity_registry + make_entity factory) so it exercises the production path end to end: the shared
// animation clock (entity::animation_frame), the polymorphic creature_renderer, the projected
// shadow, and tile-to-tile movement (entity::start_move + move_progress + camera entity_render_center).
// It addresses entities by display_id and actions by the canonical action id - the exact handles the
// server will send. Use it to verify each converted entity's art, animation, shadow and motion before
// it is wired to a live server entity.
//
// Spec (start-screen "entity-test:<name>[,<action>[,move]]"): <name> selects the entity by internal
// name, <action> (stand/walk/attack/hit/dying) the starting action, and the literal "move" starts the
// auto-walk movement test.
//
// Keys: up/down cycle entities, left/right rotate the 8 facings, a cycles the action (restarting it),
// r replays the current action, w toggles auto-walk, o cycles the shadow mode, g toggles the tile
// grid, esc returns to the menu.
class entity_test_screen final : public screen
{
public:
	explicit entity_test_screen(screen_context& context, std::string spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

	[[nodiscard]] bool shows_cursor() const override { return false; }

private:
	void select_entity(std::size_t index);
	void set_action(std::uint8_t action);          // switch the at-rest action, restarting its clock
	[[nodiscard]] std::uint8_t sheet_count() const; // action sheets this entity actually carries
	void begin_step();                              // start one auto-walk tile step, bouncing in a box
	void draw_ground(renderer& target);
	void draw_grid(renderer& target);

	void render_detail(renderer& target);  // single-entity inspect / movement view
	void render_gallery(renderer& target); // paginated grid of ALL entities, each animated
	void load_gallery_page();               // (re)load the current page's entity paks
	[[nodiscard]] int gallery_page_count() const;

	hb::shared::game::entity_registry m_registry;
	std::vector<std::uint16_t> m_available; // display_ids whose entities/<name>.pak exists, sorted
	std::size_t m_index = 0;

	creature_renderer m_renderer;
	std::unique_ptr<hb::shared::game::entity> m_subject;
	std::uint8_t m_action = 0; // the at-rest action selected for inspection (overridden while walking)

	camera m_camera;
	bool m_walking = false;
	bool m_grid = false;

	std::int16_t m_home_x = 0; // patrol anchor; the fixed camera centers here so the entity slides in view
	std::int16_t m_home_y = 0;

	// ground backdrop (a real map's tiles) so shadows are judged on actual terrain
	hb::shared::game::map_data m_ground_map;
	tile_atlas m_ground_atlas;
	bool m_ground_ready = false;

	// --- gallery mode: every entity at once, each animated, cycling its actions ---
	// One entity's resident art for the gallery. The gallery animates from the PAK's real per-action
	// frame counts (which vary per entity) rather than the class clock, so it faithfully shows what
	// each converted pak contains. Only the current page is resident (these paks are large).
	struct gallery_cell
	{
		std::uint16_t display_id = 0;
		std::string name;
		std::unique_ptr<sprite_collection> sheets;
		shadow_caster shadow;
		std::vector<std::size_t> sheet_frames; // total frames per action sheet (8 directions worth)
	};

	bool m_gallery = false;          // gallery (all entities) vs detail (single entity) mode
	bool m_doll = false;             // paper-doll view (stationary UI representation) vs in-world animated
	int m_page = 0;                  // current gallery page
	double m_gallery_elapsed = 0.0;  // gallery animation clock (action + frame cycling)
	std::vector<gallery_cell> m_cells; // the current page's loaded entities
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
