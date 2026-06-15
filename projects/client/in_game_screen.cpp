#include "in_game_screen.h"

#include "entity_renderer.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "renderer.h"
#include "screen_manager.h"
#include "tile_sheet_set.h"

#include "shared/game/object_registry.h"
#include "shared/game/tile_registry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
namespace
{

namespace game = hb::shared::game;

// 640x480 view. The world is black where no ground is drawn (map edge); the connecting/failed
// status screens use a plain dusk fill instead.
constexpr color world_void_color{0, 0, 0, 255};
constexpr color background_color{40, 44, 54, 255};
constexpr color title_color{236, 232, 220, 255};
constexpr color label_color{214, 214, 222, 255};
constexpr color label_shadow{10, 10, 14, 255};

constexpr int view_width = 640;
constexpr int view_height = 480;
// teleport fade transition: fade to black, switch maps at full black, fade back in (<= 0.5s total)
constexpr double warp_fade_out_seconds = 0.25;
constexpr double warp_fade_in_seconds = 0.25;
// foot anchor at the view center (the player owns the middle of the screen, as in game);
// the sprite's pivots place the body upward from this point
constexpr int character_anchor_x = 320;
constexpr int character_anchor_y = 248;
constexpr int title_y = 24;
constexpr int location_y = 46;
constexpr int status_y = 220;
constexpr int hint_y = 452;

// A square minimap widget flush in the top-right corner of the view.
constexpr int minimap_size = 170; // matches the minimap pak's whole-map (full zoom-out) level
constexpr int minimap_margin = 0;

constexpr int tile_pixels = 32;
// BASE radius (at zoom L=1), in tiles, of the ground drawn around the player. This is a RENDER margin:
// 14 tiles reaches past every corner of the 640x480 view (the farthest is ~12.7 tiles away), so the
// whole visible area is always covered and the drawn boundary stays off-screen - room for oversized
// objects and smooth scrolling. (User directive: circular radial step outward, 14 tiles.) The live
// radii (m_render_radius_tiles / m_object_render_radius_tiles) are this BASE times the zoom level L,
// so the larger far-zoom view's corners stay covered.
constexpr int base_render_radius_tiles = 14;

// Objects are culled to 1.5x the tile render radius, NOT the tile radius. A large object (a tall tree
// or building) whose anchor tile is past the ground edge can still overhang far into view, so it must
// be drawn while its anchor is well outside the tile radius - otherwise it blips in as the player
// nears it. 1.5x gives a generous overhang margin past the drawn ground.
constexpr int base_object_render_radius_tiles = base_render_radius_tiles * 3 / 2; // 1.5x = 21 tiles

// A map object anchors to its tile exactly as the original did. The original drew objects at
// (ix-16, iy-16) where ix,iy is the tile reference = the tile CENTER (the same point the player foot
// anchors to, entity_render_center -> tile*32 + 16). So in our coords the anchor is
// tile_center - 16 = origin + tile*32 (the tile's top-left); the sprite's own per-frame pivot then
// positions it. (My first cut wrongly subtracted another 16 and landed objects on the 4-tile corner.)
constexpr int object_anchor_offset = 0;

// Pack a non-negative tile (x, y) into one key (tiles fit in 16 bits) - the streamed-teleport-tile set
// and the debug tint lookups key off it.
[[nodiscard]] std::uint32_t pack_tile(int x, int y)
{
	return (static_cast<std::uint32_t>(x) << 16) | (static_cast<std::uint32_t>(y) & 0xffffu);
}

// click-to-move pacing
constexpr double repath_interval_seconds = 1.0; // while the mouse is held, re-path toward the cursor this often
constexpr double facing_throttle_seconds = 0.1; // right-click facing turns at most ~10/s (the original cadence)
// Most predicted steps that may be unconfirmed at once (the original's in-flight window). Prediction
// pauses at this cap so a stalled/slow server cannot let the client run arbitrarily far ahead.
constexpr int max_in_flight_moves = 6;

#ifdef DEF_CLAUDE_TESTING
// how far one arrow-key press nudges the debug free-cam (two tiles per press)
constexpr double free_cam_pan_pixels = tile_pixels * 2.0;
// debug path overlay: planned path light green, the tile being stepped into darker green
constexpr color path_planned_color{120, 230, 120, 110};
constexpr color path_entering_color{40, 150, 40, 160};
// debug tile tints (key 'h'), low alpha so the ground reads through. Per-tile precedence (one fill):
// teleport > gameobject > non-walkable.
constexpr color tint_teleport_color{120, 200, 255, 90};
constexpr color tint_object_color{120, 255, 140, 90};
constexpr color tint_blocked_color{255, 110, 110, 90};
#endif

// Walkability oracle over the loaded map for the pathfinder: in-bounds AND not blocked AND not water
// (our deviation - the 1999 model let water pass). Dynamic blocks (other entities) join in a later phase.
class map_passability final : public game::passability
{
public:
	explicit map_passability(const game::map_data& map) : m_map(map) {}

	[[nodiscard]] bool is_walkable(int x, int y) const override
	{
		return m_map.is_passable(x, y); // in-bounds AND not blocked AND not water (shared with the server)
	}

private:
	const game::map_data& m_map;
};

} // namespace

in_game_screen::in_game_screen(screen_context& context, std::string world_host,
                               std::uint16_t world_port, std::string ticket, std::string character)
	: screen(context), m_character(std::move(character)),
	  m_camera(view_width, view_height, character_anchor_x, character_anchor_y, tile_pixels)
{
	m_camera.follow(m_player); // the view tracks the local player by default
	apply_camera_zoom(m_context.graphics.camera_zoom); // seat the persisted zoom (view size + radii)
	m_networked = true;        // connected play: predicted steps are validated by the world server
#ifdef DEF_CLAUDE_TESTING
	m_auto_move_on_enter = m_context.auto_move_after_enter; // end-to-end move-protocol test hook
#endif
	if (!m_connection.begin(world_host, world_port))
	{
		m_phase = phase::failed;
		return;
	}
	// queue the claim immediately; it buffers until the connect handshake settles
	hb::shared::net::world_enter_request request;
	request.character = m_character;
	request.ticket = std::move(ticket);
	m_connection.queue(request.serialize());
}

