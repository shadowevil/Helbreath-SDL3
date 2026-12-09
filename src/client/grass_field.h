#pragma once

#include "grass_bake.h"
#include "grass_gpu.h"
#include "grass_tiles.h"
#include "renderer.h"
#include "worker_pool.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::shared::game
{
	struct map_data;
}

namespace hb::client
{
	// The grass blades (HB-0742, HB-0745): blade roots baked per 8x8-tile chunk on a worker from the baked grass
	// table and held on the GPU, swayed, pressed and laid out there each frame (grass_compute.hlsl), and drawn after
	// the sprites by the grass shader, which colours each blade from the ground and hides it behind nearer art through
	// the depth stamp. A chunk not baked yet grows nothing. The ground tint (mound shade) draws under every sprite,
	// straight after the ground. This side builds the frame's runs (the view's tiles in painter order) and presses.
	class grass_field
	{
	public:
		// The player's Graphics settings: both shares 0..1. Height 0 is the floor, never off.
		struct options
		{
			float density = 1.0f;
			float height = 1.0f;
		};

#ifdef DEF_CLAUDE_TESTING
		// What the last prepare did, for the bridge's frame read-out.
		struct frame_stats
		{
			std::size_t blades = 0;   // blades in this frame's runs (before the LOD and blocked-root cull)
			std::size_t runs = 0;     // view tiles with blades
			std::size_t chunks = 0;   // baked chunks under the view
			std::size_t cached = 0;   // chunks held
			std::size_t pending = 0;  // bakes queued or running
			std::size_t uploads = 0;  // chunks sent to the GPU this frame
			double prepare_ms = 0.0;  // building the runs and presses, main thread
			std::size_t pressing_tiles = 0; // map tiles pressing this frame (objects with a displace weight)
			std::size_t press_pages = 0;    // HB-0884: press map pages in use (tiles something may press)
			std::size_t press_jobs = 0;     // ... and those made again this frame
		};
#endif

		// Takes the map's grass from the table; no table, no grass.
		void reset(const hb::shared::game::map_data& map, std::string_view map_name, const grass_tiles& table);
		// Drops every chunk and the map (a map change, or the setting turned off).
		void clear();
		[[nodiscard]] bool is_loaded() const { return m_loaded; }

		// New settings never rebake (user, 2026-10-24): the chunks hold every tuft at full height, and the GPU scales the
		// heights and hides the tufts past the density each frame, so the same blades stay and only shorten or thin.
		// The drawn values ease to the chosen ones over options_ease_seconds.
		void set_options(const options& chosen);
		// The zoomed-out view's LOD: the share of tufts drawn, 0..1 (1 at the normal zoom).
		void set_keep_share(float share) { m_keep_share = share; }
		[[nodiscard]] float keep_share() const { return m_keep_share; }
		// Whether the map tile under world pixel (x, y) grows grass.
		[[nodiscard]] bool grows_at(double world_x, double world_y) const;
		// HB-0905: the snow the blades are buried under. A change rebakes every chunk under a new look version, the old
		// ones drawing until each rebake lands (the caller steps the level, so a slow change rebakes rarely).
		void set_snow(const snow_core::burial& snow);
		// HB-0905: the light-snow frost, 0..1: every blade pixel leans this far toward the snow colour
		void set_frost(float frost) { m_frost = frost; }
		// HB-0905: a held chunk's snow hold (grass_bake::bake_output::snow_hold), and the serial it
		// landed with (a new serial = new holds, so the snow re-bakes); hold nullptr when the chunk has none yet
		struct snow_hold_view
		{
			const std::vector<float>* hold = nullptr;
			std::uint64_t serial = 0;
		};
		[[nodiscard]] snow_hold_view snow_hold_of(int chunk_x, int chunk_y) const;

