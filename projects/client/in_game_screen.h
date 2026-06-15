#pragma once

#include "camera.h"
#include "graphics_settings.h"
#include "minimap.h"
#include "screen.h"
#include "tile_atlas.h"
#include "world_connection.h"

#include "shared/game/map_file.h"
#include "shared/game/pathfinding.h"
#include "shared/game/player.h"
#include "shared/util/claude_testing.h"

#include <vector>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace hb::client
{

// A static map object placement: a stable display_id (into objects.pak / the object registry) at a
// tile. Server-owned - the client only ever receives these through the object_appeared stream; it
// never loads placements from files.
struct map_object
{
	std::uint16_t display_id = 0;
	int tile_x = 0;
	int tile_y = 0;
};

// The minimal in-world screen. It opens a persistent connection to the world server,
// claims the single-use enter-game ticket (world_enter), and renders the spawned character
// standing at its spawn tile with a small map/position label. The character is a real
// shared entity drawn through entity_renderer (the same compositor the game uses on the
// map), NOT a UI doll - so nothing here is throwaway. Full map-tile rendering, movement,
// other entities, and the camera are later slices; this proves the hand-off lands a real
// player in the world.
class in_game_screen final : public screen
{
public:
	in_game_screen(screen_context& context, std::string world_host, std::uint16_t world_port,
	               std::string ticket, std::string character);

#ifdef DEF_CLAUDE_TESTING
	// Server-less client-side entry for rendering / perf tests: drops straight into <map_name> with no
	// world connection, at (spawn_x, spawn_y) or the map center when either is < 0. mode: "observer" =
	// debug whole-map overview (every tile), "full" / "2x2" / "1chunk" = that minimap zoom mode,
	// "" = the default (2x2).
	struct local_test
	{
		std::string map_name;
		std::string mode;
		int spawn_x = -1;
		int spawn_y = -1;
	};
	in_game_screen(screen_context& context, local_test test);
#endif

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	enum class phase : std::uint8_t
	{
		connecting,
		entered,
		failed,
	};

	void apply_spawn(const hb::shared::net::world_enter_response& spawn);
	// The server teleported the player to another map: snap the player to the destination, drop all
	// old-map world state (remote entities, objects, teleport tiles, predicted movement), and load the
	// new map. Mirrors the entry reset in apply_spawn; the player's object id is unchanged.
	void apply_warp(const hb::shared::net::world_warp& warp);
	// A warp arrived: start the teleport fade (fade to black, switch maps at full black via apply_warp,
	// fade back in - all within ~0.5s, input locked throughout). Drives m_warp_fade; the actual map
	// switch runs at the fade-out midpoint so the swap is hidden behind black.
	void begin_warp(const hb::shared::net::world_warp& warp);
	void load_world_map();
	// Draws the ground tiles in a radial step outward from the player. The radius is the RENDER
	// margin, not a visible edge: it reaches past the viewport so multi-tile objects and smooth
	// scrolling are covered and the player never sees where the drawn area ends. Returns the
	// number of tiles actually drawn (for the debug perf overlay).
	std::size_t draw_map(renderer& target);
	// Loads objects.pak (the object ART) once. Object PLACEMENTS are server-owned: m_map_objects is
	// filled purely from the object_appeared stream, never from any client-side file.
	void load_map_objects();
	// Draws the world content in ONE depth-sorted pass: every object within the render radius plus the
	// player and the other streamed entities, all ordered by anchor tile (y first, then x) so the
	// nearest-the-camera draws on top (the original's row-major object order). Entities are interleaved
	// with objects by tile position - a character below a tree overdraws it, above it is overdrawn.
	void draw_world_sorted(renderer& target, double extra_seconds);
	void leave_to_menu();

	// --- click-to-move (Phase 4) ---
	// In-bounds AND not blocked AND not water - the walkability rule the client pathfinder uses (our
	// deviation: the 1999 model let water pass). Out-of-bounds reports not walkable.
	[[nodiscard]] bool tile_walkable(int tile_x, int tile_y) const;
	// Tile under a screen point, via the camera transform (for click-to-move and hover).
	[[nodiscard]] hb::shared::game::tile_coord tile_at_screen(int screen_x, int screen_y) const;
	// Turn the player to face the tile under a screen point (shared by the right-click and right-hold
	// facing paths); a no-op when the cursor is over the player's own tile.
	void face_cursor(int screen_x, int screen_y);
	// Pathfind from the player's current tile to (tile_x, tile_y) and adopt the result; the player then
	// walks it one tile per step. Clears the path when no step is possible.
	void issue_move_to(int tile_x, int tile_y);
	// When the current step's slide completes, start the next step of the planned path (re-pathing if
	// the next tile became unwalkable). Idles when the path is exhausted.
	void advance_along_path();

	// Apply a linear camera zoom factor (quarter steps in [min,max]): re-seat the camera viewport to a
	// 640*zoom x 480*zoom world view (4:3, the original anchor scaled by zoom so the player tile stays
	// centered) and scale the render radii. The transform stays 1:1 so tiles render at native 32px (no
	// seams); only the world-view size - and thus the composite's magnify-to-window - changes. Partial
	// edge tiles are fine. Called from both ctors and the 'z' zoom-step key.
	void apply_camera_zoom(float zoom);

#ifdef DEF_CLAUDE_TESTING
	// Debug verification aid: a tile-boundary lattice plus an outline of the tile the player
	// stands on, so seamless ground can be checked for alignment. Toggled with the 'g' key.
	void draw_tile_grid(renderer& target);
	// Debug perf view: draws the WHOLE map scaled to fit the window (every tile - the worst case),
	// with a marker at the player, so the cost of drawing the whole map shows in the overlay.
	// Toggled with the 'v' key. Returns the number of tiles drawn.
	std::size_t draw_map_overview(renderer& target);
	// Top-left readout: frame rate (vsync-capped), the time spent drawing the frame (the real,
	// uncapped cost), and how many tiles were drawn.
	void draw_perf_overlay(renderer& target);
	// Debug path overlay: the planned path tiles (light green) and the tile the player is sliding into
	// (darker green). Toggled with the 'p' key. (Requested/confirmed colors arrive with networking.)
	void draw_path_debug(renderer& target);
	// Debug tile tints: teleport tiles light blue, gameobject tiles light green, non-walkable tiles
	// light red (low alpha, drawn on the ground beneath objects). Toggled with the 'h' key.
	void draw_tile_tints(renderer& target);

	bool m_show_grid = true;
	bool m_show_path = true;
	bool m_show_tints = true;
	bool m_overview = false;
	bool m_local_test = false; // server-less perf-test entry: no real character, skip the entity draw
	bool m_local_player_visible = false; // server-less modes that DO have a real character to draw
	// scripted autowalk: steps the player in a fixed direction to verify movement state + the slide
	bool m_autowalk = false;
	hb::shared::game::direction m_autowalk_dir = hb::shared::game::direction::east;
	int m_autowalk_remaining = 0;
	// debug free-cam: detach the camera from the player ('c') and pan it with the arrow keys
	bool m_free_cam = false;
	// test hook (HB_AUTOMOVE env var): after a networked spawn, auto-path a short walk so the move
	// protocol can be exercised end-to-end against the real server without a human at the mouse
	bool m_auto_move_on_enter = false;
	double m_smoothed_render_seconds = 0.0; // exponential average of per-frame draw cost ("draw X ms")
	std::size_t m_last_tiles_drawn = 0;
	// frame-rate stats for the perf overlay: a rolling window of recent frame times yields the average
	// and the 1% low; the displayed values refresh once per second so the readout stays stable.
	std::deque<double> m_frame_samples;
	double m_fps_window_seconds = 0.0; // real time accumulated since the last display refresh
	int m_fps_window_frames = 0;       // frames since the last display refresh
	double m_display_fps = 0.0;        // frames over the last refresh second
	double m_display_avg_fps = 0.0;    // mean fps across the rolling window
	double m_display_low_fps = 0.0;    // 1% low fps (mean framerate of the slowest 1% of frames)
#endif

	world_connection m_connection;
	std::string m_character;
	phase m_phase = phase::connecting;

	// camera zoom (a persisted graphics setting): the linear zoom factor scales the world view + render
	// radii. apply_camera_zoom (both ctors + the 'z' key) sets all three; radii start 0 until then.
	float m_camera_zoom = min_camera_zoom;
	int m_render_radius_tiles = 0;        // ground render radius in tiles (ceil(base * zoom))
	int m_object_render_radius_tiles = 0; // object render radius in tiles (ceil(base * zoom))

	// teleport fade transition. 'none' = not transitioning; 'out' = fading to black (the map switch runs
	// at the fade-out midpoint); 'in' = fading back in on the new map. Movement is locked while != none.
	enum class warp_fade : std::uint8_t { none, out, in };
	warp_fade m_warp_fade = warp_fade::none;
	double m_warp_fade_seconds = 0.0;
	hb::shared::net::world_warp m_pending_warp{}; // the warp applied at the fade-out midpoint

	hb::shared::game::player m_player;
	std::string m_map_name;

	hb::shared::game::map_data m_map;
	tile_atlas m_tiles;
	bool m_map_ready = false;

	// static map objects: the runtime art (objects.pak, loaded once). Placements arrive only from the
	// server stream. Drawn through the camera with each object's pivot + alpha, depth-split by the player.
	sprite_collection m_objects{"objects"};
	// this map's objects, keyed by the server's object instance id (filled by object_appeared, dropped by
	// object_vanished). Empty until the server streams objects into the player's interest area.
	std::unordered_map<std::uint32_t, map_object> m_map_objects;
	// this map's teleport tiles as packed (x<<16|y) keys, streamed server-authoritatively
	// (teleport_tile_appeared/vanished). Server-owned: the client only renders them (the debug tint).
	// Cleared on warp; the teleport DECISION is entirely server-side.
	std::unordered_set<std::uint32_t> m_teleport_tiles;

	// click-to-move: the remaining planned steps (excludes the tile the player is on), the index of the
	// next one to step into, and the standing destination (kept so a held mouse can re-path toward the
	// cursor). m_mouse_held drives that ~1s re-path; the facing timer throttles right-click turning.
	std::vector<hb::shared::game::tile_coord> m_path;
	std::size_t m_path_index = 0;
	hb::shared::game::tile_coord m_move_goal{};
	bool m_has_move_goal = false;
	bool m_mouse_held = false;
	bool m_right_held = false;
	// running: effective run = holding shift (m_context.shift_down) OR this latched toggle (Ctrl+R). It
	// is read only when a step STARTS (at a tile boundary), so it never flips a tile mid-slide.
	bool m_run_toggle = false;
	double m_repath_timer_seconds = 0.0;
	double m_facing_timer_seconds = 0.0;

	// server-authoritative movement (only when connected to a world server; the local test moves with
	// pure prediction). Each predicted step is reported with a sequence number; the server confirms or
	// rejects. m_unconfirmed_moves caps how far prediction may run ahead of the server (the in-flight
	// window) so a stalled server cannot let the client desync arbitrarily far.
	bool m_networked = false;
	std::uint16_t m_move_sequence = 0;
	int m_unconfirmed_moves = 0;

	// other entities the server streams into our interest area, keyed by server object id. Each is a
	// plain shared entity advanced by the same move-state machine as the player, so remote characters
	// slide between tiles exactly as smoothly. The server decides membership (interest-locked).
	std::unordered_map<std::uint32_t, hb::shared::game::entity> m_remote_entities;
	// Reports a predicted one-tile step to the server and counts it as in-flight.
	void send_move_request(int from_x, int from_y, int to_x, int to_y,
	                       hb::shared::game::direction step_dir, bool running);
	// Snaps to the server's authoritative tile/facing after a rejected step and stops the predicted move.
	void reconcile_reject(int x, int y, std::uint8_t direction);

	// The single viewer: owns the world<->screen transform and the eased follow. It tracks the player
	// by default; the debug free-cam detaches it (see m_free_cam).
	camera m_camera;

	// Real time of the previous render(), so the camera's eased follow is framerate-independent.
	bool m_has_render_time = false;
	std::chrono::steady_clock::time_point m_last_render_time{};

	// The minimap's on-screen rectangle (shared by the renderer and the wheel-zoom hit test).
	[[nodiscard]] rect minimap_widget_rect() const;
	minimap m_minimap;
};

} // namespace hb::client