#ifdef DEF_CLAUDE_TESTING
in_game_screen::in_game_screen(screen_context& context, local_test test)
	: screen(context), m_local_test(true), m_character("observer"),
	  m_camera(view_width, view_height, character_anchor_x, character_anchor_y, tile_pixels)
{
	m_camera.follow(m_player); // the view tracks the spawned player by default
	apply_camera_zoom(m_context.graphics.camera_zoom); // seat the persisted zoom (view size + radii)
	// no servers: load the named map locally, stand at its center, go straight to entered so the
	// renderer / minimap can be measured on any map (load_world_map builds the atlas + loads the
	// minimap's pre-baked LOD pyramid pak)
	m_map_name = std::move(test.map_name);
	load_world_map();
	if (m_map.width > 0 && m_map.height > 0)
	{
		// spawn at the requested tile, or the map center when unspecified (negative)
		const int spawn_x =
			test.spawn_x >= 0 ? std::min(test.spawn_x, m_map.width - 1) : m_map.width / 2;
		const int spawn_y =
			test.spawn_y >= 0 ? std::min(test.spawn_y, m_map.height - 1) : m_map.height / 2;
		m_player.set_tile(static_cast<std::int16_t>(spawn_x), static_cast<std::int16_t>(spawn_y));
	}
	m_player.start_action(game::entity_action::stand_peace);
	m_phase = phase::entered;

	if (test.mode == "observer")
	{
		m_overview = true; // debug whole-map overview (every tile)
	}
	else if (test.mode == "full")
	{
		m_minimap.cycle_zoom(-2); // full zoom-out (whole map, marker rides to the player)
	}
	else if (test.mode == "1chunk")
	{
		m_minimap.cycle_zoom(2); // max zoom-in (player-centered window)
	}
	else if (test.mode == "autowalk" || test.mode == "autorun")
	{
		m_autowalk = true; // step east a dozen tiles to verify the move state + slide
		m_autowalk_remaining = 12;
		m_autowalk_dir = game::direction::east;
		m_local_player_visible = true;
		m_run_toggle = (test.mode == "autorun"); // autorun exercises the run cadence
	}
	else if (test.mode == "pathto")
	{
		m_local_player_visible = true;
		// stand at the map center; the trailing x,y (if given) are the GOAL, else a diagonal offset.
		// Pathfind to it and walk the route, exercising the A* + path-follow + debug path overlay.
		const int center_x = m_map.width / 2;
		const int center_y = m_map.height / 2;
		m_player.set_tile(static_cast<std::int16_t>(center_x), static_cast<std::int16_t>(center_y));
		const int goal_x = test.spawn_x >= 0 ? std::min(test.spawn_x, m_map.width - 1) : center_x + 22;
		const int goal_y = test.spawn_y >= 0 ? std::min(test.spawn_y, m_map.height - 1) : center_y + 14;
		issue_move_to(goal_x, goal_y);
		hb::log::info("pathto: from ({},{}) to ({},{}) - {} step path", center_x, center_y, goal_x,
		              goal_y, m_path.size());
	}
	// "2x2" and "" use the default (two_by_two)
	hb::log::info("in_game local test: map '{}' mode '{}' at ({},{})", m_map_name, test.mode,
	              m_player.tile_x(), m_player.tile_y());
}
#endif

void in_game_screen::apply_camera_zoom(float zoom)
{
	// The world view is the 640x480 view scaled by the linear zoom factor: it stays 4:3 (so it fills
	// the window with no extra bars and the mouse maps by a uniform scale), tiles render at native 32px
	// (seamless), and the ORIGINAL anchor scaled by the zoom keeps the player tile centered. Partial
	// tiles at the edges are fine. The camera transform stays 1:1; end_world_layer composites the larger
	// view to the window (an exact integer magnify at zoom 1.0/2.0, sharp-bilinear in between). The
	// UI/HUD/minimap never zoom (they keep the fixed 640x480 logical space). Render radii scale with the
	// zoom so the larger view's corners stay covered.
	m_camera_zoom = zoom;
	const int view_w = static_cast<int>(std::lround(view_width * zoom));
	const int view_h = static_cast<int>(std::lround(view_height * zoom));
	const int anchor_x = static_cast<int>(std::lround(character_anchor_x * zoom));
	const int anchor_y = static_cast<int>(std::lround(character_anchor_y * zoom));
	m_camera.set_viewport(view_w, view_h, anchor_x, anchor_y);
	m_render_radius_tiles = static_cast<int>(std::ceil(base_render_radius_tiles * zoom));
	m_object_render_radius_tiles = static_cast<int>(std::ceil(base_object_render_radius_tiles * zoom));
}

void in_game_screen::apply_spawn(const hb::shared::net::world_enter_response& spawn)
{
	m_player.look() = spawn.look;
	m_player.set_id(spawn.object_id);
	m_player.set_direction(spawn.direction);
	m_player.set_tile(static_cast<std::int16_t>(spawn.x), static_cast<std::int16_t>(spawn.y));
	m_player.start_action(game::entity_action::stand_peace);
	m_map_name = spawn.map_name;
	m_phase = phase::entered;
	hb::log::info("entered world '{}' as '{}' (object {}) at ({},{})", spawn.map_name, spawn.name,
	              spawn.object_id, spawn.x, spawn.y);
	// fresh entry: no streamed world state yet (the server streams the spawn AOI right after this). This
	// screen enters once, so these are empty already - but it keeps the invariant that the streamed object/
	// teleport/entity sets are owned by the spawn/warp reset, since load_map_objects no longer clears them.
	m_map_objects.clear();
	m_teleport_tiles.clear();
	m_remote_entities.clear();
	load_world_map();

#ifdef DEF_CLAUDE_TESTING
	if (m_auto_move_on_enter && m_map_ready)
	{
		// path a short walk from the spawn so the predict -> request -> confirm loop runs against the
		// real server (A* routes around anything blocked, so every step should be accepted)
		constexpr int auto_move_tiles = 8;
		issue_move_to(spawn.x + auto_move_tiles, spawn.y);
		hb::log::info("auto-move on enter: {} step path queued", m_path.size());
	}
#endif
}

void in_game_screen::apply_warp(const hb::shared::net::world_warp& warp)
{
	// Snap the player to the destination (no slide) facing the warp direction, standing. The server is
	// authoritative. This runs at the fade-out midpoint, behind full black, so the swap is hidden. The
	// OLD-map dynamic state (objects, teleport tiles, remote entities, movement) was ALREADY dropped in
	// begin_warp, BEFORE the server streamed the new map's AOI - so the streams that arrive during the
	// fade survive into here instead of being wiped. This step only re-homes the view and loads the new
	// map's tiles / art / minimap; it must NOT clear the streamed sets.
	m_player.set_tile(warp.x, warp.y);
	m_player.set_direction(warp.direction);
	m_player.start_action(game::entity_action::stand_peace);
	m_map_name = warp.map_name;

	load_world_map(); // loads m_map + tile atlas + minimap + objects.pak art for the new map
	hb::log::info("warped to '{}' at ({},{})", m_map_name, warp.x, warp.y);
}

void in_game_screen::begin_warp(const hb::shared::net::world_warp& warp)
{
	// Teleport transition: fade to black, switch maps at full black (apply_warp), fade back in - so the
	// map swap is hidden and the whole teleport reads as a clean ~0.5s fade. Input is locked for the
	// duration (the movement blocks and issue_move_to gate on m_warp_fade). The server has already warped
	// us authoritatively and is streaming the new map's AOI; this is purely the visual transition.
	m_pending_warp = warp;
	m_warp_fade = warp_fade::out;
	m_warp_fade_seconds = 0.0;
	m_player.start_action(game::entity_action::stand_peace); // idle on the tile while the screen fades out

	// Drop ALL old-map state the instant the warp arrives - this MUST happen here, not at the midpoint
	// swap. The server streams the new map's AOI (objects, teleport tiles, entities) immediately after the
	// warp message, in the same tick, so those streams reach the client DURING the fade. If we cleared at
	// apply_warp (the midpoint) we would wipe them, and the new map would render empty until the player
	// walked out of and back into range. Clearing here means the new streams land in an empty set and
	// survive the swap. Movement/path go too: input is locked while fading, but a held mouse or a pending
	// goal would otherwise re-path the moment we land.
	m_map_objects.clear();
	m_teleport_tiles.clear();
	m_remote_entities.clear();
	m_path.clear();
	m_path_index = 0;
	m_has_move_goal = false;
	m_mouse_held = false;
	m_unconfirmed_moves = 0;
}