		// What stands in the grass this frame, fed before prepare (begin_standing clears the last frame's). A blocked
		// tile grows no blade roots (sim.js: a footprint, else the anchor); a pressed tile and an entity's shape bend
		// the blades near them. A tile presses at `weight` (0..1, the object's displace weight; the strongest wins).
		void begin_standing();
		void block_tile(int tile_x, int tile_y);
		// HB-0808: whether a tile is blocked this frame (off the map counts as open), and marking a blocked tile as an
		// object's front row, which keeps the roots in its bottom grass_bake::intrusion_depth_px
		[[nodiscard]] bool blocks_roots(int tile_x, int tile_y) const;
		void open_front_row(int tile_x, int tile_y);
		void press_tile(int tile_x, int tile_y, double weight);
		void press_at(const grass_bake::presser& entity);
		// HB-0884: grass_presses::shapes_version, so the press map's shapes placed on the GPU are never taken for others
		void set_press_shapes_version(std::uint64_t version) { m_press_shapes_version = version; }

		// Uploads finished chunks, queues the bakes the view needs and builds this frame's runs. `origin` is where world
		// (0,0) lands in the world layer. True when grass is under the view.
		[[nodiscard]] bool prepare(renderer& target, int origin_x, int origin_y, double frame_seconds);
		// Copies the ground for the blades' colour, then lays the ground tint; straight after the ground is drawn.
		void draw_ground(renderer& target);
		// The blades, after the sprites: needs this frame's depth stamp (`view_tile_y`, `depth_bias` its encoding;
		// `bubble_row` the local player's row in it, HB-0743).
		void draw_blades(renderer& target, int view_tile_y, int depth_bias, float bubble_row, grass_quality quality);

#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] const frame_stats& stats() const { return m_stats; }
		// HB-0812's Debug A/B: off bakes with the variation zeroed (the look without it) and rebakes every chunk
		void set_variation(bool on);
		// HB-0823: the Debug grass look menu's look, kept across maps in place of the table's. The frame-only parts
		// (wind, tip and base shading, the High blade, the object reach) show at once; with `rebake` the chunks bake
		// again under it, the old ones drawing until each new one lands, at most one new look per
		// look_rebake_interval_seconds while a slider drags. True when the field must be reset (cleared) instead: the
		// look turned every pass off, or the first one back on.
		[[nodiscard]] bool apply_look(const grass_tiles::look_set& chosen, bool rebake);
		// chunks queued or baking, any look
		[[nodiscard]] std::size_t pending_bakes() const { return m_pending.size(); }
		// the view's and ring's chunks still showing an earlier edited look, their rebake on its way (the menu's
		// "regrowing" read-out; ordinary streaming never counts)
		[[nodiscard]] std::size_t stale_chunks() const { return m_stale_chunks; }
		[[nodiscard]] std::uint64_t look_version() const { return m_look_version.load(); }
		// HB-0818: the wind clock held at `seconds` (the bridge's light clock pin), with no new presses, so two
		// captures match pixel for pixel; nullopt runs it again from there
		void pin_clock(std::optional<double> seconds) { m_clock_pin = seconds; }
		// HB-0884's press map overlay: the map tiles holding a page, each one's page, the map's width in tiles and
		// where world (0, 0) draws this frame
		[[nodiscard]] std::span<const std::size_t> paged_tiles() const { return m_paged_tiles; }
		[[nodiscard]] std::uint32_t page_of(std::size_t tile) const { return m_tile_page[tile] - 1; }
		[[nodiscard]] int map_width() const { return m_width; }
		[[nodiscard]] int origin_x() const { return m_origin_x; }
		[[nodiscard]] int origin_y() const { return m_origin_y; }
#endif

