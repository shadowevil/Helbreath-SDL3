#pragma once

#include "shared/util/claude_testing.h"
#ifdef DEF_CLAUDE_TESTING

#include "screen.h"
#include "shadow.h"
#include "sprite_collection.h"
#include "tile_atlas.h"

#include "shared/game/map_file.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{

// Developer shadow inspector. Loads objects.pak and draws map objects, each with its projected shadow,
// so the shape, base-connection and darkening of any object's shadow can be checked in isolation -
// unlike the in-world scene where a shadow can be lost against dark terrain or other objects. Two modes:
//
//   --start-screen shadow-test                 - DETAIL: a curated spread of large/irregular objects,
//                                                two per page, big, with size/pivot read-outs.
//   --start-screen shadow-test:<id>,<id>,...   - DETAIL of specific display_ids (zoom in on a reported
//                                                object).
//   --start-screen shadow-test:grid[,<page>]   - GRID: EVERY object, scaled to fit a labelled cell, so
//                                                all objects can be swept for shadow problems. Each cell
//                                                shows the object + shadow + its display_id (relay that
//                                                id to flag a bad one). The optional page boots straight
//                                                to that page (for unattended per-page screenshots).
//
// 'o' cycles the shadow mode; the arrow keys page; Escape returns to the menu.
class shadow_test_screen final : public screen
{
public:
	explicit shadow_test_screen(screen_context& context, std::string spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

	[[nodiscard]] bool shows_cursor() const override
	{
		return false;
	}

private:
	[[nodiscard]] int per_page() const;
	[[nodiscard]] int page_count() const;
	// Fills m_ids with every valid display_id packed in objects.pak (enumerated by the dense display_id ->
	// cell arithmetic, so no registry file is needed).
	void build_all_ids();
	void render_detail(renderer& target); // two large objects per page with read-outs
	void render_grid(renderer& target);   // every object scaled into a labelled grid cell
	// Draws a region of a real isometric map's ground tiles to fill the view, so shadows are judged
	// against the actual ground (where the iso geometry matters), not a flat backdrop.
	void draw_ground(renderer& target);

	sprite_collection m_objects; // objects.pak sheets (the runtime object art)
	shadow_caster m_shadows{shadow_anchor::tile_left}; // the same projected shadows the in-world screen draws
	std::vector<std::uint16_t> m_ids;
	hb::shared::game::map_data m_ground_map; // a real map's tiles, the iso-ground backdrop (detail mode)
	tile_atlas m_ground_atlas;
	bool m_ground_ready = false;
	bool m_grid = false;
	int m_page = 0;
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