void in_game_screen::load_world_map()
{
	// The static tile layout is a local asset (the original client carried its maps too); the
	// server stays authoritative for positions. A missing or broken map is non-fatal - the player
	// still stands, just without ground - so this never throws out of the spawn path.
	try
	{
		const std::filesystem::path map_path =
			m_context.asset_root / "maps" / (m_map_name + ".map");
#ifdef DEF_CLAUDE_TESTING
		const auto load_t0 = std::chrono::steady_clock::now();
#endif
		m_map = hb::shared::game::load_map(map_path);
		const std::filesystem::path tile_pak = m_context.asset_root / "sprites" / "tiles.pak";
		// decode the tile sheets for the atlas (the minimap loads its own pre-baked pak separately)
		tile_sheet_set sheets(tile_pak);
#ifdef DEF_CLAUDE_TESTING
		const auto load_t1 = std::chrono::steady_clock::now();
#endif
		m_map_ready = m_tiles.build(m_context.target, sheets, m_map.tile_id);
#ifdef DEF_CLAUDE_TESTING
		const auto load_t2 = std::chrono::steady_clock::now();
		const auto as_ms = [](auto from, auto to)
		{ return std::chrono::duration<double, std::milli>(to - from).count(); };
		hb::log::info("map load timing: read+pak {:.1f} ms, atlas build {:.1f} ms", as_ms(load_t0, load_t1),
		              as_ms(load_t1, load_t2));
#endif
		if (!m_map_ready)
		{
			hb::log::warning("map '{}' tiles unavailable - drawing the player without ground", m_map_name);
		}
		// point the minimap at this map's pre-baked LOD pyramid pak (missing pak -> empty, no-op draw)
		m_minimap.load(m_context.target,
		               m_context.asset_root / "sprites" / "minimaps" / (m_map_name + ".pak"), m_map);
	}
	catch (const std::exception& error)
	{
		hb::log::warning("could not load map '{}': {}", m_map_name, error.what());
		m_map_ready = false;
	}

	load_map_objects();
}

std::size_t in_game_screen::draw_map(renderer& target)
{
	const int player_x = m_player.tile_x();
	const int player_y = m_player.tile_y();
	// Screen position of a tile's top-left comes from the camera's single integer shift (origin):
	// the center world pixel lands on the anchor, every tile steps out by whole tiles, and the
	// shift moves sub-tile with the slide so the ground scrolls smoothly while staying seamless.
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();
	const int radius_squared = m_render_radius_tiles * m_render_radius_tiles;

	std::size_t drawn = 0;
	for (int tile_y = player_y - m_render_radius_tiles; tile_y <= player_y + m_render_radius_tiles; ++tile_y)
	{
		for (int tile_x = player_x - m_render_radius_tiles; tile_x <= player_x + m_render_radius_tiles; ++tile_x)
		{
			const int offset_x = tile_x - player_x;
			const int offset_y = tile_y - player_y;
			if (offset_x * offset_x + offset_y * offset_y > radius_squared)
			{
				continue; // outside the circular radius
			}
			if (!m_map.in_bounds(tile_x, tile_y))
			{
				continue; // past the edge of the world
			}
			const std::uint16_t id = m_map.tile_id[m_map.index(tile_x, tile_y)];
			if (id == hb::shared::game::tile_registry::none)
			{
				continue; // no ground tile here
			}
			m_tiles.draw(target, id, origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels);
			++drawn;
		}
	}
	return drawn;
}

void in_game_screen::load_map_objects()
{
	// objects.pak holds the runtime object ART - one global file, (re)loaded so any streamed display_id can
	// be drawn. Object PLACEMENTS are SERVER-OWNED: they arrive only as object_appeared streams (which fill
	// m_map_objects), never loaded from client-side files. The .mapobj.json sidecars + object registry are
	// server / asset-pipeline data, not client assets. The placement set is reset by the spawn/warp reset
	// (apply_spawn / begin_warp), NOT here: this runs at the fade-out midpoint, AFTER the server has already
	// streamed the new map's objects, so clearing here would wipe them.
	static_cast<void>(
		m_objects.load_pak(m_context.target, m_context.asset_root / "sprites" / "objects.pak"));
}

void in_game_screen::draw_world_sorted(renderer& target, double extra_seconds)
{
	const int player_x = m_player.tile_x();
	const int player_y = m_player.tile_y();
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();
	const int radius_squared = m_object_render_radius_tiles * m_object_render_radius_tiles;

	// One renderable: an object OR an entity, keyed by its anchor TILE for depth. Greater tile_y
	// (then greater tile_x) draws LAST = on top - the original's row-major (y then x) object order.
	// On a tie an entity (tie = 1) draws after a same-tile object (tie = 0), so a character stands in
	// front of a ground decal on its tile. Tall objects sort by their BASE tile, so a character one
	// row below a tree correctly overdraws it.
	struct draw_item
	{
		int tile_y = 0;
		int tile_x = 0;
		int tie = 0;
		const map_object* object = nullptr;
		const game::entity* entity = nullptr;
	};
	std::vector<draw_item> items;
	items.reserve(m_map_objects.size() + m_remote_entities.size() + 1);

	for (const auto& entry : m_map_objects)
	{
		const map_object& object = entry.second;
		const int offset_x = object.tile_x - player_x;
		const int offset_y = object.tile_y - player_y;
		if (offset_x * offset_x + offset_y * offset_y > radius_squared)
		{
			continue; // outside the object render radius
		}
		items.push_back({object.tile_y, object.tile_x, 0, &object, nullptr});
	}
	for (const auto& remote : m_remote_entities)
	{
		const game::entity& other = remote.second;
		items.push_back({other.tile_y(), other.tile_x(), 1, nullptr, &other});
	}
	bool draw_player = true;
#ifdef DEF_CLAUDE_TESTING
	// the server-less perf modes (observer/full/...) have no real character to place in the order
	draw_player = !m_local_test || m_local_player_visible;
#endif
	if (draw_player)
	{
		items.push_back({m_player.tile_y(), m_player.tile_x(), 1, nullptr, &m_player});
	}

	std::ranges::sort(items, [](const draw_item& a, const draw_item& b)
	{
		if (a.tile_y != b.tile_y) return a.tile_y < b.tile_y;
		if (a.tile_x != b.tile_x) return a.tile_x < b.tile_x;
		return a.tie < b.tie;
	});

	for (const draw_item& item : items)
	{
		if (item.object != nullptr)
		{
			const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
			// anchor like the original (tile screen pixel); the sprite's own per-frame pivot is added in draw
			m_objects[cell.sprite].draw(target, cell.frame,
			                            origin_x + item.object->tile_x * tile_pixels - object_anchor_offset,
			                            origin_y + item.object->tile_y * tile_pixels - object_anchor_offset);
		}
		else
		{
			// entity at its own interpolated position so it slides smoothly through the eased camera
			const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
			m_context.entities.draw(*item.entity, m_camera.to_screen_x(center.x),
			                        m_camera.to_screen_y(center.y));
		}
	}
}