	private:
		static constexpr int chunk_tiles = grass_bake::chunk_tiles;
		static constexpr int chunk_px = grass_bake::chunk_px;
		static constexpr int tile_px = grass_bake::tile_px;
		// 96 chunks kept besides the ones in use: the view and its prefetch ring are never evicted, however many (each
		// holds its blades and a 256 KB tint)
		static constexpr std::size_t chunk_cache_limit = 96;
		// a settings change glides over this long rather than snapping (user, 2026-10-24: "so it doesn't look jarring")
		static constexpr double options_ease_seconds = 0.2;
		// a 256 KB tint upload each, so a burst never lands in one frame; 4, not 2 (HB-0822: finished bakes waiting for
		// a slot were 60-65% of a view's fill time, for about +1.2 ms on the worst Release frame, estimated)
		static constexpr int uploads_per_frame = 4;
		// the prefetch ring's chunks sent to the GPU per frame (the view's own always go at once)
		static constexpr std::size_t ring_gpu_uploads_per_frame = 2;
		// requests waiting or baking: the view and its ring at the widest zoom with room over. A waiting one holds only
		// its tile window, and the workers take the nearest still wanted first (HB-0822), so a big queue never delays
		// the view
		static constexpr std::size_t bakes_in_flight = 64;
		static constexpr int reach_side_px = grass_bake::reach_side_px;
		static constexpr int reach_up_px = grass_bake::reach_up_px;
		static constexpr int reach_down_px = grass_bake::reach_down_px;
		// a root spills at most a tuft radius out of its tile, so the flags the GPU reads reach one tile past the runs
		static constexpr int flag_margin_tiles = 1;
		// HB-0884: the press map starts at 64 pages (1 MB on the GPU), doubling as a crowd needs; a body's anchor is a
		// float on the GPU, so its tiles take a px of slack each side
		static constexpr std::uint32_t initial_press_pages = 64;
		static constexpr std::uint32_t press_page_growth = 2;
		static constexpr int body_press_slack_px = 1;
		// the placed shapes' cells kept at most (8 MB): past it they are placed again from this frame's bodies only
		static constexpr std::size_t max_placed_shape_cells = std::size_t{1} << 20;
		// scan_runs' "no chunk looked up yet": never a real key
		static constexpr int no_chunk_key = -1;

		// HB-0823: a slider dragging asks for a new look every frame; the bakes take one this often at most, so a running
		// bake (about 70 ms in Debug) mostly finishes rather than being thrown away
		static constexpr double look_rebake_interval_seconds = 0.15;

		struct cached_chunk
		{
			std::vector<grass_gpu_blade> blades;
			std::array<std::uint32_t, grass_bake::chunk_cells + 1> cell_start{};
			std::unique_ptr<texture> tint;
			std::vector<float> snow_hold;   // HB-0905: empty = none baked
			std::uint64_t hold_serial = 0;  // HB-0905: m_hold_serial when it landed
			std::uint64_t last_used = 0;
			std::uint64_t look_version = 0; // the look it was baked under; an older one draws until its rebake lands
			// the key the GPU holds its blades under: the chunk key until a look is edited, then a fresh one per bake,
			// since the GPU never replaces a chunk it already holds (a stale key ages out of its pool)
			int gpu_key = 0;
		};

		struct finished_bake
		{
			int key = 0;
			std::uint64_t generation = 0;
			std::uint64_t look_version = 0;
			bool failed = false;
			bool skipped = false; // no longer wanted when a worker came to it: never baked, asked again if needed
			std::vector<grass_gpu_blade> blades;
			std::array<std::uint32_t, grass_bake::chunk_cells + 1> cell_start{};
			std::vector<std::uint8_t> tint;
			std::vector<float> snow_hold;
			double milliseconds = 0.0;
#ifdef DEF_CLAUDE_TESTING
			double waited_ms = 0.0; // HB-0822: queued to taken
			std::chrono::steady_clock::time_point posted{}; // HB-0822: handed back, for the upload lag
#endif
		};

		// HB-0822: one chunk asked for and not yet taken by a worker
		struct bake_request
		{
			int key = 0;
			int chunk_x = 0;
			int chunk_y = 0;
			std::uint64_t generation = 0;
			std::uint64_t look_version = 0;
			grass_tiles::tile_window window;
			// copied, never read off the field: the frame may reset it while a worker bakes
			const grass_tiles* table = nullptr; // the session's, read once and never written again
			std::int64_t map_seed = 0;
			grass_bake::look look{};
#ifdef DEF_CLAUDE_TESTING
			std::chrono::steady_clock::time_point queued{};
#endif
		};
		// what the frame wants baked, as the workers read it: the chunks of the view and its ring, nearest its centre
		// first (chunk units)
		struct bake_focus
		{
			int first_x = 0;
			int first_y = 0;
			int last_x = -1;
			int last_y = -1;
			double centre_x = 0.0;
			double centre_y = 0.0;
		};

