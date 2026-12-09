#pragma once

#include "grass_bake.h" // chunk_px, tile_rows
#include "grass_field.h" // the blades' chunks' snow holds
#include "renderer.h"
#include "snow_look.h"
#include "snow_marks.h"
#include "worker_pool.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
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
	class grass_tiles;
	class water_tiles;
	class water_surface;

	// HB-0905: the ground snow, a port of the snow painter's ground layer (src/tools/snow_painter/snow_layer.js, approved
	// 2026-12-08). Per 8x8-tile chunk, on a worker: where snow lies from the grass table (grass px: variable depth with the
	// drift noise; non-grass near grass: step_count soft terraces stepping down over step_reach tiles; every other ground
	// tile: the thin blanket; water: none), the drift bank against every object's base, its shading from the smoothed
	// depth slopes against the sun or moon, the faint blue hue, baked to an RGBA texture drawn straight after the ground
	// so the light layer lights it. The glints are worked out per frame. The walkers' marks (snow_marks) repaint the 32 px
	// blocks they show in straight into the chunk's texture, from the depth and shading surface each chunk keeps.
	class snow_field
	{
	public:
		// the ground pass's level and blanket move in steps this small (a smaller change bakes nothing)
		static constexpr double level_bake_step = 0.005;
		// the blades' burial moves in steps this big (snow painter app.js LEVEL_BAKE_STEP: a rebake per step)
		static constexpr double burial_bake_step = 0.02;
		// the light direction re-shades in steps this big (degrees): a slow sun re-shades every few minutes, not every frame
		static constexpr double theta_bake_step = 15.0;
		// under this Snow intensity everything takes the flat tier (snow_layer.js FLAT_BELOW; the caps go hard too)
		static constexpr double flat_intensity_below = 0.05;

		// What the chunks bake under.
		struct params
		{
			double level = 0.0;      // the map's snow depth, 0..1 (0: no snow, nothing bakes or draws)
			double blanket = 0.0;    // the thin blanket's depth, 0..1
			double intensity = 1.0;  // the Snow intensity setting, 0..1: cost only, never where snow lies
			double theta = 0.0;      // the light's direction, degrees (snow_layer.js theta: toward the light)
			bool sun = true;         // false: the moon (cooler, bluer, dimmer glints)
			snow_look look{};
		};

		// One base column of a placed object (snow_bases): the ground bank seeds from its bottom bank_seed_rows px
		// (snow_layer.js buildChunk) and takes that object's shading share.
		struct bank_column
		{
			int x = 0;          // world px
			int y = 0;          // world px of its lowest opaque row
			float shade = 0.0f; // the bank's shading share
			[[nodiscard]] bool operator==(const bank_column&) const = default;
		};
		static constexpr int bank_seed_rows = 3; // snow_layer.js BASE_ROWS

#ifdef DEF_CLAUDE_TESTING
		// What the last frames did, for the bridge's read-out.
		struct frame_stats
		{
			std::size_t chunks = 0;    // chunks drawn this frame
			std::size_t cached = 0;    // chunks held
			std::size_t pending = 0;   // bakes queued or running
			std::size_t glints = 0;    // glints lit this frame
			double bake_ms_last = 0.0; // the last chunk bake, on its worker
			std::size_t banks = 0;     // object base columns the drift banks seed from
			double level = 0.0;        // the stepped key the chunks bake to
			double blanket = 0.0;
			double theta = 0.0;
			bool sun = true;
			int texel = 1;
			bool flat = false;
			std::size_t mark_blocks = 0;  // blocks a walker's mark shows in
			std::size_t mark_painted = 0; // of them repainted this frame
			double mark_paint_ms = 0.0;   // this frame's repaints, main thread
			std::size_t kept_kib = 0;     // what the held chunks keep for the repaints (depth, surface, colour)
		};
		[[nodiscard]] const frame_stats& stats() const { return m_stats; }
#endif

		// Takes the map: its tile ids, which pixels grow grass (the grass table) and which are water (the water table, the
		// animated water's per-pixel masks when it read them, else whole tiles), and the blades' field, whose chunks carry
		// the clump and bald hold on grass. All outlive this field's use.
		void reset(const hb::shared::game::map_data& map, std::string_view map_name, const grass_tiles& grass,
		           const water_tiles& water, const water_surface* water_masks, const grass_field& holds);
		// Drops every chunk and the map.
		void clear();
		[[nodiscard]] bool is_loaded() const { return m_loaded; }

		// The frame's params, stepped (level_bake_step, theta_bake_step, the intensity tier): a change re-bakes every
		// chunk, the old ones drawing until each new one lands.
		void set_params(const params& chosen);

		// Uploads finished chunks and queues the bakes the view needs. `origin` is where world (0,0) lands in the world
		// layer. True when snow lies under the view.
		[[nodiscard]] bool prepare(renderer& target, int origin_x, int origin_y);
		// Every placed object's base columns on the map (the drifts against objects). A chunk whose region's columns
		// changed re-bakes, the old one drawing until it lands.
		void set_banks(const std::vector<bank_column>& columns);
		// The chunks, then the glints over them; straight after the ground (and the grass ground tint).
		void draw(renderer& target);

		// The walkers' marks: stamped by snow_walkers, repainted into the chunks by paint_marks.
		[[nodiscard]] snow_marks& marks() { return m_marks; }
		// Whether marks and sinking show: snow lies and the intensity is above the flat tier.
		[[nodiscard]] bool marks_on() const { return m_loaded && m_live && !m_key.flat; }
		// Repaints the blocks a mark shows in under the view (after prepare, before draw); `now` on the marks' clock.
		void paint_marks(renderer& target, double now);
		// The snow's depth in px at world px (x, y), from a held chunk (0 where none is held yet).
		[[nodiscard]] double base_depth(double world_x, double world_y) const;

	private:
		// a block repaint is due this long after the last when nothing new was stamped in it: 30 steps over a 5 s refill
		static constexpr double mark_refresh_seconds = 1.0 / 6.0;
		static constexpr double mark_stamp_seconds = 1.0 / 20.0;  // a block a walker keeps stamping repaints this often
		// at most this many blocks repaint a frame: the freshly stamped first, then the stalest (measured 2026-12-08: 48
		// a frame with 20 walkers cost 6.6 ms Debug and stalled the present)
		static constexpr std::size_t mark_paints_per_frame = 16;
		// of those, this many are kept for refill steps and restores while any wait, so stamping never starves them
		static constexpr std::size_t mark_fading_paints = 4;
		static constexpr double mark_due_now = -1e9; // the due time of a block not on its texture yet: before any other
		// the kept depth and surface are fixed point, 1/256 px
		static constexpr double kept_depth_scale = 256.0;
		// the kept surface is read only as slopes; it is lifted by this so the risers' share (below zero) survives
		static constexpr double kept_surface_bias_px = 64.0;
		static constexpr int kept_side = grass_bake::chunk_px + 2; // a chunk and its 1 px ring
		static constexpr std::size_t kept_cells = static_cast<std::size_t>(kept_side) * kept_side;
		static constexpr long kept_max = 0xFFFF;
		[[nodiscard]] static std::uint16_t to_kept(double px);
		static constexpr int tile_px = grass_bake::tile_px;
		static constexpr int chunk_tiles = grass_bake::chunk_tiles;
		static constexpr int chunk_px = grass_bake::chunk_px;
		static constexpr std::size_t chunk_pixels = static_cast<std::size_t>(chunk_px) * chunk_px;
		static constexpr std::size_t tile_pixel_count = static_cast<std::size_t>(tile_px) * tile_px;
		static constexpr std::size_t chunk_cache_limit = 64; // snow_layer.js MAX_CHUNKS
		static constexpr int uploads_per_frame = 4;          // 256 KB each, so a burst never lands in one frame
		static constexpr std::size_t bakes_in_flight = 48;
		static constexpr int ring_chunks = 1;                // baked ahead round the view
		static constexpr double chunk_centre_share = 0.5;
		static constexpr int view_centre_divisor = 2;

		// HB-0912: a chunk's grid reaches into its eight neighbours, so it bakes from the 3 x 3 grass chunks' holds round
		// it (row-major, the chunk itself in the middle) and keeps the serial each landed with (0 = none held)
		static constexpr int hold_side = 3;
		static constexpr std::size_t hold_count = static_cast<std::size_t>(hold_side) * hold_side;
		using hold_views = std::array<grass_field::snow_hold_view, hold_count>;
		using hold_serials = std::array<std::uint64_t, hold_count>;

		// a window tile's water (water_tiles): none, every pixel, or its mask (an index into bake_request::water_masks)
		static constexpr std::uint16_t water_none = 0xFFFF;
		static constexpr std::uint16_t water_full = 0xFFFE;
		static constexpr std::uint16_t water_off_map = 0xFFFD; // off the map: no snow, as water

		// the stepped params a bake takes (set_params): equal keys bake equal chunks
		struct bake_key
		{
			double level = 0.0;
			double blanket = 0.0;
			int texel = 1;      // the drift texel (px), from the intensity tier
			bool flat = false;  // the intensity's flat pass
			double theta = 0.0;
			bool sun = true;
			snow_look look{};
			bool masks = false; // the animated water's rocky masks were read: a tile without one is open water whole
			[[nodiscard]] bool operator==(const bake_key&) const = default;
		};

		struct bake_request
		{
			int key = 0;
			int chunk_x = 0;
			int chunk_y = 0;
			std::uint64_t generation = 0;
			std::uint64_t version = 0;
			bake_key params{};
			std::int64_t seed = 0;
			// the map tiles the chunk's region reads, row-major from (tile_left, tile_top)
			int tile_left = 0;
			int tile_top = 0;
			int tiles_wide = 0;
			int tiles_high = 0;
			std::vector<const grass_bake::tile_rows*> grass;  // per window tile, nullptr = no grass (the session's table)
			std::vector<std::uint16_t> water;                // per window tile: water_* or an index into water_masks
			std::vector<std::array<std::uint8_t, tile_pixel_count>> water_masks;
			std::vector<float> hold;       // the grass snow hold over the chunk's whole depth grid, empty = 1 everywhere
			hold_serials hold_serial{};    // the grass_field serials it came from
			std::vector<bank_column> banks; // the base columns seeding inside the chunk's region
			std::uint64_t bank_signature = 0;
		};

		struct finished_bake
		{
			int key = 0;
			std::uint64_t generation = 0;
			std::uint64_t version = 0;
			hold_serials hold_serial{};
			std::uint64_t bank_signature = 0;
			bool skipped = false;
			bool failed = false;               // the bake threw: the chunk draws bare
			bool empty = true;                 // no px of snow: nothing to upload
			std::vector<std::uint8_t> rgba;    // chunk_px x chunk_px
			std::vector<std::uint8_t> glinty;  // chunk_px x chunk_px, 1 = deep enough for a glint
			std::vector<std::uint16_t> depth;  // kept_cells: the depth (kept_depth_scale) over the chunk and its ring
			std::vector<std::uint16_t> surface; // kept_cells: the smoothed shading surface, likewise
			std::vector<std::uint8_t> grass;   // kept_cells: 1 = a grass px (no blanket floor)
			std::vector<std::uint8_t> edge;    // kept_cells: the step edge, 0..255
			double milliseconds = 0.0;
		};

		struct cached_chunk
		{
			std::unique_ptr<texture> pixels; // nullptr: no snow in it
			std::uint64_t serial = 0;        // which texture: a mark painted into another one paints again
			std::vector<std::uint8_t> rgba;  // the baked pixels, so a block whose marks are gone is put back
			std::vector<std::uint16_t> depth;
			std::vector<std::uint16_t> surface;
			std::vector<std::uint8_t> grass;
			std::vector<std::uint8_t> edge;
			std::vector<std::uint8_t> glinty;
			std::uint64_t version = 0;
			hold_serials hold_serial{};    // the grass holds it baked with: a newly held one re-bakes it
			std::uint64_t bank_signature = 0; // the base columns it baked with: a change re-bakes it
			std::uint64_t last_used = 0;
		};

		struct focus
		{
			int first_x = 0;
			int first_y = 0;
			int last_x = -1;
			int last_y = -1;
			double centre_x = 0.0;
			double centre_y = 0.0;
		};

		void request_bake(int chunk_x, int chunk_y, const hold_views& holds);
		// the grass holds round a chunk (hold_views)
		[[nodiscard]] hold_views holds_round(int chunk_x, int chunk_y) const;
		// a hold held now that the bake did not use: a hold that went (an evicted grass chunk) keeps the bake
		[[nodiscard]] static bool holds_moved(const hold_views& now, const hold_serials& baked);
		void bake_next();
		// a request this generation's and version's, inside the focus. Under m_request_mutex.
		[[nodiscard]] bool still_wanted(const bake_request& request) const;
		void upload_finished(renderer& target);
		void evict_unused();
		// the level fell to 0: the held chunks, the finished bakes and the textures go
		void drop_held();
#ifdef DEF_CLAUDE_TESTING
		void note_stats(); // the frame's read-out from the field's state
#endif
		void draw_glints(renderer& target);
		void ensure_glint_art(renderer& target);
		// one block repainted from its chunk's kept surface and the marks over it (snow_layer.js renderBlock)
		void paint_block(renderer& target, int block_x, int block_y, cached_chunk& chunk, double now);
		// one block put back to the bake (its marks are gone)
		void restore_block(renderer& target, int block_x, int block_y, cached_chunk& chunk);
		// every painted block put back and the marks dropped (a texel-size change, no snow)
		void drop_marks(renderer* target);
		// the held chunk under a block, nullptr when none is held with a texture
		[[nodiscard]] cached_chunk* chunk_of_block(int block_x, int block_y);

		// the worker's whole bake of one chunk (snow_layer.js buildChunk, depthGrid, renderChunk)
		[[nodiscard]] static finished_bake bake(const bake_request& request);

		int m_width = 0; // tiles
		int m_height = 0;
		int m_chunks_x = 0;
		int m_chunks_y = 0;
		std::int64_t m_seed = 0;
		std::vector<std::uint16_t> m_tile_id;
		std::vector<std::uint8_t> m_water_flag; // per map tile: the map's water attribute
		const grass_tiles* m_grass = nullptr;
		const grass_field* m_holds = nullptr; // the blades' field: its chunks' snow holds (clumps and bald ground)
		const water_tiles* m_water = nullptr;
		const water_surface* m_water_masks = nullptr; // the animated water's: its masks are read once it has loaded (m_key.masks)
		bool m_loaded = false;

		params m_params{};
		bake_key m_key{};
		bool m_live = false; // level above 0: anything bakes or draws
		std::atomic<std::uint64_t> m_version{0};
		std::atomic<std::uint64_t> m_generation{0};

		std::unordered_map<int, cached_chunk> m_chunks;
		std::vector<bank_column> m_banks;                          // set_banks' last list
		std::unordered_map<int, std::vector<bank_column>> m_bank_buckets; // per chunk key: the columns in its region
		std::unordered_map<int, std::uint64_t> m_bank_signatures;  // per chunk key: a hash of its bucket (absent = 0)
		std::unordered_set<int> m_pending;
		std::vector<finished_bake> m_uploads;
		std::vector<int> m_visible;
		std::uint64_t m_frame = 0;
		int m_origin_x = 0;
		int m_origin_y = 0;
		int m_view_width = 0;
		int m_view_height = 0;

		snow_marks m_marks;
		std::uint64_t m_texture_serial = 0;
		// paint_block's working grids, kept so a repaint allocates nothing
		std::vector<float> m_mark_press;
		std::vector<float> m_mark_ridge;
		std::vector<float> m_block_height;
		std::vector<float> m_block_press;
		std::vector<std::uint8_t> m_block_rgba;

		std::unique_ptr<texture> m_dot;   // 1 white px: a glint and its cross
		std::unique_ptr<texture> m_bloom; // snow_layer.js bloom(): a soft white disc
		bool m_glint_art_tried = false;
#ifdef DEF_CLAUDE_TESTING
		frame_stats m_stats{};
		std::atomic<double> m_last_bake_ms{0.0};
#endif

		std::mutex m_finished_mutex;
		std::vector<finished_bake> m_finished; // guarded by m_finished_mutex
		std::mutex m_request_mutex;
		std::vector<bake_request> m_requests;  // guarded by m_request_mutex
		focus m_focus{};                       // guarded by m_request_mutex
		// made at the first bake (no snow, no threads); last: joined before anything a bake writes to goes
		std::unique_ptr<worker_pool> m_workers;
	};
}