bool in_game_screen::tile_walkable(int tile_x, int tile_y) const
{
	return m_map.is_passable(tile_x, tile_y); // shared movement rule (matches the server's validation)
}

game::tile_coord in_game_screen::tile_at_screen(int screen_x, int screen_y) const
{
	// the mouse arrives in 640x480 logical space; the world view is 640*zoom wide and stays 4:3, so
	// scaling the click by the zoom maps it into the world-view space the camera expects. Both share the
	// same 4:3 letterbox, so this is exact at every zoom (a no-op at zoom 1.0).
	const double world_x = m_camera.to_world_x(static_cast<int>(std::lround(screen_x * m_camera_zoom)));
	const double world_y = m_camera.to_world_y(static_cast<int>(std::lround(screen_y * m_camera_zoom)));
	return game::tile_coord{static_cast<int>(std::floor(world_x / tile_pixels)),
	                        static_cast<int>(std::floor(world_y / tile_pixels))};
}

void in_game_screen::face_cursor(int screen_x, int screen_y)
{
	// turn to face the tile under the cursor, but only when it differs from the player's own tile
	const game::tile_coord at = tile_at_screen(screen_x, screen_y);
	if (at.x != m_player.tile_x() || at.y != m_player.tile_y())
	{
		m_player.set_direction(static_cast<std::uint8_t>(
			game::direction_to(m_player.tile_x(), m_player.tile_y(), at.x, at.y)));
	}
}

void in_game_screen::issue_move_to(int tile_x, int tile_y)
{
	if (m_warp_fade != warp_fade::none)
	{
		return; // locked during a teleport fade (covers click-to-move, which calls this directly)
	}
	m_move_goal = game::tile_coord{tile_x, tile_y};
	m_has_move_goal = true;
	const map_passability map(m_map);
	m_path = game::find_path(map, game::tile_coord{m_player.tile_x(), m_player.tile_y()}, m_move_goal);
	m_path_index = 0;
}

void in_game_screen::advance_along_path()
{
	// a step is ready to start once the current slide has finished (or the player is standing)
	const bool slide_done = !m_player.is_moving() || m_player.move_progress() >= 1.0;
	if (m_path_index >= m_path.size())
	{
		// arrived: stop walking once the final slide of a commanded move completes. Gated on an active
		// move goal so this never interferes with other drivers of the player (e.g. the autowalk test).
		if (m_has_move_goal && slide_done && m_player.is_moving())
		{
			m_player.start_action(game::entity_action::stand_peace);
			m_has_move_goal = false;
		}
		return;
	}
	if (!slide_done)
	{
		return;
	}
	// AUTHENTIC right-click stop: the original asks "is the right button down?" at every tile while
	// moving. If it is, halt at this tile boundary (direction is only changed once stopped - see
	// update()); if not, keep walking and never turn mid-move.
	if (m_right_held)
	{
		m_player.start_action(game::entity_action::stand_peace);
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		return;
	}
	// networked: do not predict further ahead than the in-flight window allows
	if (m_networked && m_unconfirmed_moves >= max_in_flight_moves)
	{
		return;
	}

	const game::tile_coord next = m_path[m_path_index];
	if (!tile_walkable(next.x, next.y))
	{
		// proactive re-validate: the next tile is no longer walkable - re-path from here to the goal
		if (m_has_move_goal)
		{
			issue_move_to(m_move_goal.x, m_move_goal.y);
		}
		else
		{
			m_path.clear();
			m_path_index = 0;
		}
		return;
	}

	const int from_x = m_player.tile_x();
	const int from_y = m_player.tile_y();
	const game::direction dir = game::direction_from_delta(next.x - from_x, next.y - from_y);
	// running is decided here, at the tile boundary: hold shift OR the Ctrl+R toggle. Reading it only at
	// step start means a mid-slide change never alters the tile currently in progress.
	const bool running = m_context.shift_down || m_run_toggle;
	m_player.start_move(dir, running); // predict immediately (optimistic)
	++m_path_index;
	if (m_networked)
	{
		send_move_request(from_x, from_y, next.x, next.y, dir, running);
	}

	// stepping onto a teleport tile: this is the last step we may take. The server locks us the instant
	// this step lands and would reject anything further, so truncate the queued path here. The player
	// slides fully onto the tile and comes to rest; the warp (and fade) resolve a slide-length later, with
	// no rejected step or snap-back jitter in between. (Teleport decisions stay server-side; this only
	// keeps the predicted path from running past a tile we already know teleports.)
	if (m_teleport_tiles.contains(pack_tile(next.x, next.y)))
	{
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
	}
}

void in_game_screen::send_move_request(int from_x, int from_y, int to_x, int to_y,
                                       game::direction step_dir, bool running)
{
	hb::shared::net::move_request request;
	request.sequence = m_move_sequence++;
	request.from_x = static_cast<std::int16_t>(from_x);
	request.from_y = static_cast<std::int16_t>(from_y);
	request.to_x = static_cast<std::int16_t>(to_x);
	request.to_y = static_cast<std::int16_t>(to_y);
	request.direction = static_cast<std::uint8_t>(step_dir);
	request.running = running ? 1 : 0;
	m_connection.queue(request.serialize());
	++m_unconfirmed_moves;
}

void in_game_screen::reconcile_reject(int x, int y, std::uint8_t direction)
{
	// the server refused a predicted step: snap to its authoritative tile/facing and stop predicting.
	// Snap (not lerp) so a reject/warp never drags the view across intervening tiles.
	m_player.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
	m_player.set_direction(direction);
	m_player.start_action(game::entity_action::stand_peace);
	m_path.clear();
	m_path_index = 0;
	m_has_move_goal = false;
	m_unconfirmed_moves = 0;
	hb::log::info("move rejected by server - snapped to authoritative tile ({},{})", x, y);
}

#ifdef DEF_CLAUDE_TESTING
void in_game_screen::draw_path_debug(renderer& target)
{
	// the remaining planned steps (light green); the tile the player is sliding into shows darker below
	for (std::size_t i = m_path_index; i < m_path.size(); ++i)
	{
		const int sx = m_camera.origin_x() + m_path[i].x * tile_pixels;
		const int sy = m_camera.origin_y() + m_path[i].y * tile_pixels;
		target.fill_rect(rect{sx, sy, tile_pixels, tile_pixels}, path_planned_color);
	}
	// the tile currently being entered = the player's authoritative (destination) tile while moving
	if (m_player.is_moving())
	{
		const int sx = m_camera.origin_x() + m_player.tile_x() * tile_pixels;
		const int sy = m_camera.origin_y() + m_player.tile_y() * tile_pixels;
		target.fill_rect(rect{sx, sy, tile_pixels, tile_pixels}, path_entering_color);
	}
}