		void request_bake(int chunk_x, int chunk_y);
		void submit_owed_jobs();
		// a worker's job: takes the nearest wanted request, hands back the stale ones unbaked, and bakes it
		void bake_next();
		// whether a request is still worth baking: this generation's (a map change or new look moves it on), this look
		// version's (HB-0823: an edited look) and in the frame's view or ring. Under m_request_mutex.
		[[nodiscard]] bool still_wanted(const bake_request& request) const;
		// removes waiting request `at`. Under m_request_mutex.
		void take_out(std::size_t at);
		void post_finished(finished_bake&& done);
		void flag_tile(int tile_x, int tile_y, std::uint8_t flag);
		void upload_finished(renderer& target);
		void evict_unused();
		void drop_chunks();
		// the look every bake takes from m_source: the variation zeroed while the Debug A/B has it off
		[[nodiscard]] grass_bake::look baked_look() const;
#ifdef DEF_CLAUDE_TESTING
		// HB-0823: the waiting look becomes the baked one under a new version; queued bakes of the old one go
		void commit_look();
#endif
		// the GPU key a chunk baked now is held under (cached_chunk::gpu_key)
		[[nodiscard]] int next_gpu_key(int key);
		// the drawn settings a frame's step closer to the chosen ones
		void ease_options(double frame_seconds);
		// this frame's runs, presses and flags over the view (target pixel p shows world pixel p - origin)
		void build_runs(renderer& target, int width, int height);
		// HB-0884: the tiles of the run rect that grow blades in a baked chunk, in painter order; rebuilt only when the
		// rect, the chunk set or the rect's root flags change
		void scan_runs(int left, int right, int top, int bottom);
		// HB-0884: this frame's pressers for the press jobs, their shapes' cells placed once and kept across frames
		// (sent again only when a shape is added, or with `resend`)
		void add_pressers(bool resend);

		// HB-0884: a rect of map tiles, inclusive
		struct tile_rect
		{
			int left = 0;
			int top = 0;
			int right = -1;
			int bottom = -1;
			[[nodiscard]] bool operator==(const tile_rect&) const = default;
		};
		// a presser as the press map's pages were made from it: what it was (its shape only compared, never read, since
		// grass_presses may have let the shape go) and the tiles it could press
		struct shown_presser
		{
			grass_bake::presser entity{};
			tile_rect tiles{};
		};
		// HB-0884: the press map over the flag rect (`right`, `bottom` its far tiles): what changed since the pages were
		// made, the pages placed for the tiles something may press, and this frame's jobs for the ones to make again
		void update_press_map(renderer& target, int right, int bottom);
		// the bodies and pressing tiles against those the pages were made from, marking the tiles a change touches;
		// true when any changed
		[[nodiscard]] bool note_press_changes();
		// every tile something may press gets a page and the rest let theirs go; true when the capacity grew
		[[nodiscard]] bool place_press_pages();
		void queue_press_jobs(bool full);
		// the tiles a presser's shape can reach (a px past it either side for its float anchor), unclipped
		[[nodiscard]] static tile_rect body_tiles(const grass_bake::presser& entity);
		// the tiles a pressing tile's press can reach
		[[nodiscard]] tile_rect tiles_round(std::size_t at) const;
		// `rect` inside this frame's flag rect, each tile's stamp set to m_press_mark (and listed in `fresh` if new)
		void mark_tiles(const tile_rect& rect, std::vector<std::uint32_t>& stamps, std::vector<std::size_t>* fresh);

