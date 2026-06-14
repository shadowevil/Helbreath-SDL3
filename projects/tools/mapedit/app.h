#pragma once

#include "amd_map.h"
#include "canvas.h"
#include "override.h"
#include "pattern_db.h"
#include "solver.h"
#include "teleports.h"
#include "tile_art.h"

#include "shared/util/claude_testing.h"

#include <SDL3/SDL.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::tools::mapedit
{

// Exactly one tool is active at a time (photoshop-style); ESC returns to select.
enum class editor_tool : std::uint8_t
{
	select,    // V: click/drag placements, default
	eyedrop,   // E: click samples the active terrain family
	brush,     // B: left paints, right erases, sized/shaped stamp
	fill,      // F: click floods contiguous empty space inside the map bounds
	rect_fill, // R: drag a rectangle; empty space inside generates canonically
};

namespace brush_shape
{
	enum type : int
	{
		square,
		circle,
	};
}

// An immutable snapshot of everything the generator needs, handed to the worker
// thread. Map pointers reference canvas-owned data whose addresses are stable for the
// placement's lifetime - the main thread cancels + joins the worker before freeing any
// map, so the pointers never dangle.
struct generation_input
{
	struct placement_ref
	{
		std::string name;
		int tile_x = 0;
		int tile_y = 0;
		const amd_map* map = nullptr; // owner token + tile data, never mutated
	};
	struct fill_op
	{
		std::uint16_t floor_id = 0;
		int block_x = 0;
		int block_y = 0;
		std::uint32_t seed = 0;
	};
	struct rect_op
	{
		tile_rect rect;
		std::uint32_t seed = 0;
	};

	const pattern_db* patterns = nullptr;
	std::vector<placement_ref> placements;
	std::unordered_map<std::uint64_t, std::uint32_t> brush_blocks;
	std::vector<fill_op> fills;
	std::vector<rect_op> rects;
	int seam_margin = 16;
	std::uint32_t seam_salt = 0;
	bool manual_bounds = false;
	tile_rect bounds;
};

// Worker entry point (app.cpp, free function): solves the snapshot into textureless
// regions, polling cancel at band/row granularity. Pure - touches no app state or SDL.
void run_generation(const generation_input& input, override_store& out, const cancel_token& cancel);

// Composition root and main loop of the editor: SDL window + renderer + ImGui shell,
// input routing to the canvas, the UI panels (ui.cpp) and session persistence.
class app
{
public:
	explicit app(const std::vector<std::string>& arguments);
	~app();

	app(const app&) = delete;
	app& operator=(const app&) = delete;

	int run();

private:
	// shell (app.cpp)
	void initialize();
	void shutdown();
	void process_event(const SDL_Event& event);
	void render_frame();
	void draw_teleport_links(int viewport_width, int viewport_height);

	// panels (ui.cpp) - a fixed photoshop-style dock computed from the window size
	void draw_ui();
	void draw_menu_bar();
	void draw_tool_column(float x, float y, float w, float h);
	void draw_tool_options(float x, float y, float w, float h);
	void draw_right_panel(float x, float y, float w, float h);
	void draw_maps_tab();
	void draw_layout_tab();
	void draw_view_tab();
	void draw_status_bar(float height);
	void draw_teleport_tooltip();

	// actions
	void add_map_to_canvas(const amd_entry& entry, int tile_x, int tile_y);
	void focus_placement(const placement& placed);
	void save_session();
	void load_session();

	// override derivation (rest-triggered, run on a worker thread; decisions.md
	// "override layer"). The main thread snapshots the inputs, the worker solves into
	// a textureless result, the main thread builds textures and swaps it in.
	void mark_layout_changed();
	void pump_generation();           // start / apply / cancel, called each frame
	void start_generation();
	void apply_generation();
	void finish_pending_generation(); // cancel + join, before any map is freed
	generation_input snapshot_input() const;

	// brush: the manual layer, drawn above seams and fill, persisted in sessions
	// (authored content - the one override kind that cannot be re-derived)
	void paint_block(int block_x, int block_y, bool erase);
	void paint_at_screen(float screen_x, float screen_y, bool erase,
	                     int viewport_width, int viewport_height);
	bool stamp_covers(int offset_x, int offset_y) const; // brush shape membership
	void draw_brush(int viewport_width, int viewport_height);
	void draw_tool_overlays(int viewport_width, int viewport_height); // outline/marquee/bounds
	void screen_to_block(float screen_x, float screen_y, int viewport_width, int viewport_height,
	                     int& block_x, int& block_y) const;
	void apply_fill_at(int block_x, int block_y);
	void apply_rect_operation(int left, int top, int right, int bottom);
	std::optional<std::pair<pattern_db::tile_key, bool>> brush_tile_at(int world_x, int world_y) const;
	std::optional<pattern_db::tile_key> world_tile_key_at(int world_x, int world_y) const;
	std::uint32_t world_block_at(int block_x, int block_y) const;

	// teleport curation: removed links are session state, not edits to the originals
	static std::string teleport_key(const teleport_link& link);
	bool is_teleport_removed(const teleport_link& link) const;
	void remove_hovered_teleports();

	std::filesystem::path find_repo_root() const;
	static std::uint32_t hash_text(std::string_view text);

	SDL_Window* m_window = nullptr;
	SDL_Renderer* m_renderer = nullptr;
	bool m_running = true;
	bool m_frame_all_pending = false; // deferred: needs a live viewport size

	std::filesystem::path m_mapdata_directory;
	std::filesystem::path m_sprites_directory;
	std::filesystem::path m_session_path;

	std::unique_ptr<tile_art> m_art;
	std::unique_ptr<canvas> m_canvas;
	std::vector<amd_entry> m_map_entries;
	teleport_data m_teleports;
	std::unordered_set<std::string> m_removed_teleports; // session-persisted link keys

	pattern_db m_patterns;
	std::thread m_mine_thread;
	override_store m_overrides;

	static constexpr std::uint32_t brush_seed = 0x51ed270bu;
	static constexpr std::uint64_t no_painted_block = ~0ull;
	static constexpr int min_brush_size = 1;  // stamp radius, in blocks
	static constexpr int max_brush_size = 8;
	editor_tool m_tool = editor_tool::select;
	int m_brush_size = min_brush_size;
	int m_brush_shape = brush_shape::square;
	bool m_painting = false;
	bool m_erasing = false;
	std::unordered_map<std::uint64_t, std::uint32_t> m_brush_blocks; // packed coord -> block
	std::mt19937 m_brush_rng{brush_seed};
	std::uint64_t m_last_painted = no_painted_block;

	// authored fill operations, re-derived on every recompute
	struct fill_operation
	{
		std::uint16_t floor_id = 0;
		int block_x = 0;
		int block_y = 0;
		std::uint32_t seed = 0;
	};
	struct rect_operation
	{
		tile_rect rect;
		std::uint32_t seed = 0;
	};
	std::vector<fill_operation> m_fill_operations;
	std::vector<rect_operation> m_rect_operations;

	// async generation: the worker reads m_gen_input and writes m_gen_result; the
	// main thread only touches them while the worker is joined.
	std::thread m_gen_thread;
	generation_input m_gen_input;
	override_store m_gen_result;
	cancel_token m_gen_cancel{false};
	bool m_gen_running = false;
	std::atomic<bool> m_gen_done{false};
	std::uint64_t m_layout_generation = 0; // bumped on every change
	std::uint64_t m_gen_active_generation = 0;
	bool m_force_sync_generation = false; // autotest: solve inline for deterministic shots

	// map bounds: auto (placement bounding box) or manually pinned; the canvas
	// itself stays unbounded - bounds only scope fills and the eventual export
	bool m_manual_bounds = false;
	tile_rect m_bounds;
	std::optional<tile_rect> effective_bounds() const;

	// rect-fill marquee (world tiles, anchored while dragging)
	bool m_marquee_active = false;
	int m_marquee_anchor_x = 0;
	int m_marquee_anchor_y = 0;
	int m_marquee_end_x = 0;
	int m_marquee_end_y = 0;
	bool m_layout_dirty = false;
	std::uint64_t m_layout_change_ticks = 0;
	std::uint32_t m_seam_salt = 0;  // re-roll: changes every seam seed at once
	std::uint16_t m_fill_floor_id = 0; // the active terrain family (eyedropped)
	int m_seam_margin = default_seam_margin_tiles; // how deep merge content eats into maps

	static constexpr int default_seam_margin_tiles = 16;
	static constexpr int min_seam_margin_tiles = 4;
	static constexpr int max_seam_margin_tiles = 40;

	view_options m_view;
	placement* m_selected = nullptr;
	hover_info m_hover;
	std::string m_session_message; // last save/load result shown in the UI

	bool m_panning = false;
	bool m_dragging = false;
	int m_drag_grab_x = 0; // cursor-to-placement grab offset, in tiles
	int m_drag_grab_y = 0;

#ifdef DEF_CLAUDE_TESTING
	std::string m_autotest_maps;                // comma-separated names to load at startup
	std::string m_autotest_place;               // "name:x,y;name:x,y" exact placements
	std::string m_autotest_view;                // "tileX,tileY,zoom" camera override
	std::string m_autotest_cursor;              // "x,y" screen position warp (tooltips)
	std::string m_autotest_paint;               // "id:bx,by:count" brush stroke
	std::string m_autotest_fill;                // "id:bx,by" flood fill click
	std::string m_autotest_rect;                // "x,y,w,h" rect-fill operation
	std::string m_autotest_bounds;              // "x,y,w,h" manual map bounds
	bool m_autotest_async = false;              // exercise the worker thread (no sync)
	bool m_async_started = false;               // a generation has been dispatched
	std::string m_autotest_tool;                // tool name to activate
	int m_autotest_frames = 0;                  // > 0: render N frames, then exit
	std::filesystem::path m_autotest_screenshot;
	int m_frames_rendered = 0;
#endif
};

} // namespace hb::tools::mapedit