void in_game_screen::draw_tile_grid(renderer& target)
{
	constexpr color grid_color{255, 255, 255, 64};         // faint white lattice on tile seams
	constexpr color player_tile_color{255, 80, 80, 170};   // the exact tile the player stands on

	const int player_x = m_player.tile_x();
	const int player_y = m_player.tile_y();
	// share the camera's transform so the lattice scrolls with the ground during the slide
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();

	// a 1px line on every tile boundary (boundaries sit at origin + k*tiles, normalized into view).
	// Span the full world-view size (which grows with the camera zoom), not the fixed 640x480 base, so
	// the lattice covers the whole zoomed-out view.
	const int view_w = m_camera.view_width();
	const int view_h = m_camera.view_height();
	for (int x = ((origin_x % tile_pixels) + tile_pixels) % tile_pixels; x < view_w; x += tile_pixels)
	{
		target.fill_rect(rect{x, 0, 1, view_h}, grid_color);
	}
	for (int y = ((origin_y % tile_pixels) + tile_pixels) % tile_pixels; y < view_h; y += tile_pixels)
	{
		target.fill_rect(rect{0, y, view_w, 1}, grid_color);
	}

	// outline the player's own tile so character-on-tile alignment is unambiguous
	const int tile_left = origin_x + player_x * tile_pixels;
	const int tile_top = origin_y + player_y * tile_pixels;
	target.fill_rect(rect{tile_left, tile_top, tile_pixels, 1}, player_tile_color);
	target.fill_rect(rect{tile_left, tile_top + tile_pixels - 1, tile_pixels, 1}, player_tile_color);
	target.fill_rect(rect{tile_left, tile_top, 1, tile_pixels}, player_tile_color);
	target.fill_rect(rect{tile_left + tile_pixels - 1, tile_top, 1, tile_pixels}, player_tile_color);
}

void in_game_screen::draw_tile_tints(renderer& target)
{
	const int player_x = m_player.tile_x();
	const int player_y = m_player.tile_y();
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();
	const int radius_squared = m_render_radius_tiles * m_render_radius_tiles;

	// gameobject tiles this frame (a tile is "object" if any streamed object stands on it)
	std::unordered_set<std::uint32_t> object_tiles;
	object_tiles.reserve(m_map_objects.size());
	for (const auto& entry : m_map_objects)
	{
		object_tiles.insert(pack_tile(entry.second.tile_x, entry.second.tile_y));
	}

	// one fill per tile over the same radial bounds + circular clip the ground uses; precedence per tile:
	// teleport (blue) > gameobject (green) > non-walkable (red). Out-of-bounds tiles are skipped (else the
	// non-walkable rule would paint the black void past the map edge).
	for (int tile_y = player_y - m_render_radius_tiles; tile_y <= player_y + m_render_radius_tiles; ++tile_y)
	{
		for (int tile_x = player_x - m_render_radius_tiles; tile_x <= player_x + m_render_radius_tiles; ++tile_x)
		{
			const int offset_x = tile_x - player_x;
			const int offset_y = tile_y - player_y;
			if (offset_x * offset_x + offset_y * offset_y > radius_squared) continue;
			if (!m_map.in_bounds(tile_x, tile_y)) continue;

			const std::uint32_t key = pack_tile(tile_x, tile_y);
			std::optional<color> tint;
			if (m_teleport_tiles.contains(key)) tint = tint_teleport_color;
			else if (object_tiles.contains(key)) tint = tint_object_color;
			else if (!m_map.is_passable(tile_x, tile_y)) tint = tint_blocked_color;
			if (!tint.has_value()) continue;

			target.fill_rect(rect{origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels,
			                      tile_pixels, tile_pixels},
			                 *tint);
		}
	}
}

std::size_t in_game_screen::draw_map_overview(renderer& target)
{
	const int map_pixels_w = m_map.width * tile_pixels;
	const int map_pixels_h = m_map.height * tile_pixels;
	if (map_pixels_w <= 0 || map_pixels_h <= 0)
	{
		return 0;
	}

	// scale the whole map to fit the view, centered
	const float scale = std::min(static_cast<float>(view_width) / static_cast<float>(map_pixels_w),
	                             static_cast<float>(view_height) / static_cast<float>(map_pixels_h));
	// with the render scale applied, a logical coord L lands at device L*scale; choose a logical
	// origin so the scaled map is centered in the view
	const float origin_x = (static_cast<float>(view_width) - map_pixels_w * scale) / 2.0f / scale;
	const float origin_y = (static_cast<float>(view_height) - map_pixels_h * scale) / 2.0f / scale;
	const int base_x = static_cast<int>(origin_x);
	const int base_y = static_cast<int>(origin_y);

	target.set_render_scale(scale, scale);
	std::size_t drawn = 0;
	for (int tile_y = 0; tile_y < m_map.height; ++tile_y)
	{
		for (int tile_x = 0; tile_x < m_map.width; ++tile_x)
		{
			const std::uint16_t id = m_map.tile_id[m_map.index(tile_x, tile_y)];
			if (id == hb::shared::game::tile_registry::none)
			{
				continue;
			}
			m_tiles.draw(target, id, base_x + tile_x * tile_pixels, base_y + tile_y * tile_pixels);
			++drawn;
		}
	}
	target.set_render_scale(1.0f, 1.0f);

	// a marker at the player's place on the overview (drawn at native scale)
	constexpr color marker_color{255, 80, 80, 255};
	const int marker_x =
		static_cast<int>((origin_x + (static_cast<float>(m_player.tile_x()) + 0.5f) * tile_pixels) * scale);
	const int marker_y =
		static_cast<int>((origin_y + (static_cast<float>(m_player.tile_y()) + 0.5f) * tile_pixels) * scale);
	target.fill_rect(rect{marker_x - 2, marker_y - 2, 5, 5}, marker_color);
	return drawn;
}

namespace
{

// refresh the displayed fps stats once per second so the readout is stable instead of jittering
constexpr double perf_refresh_seconds = 1.0;
// rolling window of recent frame times for the average + 1% low (bounds memory; ~14s at 144 fps)
constexpr std::size_t perf_sample_cap = 2048;

// average fps over the window = frame count / total elapsed time
double average_fps(const std::deque<double>& frame_times)
{
	double total = 0.0;
	for (const double seconds : frame_times)
	{
		total += seconds;
	}
	return total > 0.0 ? static_cast<double>(frame_times.size()) / total : 0.0;
}

// 1% low fps = the framerate during the slowest 1% of frames (the mean of those frame times, as
// fps); surfaces hitches the average hides. Sorts a copy - cheap at the once-per-second cadence.
double one_percent_low_fps(std::deque<double> frame_times)
{
	if (frame_times.empty())
	{
		return 0.0;
	}
	std::sort(frame_times.begin(), frame_times.end()); // ascending frame time, slowest last
	const std::size_t worst = std::max<std::size_t>(1, frame_times.size() / 100);
	double total = 0.0;
	for (std::size_t i = frame_times.size() - worst; i < frame_times.size(); ++i)
	{
		total += frame_times[i];
	}
	return total > 0.0 ? static_cast<double>(worst) / total : 0.0;
}

} // namespace

void in_game_screen::draw_perf_overlay(renderer& target)
{
	font& body = m_context.font_regular;
	const double draw_ms = m_smoothed_render_seconds * 1000.0;
	constexpr color text_color{120, 255, 140, 255};
	constexpr color shadow_color{6, 12, 6, 255};
	// fps refreshes once per second; avg + 1% low are computed over the rolling frame-time window
	body.draw_text_shadowed(target,
	                        std::format("fps {:.0f}  avg {:.0f}  1% {:.0f}", m_display_fps,
	                                    m_display_avg_fps, m_display_low_fps),
	                        8, 8, text_color, shadow_color);
	body.draw_text_shadowed(target, std::format("draw {:.2f} ms", draw_ms), 8, 24, text_color, shadow_color);
	body.draw_text_shadowed(target, std::format("tiles {}", m_last_tiles_drawn), 8, 40, text_color,
	                        shadow_color);
}
#endif