		int m_width = 0; // tiles
		int m_height = 0;
		int m_chunks_x = 0;
		int m_chunks_y = 0;
		std::int64_t m_map_seed = 0;
		std::vector<std::uint16_t> m_tile_id;
		std::vector<std::uint8_t> m_chunk_grows;  // per chunk: 1 = some tile in it grows grass (0 after a failed bake)
		std::vector<std::uint8_t> m_chunk_grows_scan; // the map scan's, restored when the chunks drop
		const grass_tiles* m_table = nullptr;     // the screen's table, which outlives this field's use of it
		std::string m_map_name;                   // HB-0823: the walls a look turned connected reads
		grass_tiles::look_set m_source{};         // the look as authored: the table's, or the Debug menu's
		grass_bake::look m_look{};      // what every bake takes, whatever the settings
		options m_wanted{};             // the chosen settings
		options m_shown{};              // what draws, easing to m_wanted
		snow_core::burial m_snow{};     // HB-0905: kept across maps and looks; every bake takes it
		float m_frost = 0.0f;           // HB-0905: set_frost
		std::uint64_t m_hold_serial = 0; // HB-0905: counts the chunks landed with a snow hold
		float m_keep_share = 1.0f;
		bool m_loaded = false;
		bool m_gpu_stale = true;        // the GPU's chunks are from an earlier map: forgotten at the next prepare

		std::vector<std::uint8_t> m_tile_flags;          // per map tile, this frame (grass_bake::tile_*)
		std::vector<std::size_t> m_flagged_list;         // which entries are set, to clear them next frame
		std::vector<std::uint8_t> m_tile_press_weight;   // per map tile, a pressing tile's weight in 1..255 steps
		std::vector<grass_bake::presser> m_pressers;     // the entities standing in the grass, this frame
		// HB-0816: per map tile, 1 = a footprint walls the connected bald patches; the table's static set for this map,
		// read once at reset (empty with no connected pass)
		std::vector<std::uint8_t> m_bald_walls;

		std::unordered_map<int, cached_chunk> m_chunks;
		std::unordered_set<int> m_pending;
		std::size_t m_jobs_owed = 0; // requests this frame queued, their worker jobs not yet submitted
		std::vector<finished_bake> m_uploads;
		std::vector<int> m_visible; // this frame's baked chunks under the view
		std::vector<int> m_ring;    // and the baked ones in the prefetch ring round it

		// this frame's pass: the runs in painter order and what they read (grass_gpu.h)
		std::vector<grass_run> m_runs;
		std::vector<grass_gpu_presser> m_gpu_pressers; // each job's bodies, filled only on a frame with press jobs
		std::vector<grass_gpu_presser> m_body_pressers; // the frame's bodies once each, in order (add_pressers)
		std::vector<std::uint32_t> m_flag_rect;
		// HB-0884: every shape placed so far this shapes version, its first cell in m_shape_cells; the GPU holds the
		// same cells, sent only on a frame that changed them (m_send_shape_cells)
		std::vector<grass_shape_cell> m_shape_cells;
		std::unordered_map<const grass_bake::press_shape*, std::uint32_t> m_placed_shapes;
		std::uint64_t m_press_shapes_version = 0;  // set_press_shapes_version
		std::uint64_t m_placed_shapes_version = 0; // the version m_placed_shapes was placed under
		bool m_send_shape_cells = false;
		int m_press_front_px = 0; // grass_pass::press_front_px, from note_press_changes
		// an object's press reach past its footprint and its extra toward the viewer (grass_pass::object_*_px)
		float m_object_reach_px = 0.0f;
		float m_object_front_px = 0.0f;

