#pragma once

#include "camera.h"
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
#include <string>
#include <unordered_map>

namespace hb::client
{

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
	void load_world_map();
	// Draws the ground tiles in a radial step outward from the player. The radius is the RENDER
	// margin, not a visible edge: it reaches past the viewport so multi-tile objects and smooth
	// scrolling are covered and the player never sees where the drawn area ends. Returns the
	// number of tiles actually drawn (for the debug perf overlay).
	std::size_t draw_map(renderer& target);
	void leave_to_menu();

	// --- click-to-move (Phase 4) ---
	// In-bounds AND not blocked AND not water - the walkability rule the client pathfinder uses (our
	// deviation: the 1999 model let water pass). Out-of-bounds reports not walkable.
	[[nodiscard]] bool tile_walkable(int tile_x, int tile_y) const;
	// Tile under a screen point, via the camera transform (for click-to-move and hover).
	[[nodiscard]] hb::shared::game::tile_coord tile_at_screen(int screen_x, int screen_y) const;
	// Pathfind from the player's current tile to (tile_x, tile_y) and adopt the result; the player then
	// walks it one tile per step. Clears the path when no step is possible.
	void issue_move_to(int tile_x, int tile_y);
	// When the current step's slide completes, start the next step of the planned path (re-pathing if
	// the next tile became unwalkable). Idles when the path is exhausted.
	void advance_along_path();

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

	bool m_show_grid = true;
	bool m_show_path = true;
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
	double m_smoothed_frame_seconds = 0.0;
	double m_smoothed_render_seconds = 0.0;
	std::size_t m_last_tiles_drawn = 0;
#endif

	world_connection m_connection;
	std::string m_character;
	phase m_phase = phase::connecting;

	hb::shared::game::player m_player;
	std::string m_map_name;

	hb::shared::game::map_data m_map;
	tile_atlas m_tiles;
	bool m_map_ready = false;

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