rect in_game_screen::minimap_widget_rect() const
{
	return rect{view_width - minimap_size - minimap_margin, minimap_margin, minimap_size, minimap_size};
}

void in_game_screen::leave_to_menu()
{
	m_connection.close();
	m_context.manager.set_screen<main_menu_screen>();
}

void in_game_screen::handle_event(const event& incoming)
{
	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		leave_to_menu();
		return;
	}
	// Ctrl+R latches running on/off without holding shift (the original's run toggle). Like shift, it
	// only takes effect when the next tile step begins - never mid-slide.
	if (incoming.type == event_type::key_down && incoming.key == key_code::r && incoming.ctrl)
	{
		m_run_toggle = !m_run_toggle;
		hb::log::info("run toggle {}", m_run_toggle ? "on" : "off");
		return;
	}
	// 'z' steps the camera zoom OUT by one quarter step (a persisted graphics setting), wrapping back to
	// the close-up view past the maximum. Re-seats the camera viewport + render radii; the next
	// begin_world_layer recreates the world target at the new size.
	if (incoming.type == event_type::key_down && incoming.key == key_code::z)
	{
		float next = m_camera_zoom + camera_zoom_step;
		if (next > max_camera_zoom + camera_zoom_step / 2.0f)
		{
			next = min_camera_zoom; // past 4x-area: wrap around to the close-up view
		}
		apply_camera_zoom(next);
		m_context.graphics.camera_zoom = next;
		m_context.persist_graphics_settings();
		hb::log::info("camera zoom {:.2f}x", next);
		return;
	}
#ifdef DEF_CLAUDE_TESTING
	if (incoming.type == event_type::key_down && incoming.key == key_code::g)
	{
		m_show_grid = !m_show_grid;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::v)
	{
		m_overview = !m_overview;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::p)
	{
		m_show_path = !m_show_path;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::h)
	{
		m_show_tints = !m_show_tints; // teleport/object/non-walkable tile tints
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::c)
	{
		// toggle the free-cam: detach the view at its current spot, or re-attach it to the player
		m_free_cam = !m_free_cam;
		if (m_free_cam)
		{
			m_camera.set_free_position(m_camera.center_x(), m_camera.center_y());
		}
		else
		{
			m_camera.follow(m_player);
		}
	}
	if (m_free_cam && incoming.type == event_type::key_down)
	{
		switch (incoming.key)
		{
		case key_code::left: m_camera.pan_free(-free_cam_pan_pixels, 0.0); break;
		case key_code::right: m_camera.pan_free(free_cam_pan_pixels, 0.0); break;
		case key_code::up: m_camera.pan_free(0.0, -free_cam_pan_pixels); break;
		case key_code::down: m_camera.pan_free(0.0, free_cam_pan_pixels); break;
		default: break;
		}
	}
#endif
	// zoom only when the cursor is over a VISIBLE minimap, so the wheel does not zoom from anywhere - and an
	// interior map with no minimap never captures the wheel (the area stays a normal part of the view).
	if (incoming.type == event_type::mouse_wheel && incoming.wheel != 0 && !m_minimap.is_empty() &&
	    minimap_widget_rect().contains(incoming.x, incoming.y))
	{
		m_minimap.cycle_zoom(incoming.wheel > 0 ? 1 : -1); // wheel up = zoom in (toward zoomed-in)
		return;
	}
	// the + / - keys zoom the minimap too (no cursor position needed); ignored when this map has no minimap
	if (incoming.type == event_type::key_down && incoming.key == key_code::plus && !m_minimap.is_empty())
	{
		m_minimap.cycle_zoom(1);
		return;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::minus && !m_minimap.is_empty())
	{
		m_minimap.cycle_zoom(-1);
		return;
	}

	if (m_phase != phase::entered)
	{
		return;
	}

	// left click sets a walk destination and paths to it; holding re-paths toward the cursor (handled
	// in update). Clicks over a VISIBLE minimap are zoom-only, never a move command; on a map with no
	// minimap that whole corner is just part of the world and clicking it walks there as normal.
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
	    (m_minimap.is_empty() || !minimap_widget_rect().contains(incoming.x, incoming.y)))
	{
		m_mouse_held = true;
		m_repath_timer_seconds = 0.0;
		const game::tile_coord target = tile_at_screen(incoming.x, incoming.y);
		issue_move_to(target.x, target.y);
	}
	if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
	{
		m_mouse_held = false;
	}
	// right button: authentic behaviour. While MOVING it is a stop command (handled per tile in
	// advance_along_path - never a mid-move turn). While STOPPED it turns to face the cursor; holding it
	// keeps facing the cursor (throttled in update). So we only turn here when already standing still.
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::right)
	{
		m_right_held = true;
		m_facing_timer_seconds = 0.0;
		if (!m_player.is_moving())
		{
			face_cursor(incoming.x, incoming.y);
		}
	}
	if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::right)
	{
		m_right_held = false;
	}
}