		// HB-0884: the press map. Its pages are placed per map tile and kept while something may press the tile; one is
		// made again only when a presser or pressing tile that reaches it changes, or the GPU lost the map
		std::vector<std::uint32_t> m_tile_page;       // per map tile: its page + 1, 0 = none
		std::vector<std::size_t> m_paged_tiles;       // the tiles holding one
		std::vector<std::uint32_t> m_free_pages;
		std::uint32_t m_pages_used = 0;               // pages ever handed out this map (the high-water mark)
		std::uint32_t m_page_capacity = 0;            // grass_pass::press_pages
		std::vector<std::uint32_t> m_press_wanted;    // per map tile: m_press_mark while something may press it
		std::vector<std::uint32_t> m_press_dirty;     // per map tile: m_press_mark when its page is made again
		std::vector<std::size_t> m_wanted_tiles;      // this frame's, each once
		std::uint32_t m_press_mark = 0;               // this frame's stamp in the two above
		std::vector<std::uint8_t> m_press_weight_shown; // per map tile: the weight the pages were made with
		std::vector<std::size_t> m_pressing_shown;      // the tiles with one
		std::vector<shown_presser> m_pressers_shown;    // m_pressers as the pages were made from them
		tile_rect m_press_rect{};                       // the flag rect the pages lie in
		float m_press_reach_shown = -1.0f;              // the reach the pages were made with (none yet)
		float m_press_front_shown = -1.0f;
		std::vector<grass_press_job> m_press_jobs;      // this frame's
		std::uint64_t m_press_stamp = 0;                // the last jobs' grass_pass::press_stamp, never reused
		int m_flag_left = 0;
		int m_flag_top = 0;
		int m_flag_width = 0;
		std::uint32_t m_run_blades = 0;
		// HB-0884: scan_runs' result and what it was built from
		struct scanned_tile
		{
			int tile_x = 0;
			int tile_y = 0;
			int gpu_key = 0;
			std::uint32_t first = 0;
			std::uint32_t count = 0;
		};
		std::vector<scanned_tile> m_scanned;
		std::vector<std::uint8_t> m_scanned_roots; // the rect's root flags (tile_blocks_roots, tile_front_row) at the scan
		std::vector<std::uint8_t> m_roots_now;     // this frame's, compared against m_scanned_roots
		int m_scanned_left = 0;
		int m_scanned_right = -1;
		int m_scanned_top = 0;
		int m_scanned_bottom = -1;
		std::uint64_t m_scanned_chunk_set = 0;
		bool m_scan_valid = false;
		// bumped whenever m_chunks gains, replaces or loses a chunk (a new gpu_key or cell_start comes with it)
		std::uint64_t m_chunk_set_version = 0;
		int m_origin_x = 0;
		int m_origin_y = 0;
		double m_seconds = 0.0;
		std::uint64_t m_frame = 0;
#ifdef DEF_CLAUDE_TESTING
		frame_stats m_stats{};
		bool m_variation_on = true; // the Debug toggle, kept across maps
		std::optional<double> m_clock_pin; // HB-0818: the held wind clock, if any
		std::optional<grass_tiles::look_set> m_override; // HB-0823: the Debug menu's look, kept across maps
		bool m_reset_with_passes = false;  // the look the last reset saw grew some pass
		bool m_look_waiting = false;       // an edited look waits for its turn to bake (look_rebake_interval_seconds)
		bool m_bald_walls_read = false;    // this map's walls were read (a pass turned connected reads them once)
		std::size_t m_stale_chunks = 0;    // stale_chunks(), counted by prepare
		double m_since_look_commit = look_rebake_interval_seconds;
#endif
		int m_next_gpu_key = 0; // the next fresh GPU key, past every chunk key (cached_chunk::gpu_key)

		std::atomic<std::uint64_t> m_generation{0};
		std::atomic<std::uint64_t> m_look_version{0}; // HB-0823: moves on with each edited look the bakes take

		std::mutex m_finished_mutex;
		std::vector<finished_bake> m_finished; // guarded by m_finished_mutex
		std::mutex m_request_mutex;
		std::vector<bake_request> m_requests;  // guarded by m_request_mutex
		bake_focus m_focus{};                  // guarded by m_request_mutex
#ifdef DEF_CLAUDE_TESTING
		// HB-0822: one view fill (a map entered, a teleport) from the first frame missing chunks to the last arriving
		struct fill_watch
		{
			bool active = false;
			std::chrono::steady_clock::time_point start{};
			std::size_t missing_at_start = 0;
			std::vector<double> waited_ms;
			std::vector<double> baked_ms;
			std::vector<double> upload_lag_ms; // handed back to uploaded: what uploads_per_frame holds a bake back
			double receive_most_us = 0.0;      // the dearest frame's upload_finished
			std::size_t backlog_most = 0;      // the most bakes waiting for an upload slot after a frame
			double gpu_upload_most_us = 0.0;   // the dearest frame's blade uploads to the GPU
		};
		void watch_fill(std::size_t missing);
		fill_watch m_fill{};
#endif
		// HB-0822: half the hardware threads (2..8), as the other decode pools; the game thread keeps a core
		std::size_t m_worker_count = worker_pool::default_worker_count();
		worker_pool m_workers{m_worker_count}; // last: joined before anything a running bake writes to goes away
	};

}