void in_game_screen::update(double step_seconds)
{
	// the spawned player is a live entity: advance its animation clock so it idles like
	// any other entity. (Movement/input and the camera arrive with the full game loop.)
	m_player.advance(step_seconds);
	// remote entities run the same clock so their slides and animations stay smooth between updates
	for (auto& remote : m_remote_entities)
	{
		remote.second.advance(step_seconds);
	}
	if (m_phase == phase::failed)
	{
		return;
	}

	// teleport fade: drive the transition. At the fade-out midpoint (full black) the map is switched
	// (apply_warp); the fade-in then reveals the new map. Movement is locked while fading (the movement
	// blocks below and issue_move_to gate on m_warp_fade), so the player stays put for the whole teleport.
	if (m_warp_fade == warp_fade::out)
	{
		m_warp_fade_seconds += step_seconds;
		if (m_warp_fade_seconds >= warp_fade_out_seconds)
		{
			apply_warp(m_pending_warp); // swap maps hidden behind full black
			m_warp_fade = warp_fade::in;
			m_warp_fade_seconds = 0.0;
		}
	}
	else if (m_warp_fade == warp_fade::in)
	{
		m_warp_fade_seconds += step_seconds;
		if (m_warp_fade_seconds >= warp_fade_in_seconds)
		{
			m_warp_fade = warp_fade::none;
		}
	}

#ifdef DEF_CLAUDE_TESTING
	// scripted autowalk: when the current step's slide has completed (or the player is at rest), kick
	// off the next one-tile step. Verifies the move-state machine + (from Phase 2) the smooth slide.
	if (m_autowalk && m_phase == phase::entered && m_warp_fade == warp_fade::none)
	{
		const bool step_done = !m_player.is_moving() || m_player.move_progress() >= 1.0;
		if (step_done)
		{
			const game::tile_delta delta = game::direction_delta(m_autowalk_dir);
			const int next_x = m_player.tile_x() + delta.dx;
			const int next_y = m_player.tile_y() + delta.dy;
			if (m_autowalk_remaining > 0 && m_map.in_bounds(next_x, next_y))
			{
				m_player.start_move(m_autowalk_dir, m_context.shift_down || m_run_toggle);
				--m_autowalk_remaining;
				hb::log::info("autowalk step -> tile ({},{})", m_player.tile_x(), m_player.tile_y());
			}
			else
			{
				m_autowalk = false;
				m_player.start_action(game::entity_action::stand_peace);
				hb::log::info("autowalk done at tile ({},{})", m_player.tile_x(), m_player.tile_y());
			}
		}
	}
#endif

	// click-to-move: walk the planned path one tile per step, and while the button is held re-path
	// toward the cursor each interval; right-hold keeps the facing aimed at the cursor (throttled).
	// Skipped entirely while a teleport fade is playing - the player is locked in place.
	if (m_phase == phase::entered && m_warp_fade == warp_fade::none)
	{
		advance_along_path();

		// continuous move while the LEFT button is held - but a held right button (a stop command) wins,
		// so we never re-issue movement while the player is being told to stop/turn.
		if (m_mouse_held && !m_right_held)
		{
			m_repath_timer_seconds += step_seconds;
			if (m_repath_timer_seconds >= repath_interval_seconds)
			{
				m_repath_timer_seconds = 0.0;
				const game::tile_coord cursor = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
				// reuse the current path when the goal tile is unchanged (cheap; the full prefix-splice
				// optimization is deferred - see decisions.md)
				if (!m_has_move_goal || cursor.x != m_move_goal.x || cursor.y != m_move_goal.y)
				{
					issue_move_to(cursor.x, cursor.y);
				}
			}
		}

		// right-hold turns to face the cursor, but ONLY while stopped - a held right button during a walk
		// halts it (advance_along_path) and the turn happens after the player has come to rest.
		if (m_right_held && !m_player.is_moving())
		{
			m_facing_timer_seconds += step_seconds;
			if (m_facing_timer_seconds >= facing_throttle_seconds)
			{
				m_facing_timer_seconds = 0.0;
				face_cursor(m_context.mouse_x, m_context.mouse_y);
			}
		}
	}

	std::vector<hb::shared::net::message> received;
	const bool alive = m_connection.pump(received);
	for (const auto& incoming : received)
	{
		const auto id = hb::shared::net::peek_message_id(incoming);
		if (m_phase == phase::connecting)
		{
			const auto spawn = hb::shared::net::world_enter_response::deserialize(incoming);
			if (!spawn.has_value())
			{
				continue;
			}
			if (spawn->result == hb::shared::net::world_enter_result::ok)
			{
				apply_spawn(*spawn);
			}
			else
			{
				hb::log::warning("world entry denied (result {})", static_cast<int>(spawn->result));
				m_phase = phase::failed;
			}
			continue;
		}
		if (m_phase == phase::entered)
		{
			// reconcile predicted movement against the server's verdict
			if (id == hb::shared::net::message_id::move_confirm)
			{
				if (m_unconfirmed_moves > 0)
				{
					--m_unconfirmed_moves; // the prediction held; retire one in-flight step
				}
			}
			else if (id == hb::shared::net::message_id::move_reject)
			{
				if (const auto reject = hb::shared::net::move_reject::deserialize(incoming))
				{
					reconcile_reject(reject->x, reject->y, reject->direction);
				}
			}
			// remote entities streamed from the server's interest area
			else if (id == hb::shared::net::message_id::entity_appeared)
			{
				if (const auto appeared = hb::shared::net::entity_appeared::deserialize(incoming))
				{
					game::entity& remote = m_remote_entities[appeared->object_id];
					remote.set_id(appeared->object_id);
					remote.look() = appeared->look;
					remote.set_tile(static_cast<std::int16_t>(appeared->x),
					                static_cast<std::int16_t>(appeared->y));
					remote.set_direction(appeared->direction);
					remote.start_action(game::entity_action::stand_peace);
					hb::log::info("remote entity appeared: object {} at ({},{})", appeared->object_id,
					              appeared->x, appeared->y);
				}
			}
			else if (id == hb::shared::net::message_id::entity_moved)
			{
				if (const auto moved = hb::shared::net::entity_moved::deserialize(incoming))
				{
					const auto found = m_remote_entities.find(moved->object_id);
					if (found != m_remote_entities.end())
					{
						found->second.slide_to(static_cast<std::int16_t>(moved->x),
						                        static_cast<std::int16_t>(moved->y),
						                        static_cast<game::direction>(moved->direction),
						                        moved->running != 0);
						hb::log::debug("remote entity moved: object {} -> ({},{})", moved->object_id,
						               moved->x, moved->y);
					}
				}
			}
			else if (id == hb::shared::net::message_id::entity_vanished)
			{
				if (const auto vanished = hb::shared::net::entity_vanished::deserialize(incoming))
				{
					m_remote_entities.erase(vanished->object_id);
					hb::log::info("remote entity vanished: object {}", vanished->object_id);
				}
			}
			else if (id == hb::shared::net::message_id::object_appeared)
			{
				// a static map object entered our interest area (server-streamed); store it for drawing
				if (const auto appeared = hb::shared::net::object_appeared::deserialize(incoming))
				{
					m_map_objects[appeared->object_id] =
						map_object{appeared->display_id, appeared->x, appeared->y};
				}
			}
			else if (id == hb::shared::net::message_id::object_vanished)
			{
				if (const auto vanished = hb::shared::net::object_vanished::deserialize(incoming))
				{
					m_map_objects.erase(vanished->object_id);
				}
			}
			else if (id == hb::shared::net::message_id::world_warp)
			{
				// the server teleported us to another map: play the fade transition (the map switch
				// happens at full black, mid-fade), rather than snapping instantly
				if (const auto warp = hb::shared::net::world_warp::deserialize(incoming))
				{
					begin_warp(*warp);
				}
			}
			else if (id == hb::shared::net::message_id::teleport_tile_appeared)
			{
				// a teleport tile entered our interest area (server-authoritative; we only mark it)
				if (const auto appeared = hb::shared::net::teleport_tile_appeared::deserialize(incoming))
				{
					m_teleport_tiles.insert(pack_tile(appeared->x, appeared->y));
				}
			}
			else if (id == hb::shared::net::message_id::teleport_tile_vanished)
			{
				if (const auto vanished = hb::shared::net::teleport_tile_vanished::deserialize(incoming))
				{
					m_teleport_tiles.erase(pack_tile(vanished->x, vanished->y));
				}
			}
		}
	}
	if (!alive && m_phase == phase::connecting)
	{
		hb::log::warning("world connection dropped before entry");
		m_phase = phase::failed;
	}
}

void in_game_screen::render(renderer& target)
{
#ifdef DEF_CLAUDE_TESTING
	[[maybe_unused]] const auto render_start = std::chrono::steady_clock::now();
#endif
	// real time since the last render, for the camera's framerate-independent eased follow. Clamped so
	// a stall (debugger break, window drag) does not fling the view across the map in one frame.
	const auto render_time = std::chrono::steady_clock::now();
	double frame_seconds = m_has_render_time
	                           ? std::chrono::duration<double>(render_time - m_last_render_time).count()
	                           : 0.0;
	frame_seconds = std::min(frame_seconds, 0.1);
	m_last_render_time = render_time;
	m_has_render_time = true;

	target.clear(m_phase == phase::entered ? world_void_color : background_color);
	font& body = m_context.font_regular;

	if (m_phase == phase::entered)
	{
		[[maybe_unused]] std::size_t tiles_drawn = 0;

#ifdef DEF_CLAUDE_TESTING
		if (m_overview)
		{
			// the whole map zoomed to fit - a perf stress view; the entity and grid are skipped
			tiles_drawn = draw_map_overview(target);
		}
		else
#endif
		{
			// advance the eased follow: it tracks the player's interpolated position (or the free-cam
			// position when detached). extra_seconds samples sub-frame motion; frame_seconds (computed
			// at the top of render) sets the framerate-independent ease rate.
			const double extra_seconds = m_context.interpolation_alpha * simulation_step_seconds;
			m_camera.update(extra_seconds, frame_seconds);

			// Draw the scrolling world into an off-screen layer on the crisp integer grid, then
			// composite it shifted by the camera's sub-pixel remainder: smooth scrolling at ANY refresh
			// rate, crisp at a standstill (the remainder is 0 when the followed player is still). The UI
			// below draws straight to the window - never through this layer, or it would soften.
			target.begin_world_layer(m_camera.view_width(), m_camera.view_height());
			target.clear(world_void_color);

			// layer order: ground tiles -> [object shadows] -> objects + characters.
			if (m_map_ready)
			{
				tiles_drawn = draw_map(target);
			}
#ifdef DEF_CLAUDE_TESTING
			if (m_map_ready && m_show_path)
			{
				draw_path_debug(target); // planned-path overlay sits on the ground, beneath objects
			}
			if (m_map_ready && m_show_tints)
			{
				draw_tile_tints(target); // teleport/object/non-walkable tints, on the ground beneath objects
			}
#endif
			// object SHADOWS would draw here, between the ground and the objects (a future layer -
			// shadow sprites are intentionally not rendered yet). Then objects, the player, and other
			// entities all draw in ONE depth-sorted pass (by tile y, then x) so nearer-the-camera
			// (greater y, then greater x) draws on top - the original's row-major object order.
			draw_world_sorted(target, extra_seconds);
#ifdef DEF_CLAUDE_TESTING
			if (m_map_ready && m_show_grid)
			{
				draw_tile_grid(target);
			}
#endif

			target.end_world_layer(static_cast<float>(m_camera.subpixel_x()),
			                       static_cast<float>(m_camera.subpixel_y()));
		}

#ifdef DEF_CLAUDE_TESTING
		// frame rate = wall time between render() calls (vsync-capped); draw cost = time spent in
		// this render() (the real, uncapped cost of drawing the frame)
		const auto frame_end = std::chrono::steady_clock::now();
		constexpr double smoothing = 0.1; // exponential moving average for the draw-cost readout
		const double render_seconds = std::chrono::duration<double>(frame_end - render_start).count();
		m_smoothed_render_seconds =
			m_smoothed_render_seconds == 0.0
				? render_seconds
				: m_smoothed_render_seconds + smoothing * (render_seconds - m_smoothed_render_seconds);
		// frame_seconds (computed at the top of render) is the frame-to-frame wall time; 0 on the first
		// frame. Feed the rolling window and refresh the displayed average / 1% low / current fps once
		// per second, so the readout stays stable instead of jittering every frame.
		if (frame_seconds > 0.0)
		{
			m_frame_samples.push_back(frame_seconds);
			while (m_frame_samples.size() > perf_sample_cap)
			{
				m_frame_samples.pop_front();
			}
			m_fps_window_seconds += frame_seconds;
			++m_fps_window_frames;
			if (m_fps_window_seconds >= perf_refresh_seconds)
			{
				m_display_fps = static_cast<double>(m_fps_window_frames) / m_fps_window_seconds;
				m_display_avg_fps = average_fps(m_frame_samples);
				m_display_low_fps = one_percent_low_fps(m_frame_samples);
				m_fps_window_seconds = 0.0;
				m_fps_window_frames = 0;
			}
		}
		m_last_tiles_drawn = tiles_drawn;
		draw_perf_overlay(target);
#endif

		body.draw_text_centered(target, lang::get("world.title"), 0, view_width, title_y, title_color);
		const int tile_x = m_player.tile_x();
		const int tile_y = m_player.tile_y();
		const std::string location = std::vformat(std::string(lang::get("world.location")),
		                                          std::make_format_args(m_map_name, tile_x, tile_y));
		body.draw_text_centered(target, location, 0, view_width, location_y, label_color);
#ifdef DEF_CLAUDE_TESTING
		// debug hotkey list, stacked just above the exit hint so the available toggles are visible
		// (hardcoded ASCII like the perf overlay - a dev aid, gated out of release builds)
		constexpr std::string_view hotkey_lines[] = {"ctrl+r  run", "z  camera zoom", "g  tile grid",
		                                              "p  path", "v  map overview", "c  free cam",
		                                              "h  tile tints", "+/-  minimap zoom"};
		constexpr int hotkey_count = 8;
		const int hotkey_step = body.get_line_height();
		for (int i = 0; i < hotkey_count; ++i)
		{
			body.draw_text_shadowed(target, hotkey_lines[i], 12, hint_y - (hotkey_count - i) * hotkey_step,
			                        label_color, label_shadow);
		}
		// dynamic readout above the hotkey list: window resolution + the world view / tile span / zoom,
		// which all change as the 'z' camera zoom steps
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		const int zoom_view_w = m_camera.view_width();
		const int zoom_view_h = m_camera.view_height();
		const int zoom_tiles_w = (zoom_view_w + tile_pixels - 1) / tile_pixels;
		const int zoom_tiles_h = (zoom_view_h + tile_pixels - 1) / tile_pixels;
		body.draw_text_shadowed(target, std::format("res {}x{}  zoom {:.2f}x", out_w, out_h, m_camera_zoom),
		                        12, hint_y - (hotkey_count + 2) * hotkey_step, label_color, label_shadow);
		body.draw_text_shadowed(target,
		                        std::format("view {}x{}  ({}x{} tiles)", zoom_view_w, zoom_view_h,
		                                    zoom_tiles_w, zoom_tiles_h),
		                        12, hint_y - (hotkey_count + 1) * hotkey_step, label_color, label_shadow);
#endif
		body.draw_text_shadowed(target, lang::get("world.exit_hint"), 12, hint_y, label_color,
		                        label_shadow);

		m_minimap.draw(target, minimap_widget_rect(), m_player.tile_x(), m_player.tile_y());

		// teleport fade: a black overlay over EVERYTHING (world, UI, minimap), drawn last. Alpha ramps
		// 0->1 fading out and 1->0 fading in, so the map switch at full black is hidden.
		if (m_warp_fade != warp_fade::none)
		{
			const double progress = (m_warp_fade == warp_fade::out)
			                            ? m_warp_fade_seconds / warp_fade_out_seconds
			                            : 1.0 - m_warp_fade_seconds / warp_fade_in_seconds;
			const auto alpha = static_cast<std::uint8_t>(std::clamp(progress, 0.0, 1.0) * 255.0);
			// the whole window, including any letterbox bars - not just the 640x480 logical view
			target.fill_output(color{0, 0, 0, alpha});
		}
		return;
	}

	const std::string_view status =
		m_phase == phase::failed ? lang::get("world.enter_failed") : lang::get("world.entering");
	body.draw_text_centered(target, status, 0, view_width, status_y, title_color);
}

} // namespace hb::client
