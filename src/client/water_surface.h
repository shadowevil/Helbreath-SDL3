#pragma once

#include "renderer.h"
#include "water_bake.h"
#include "worker_pool.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::shared::game
{
	struct map_data;
}

namespace hb::client
{
	class tile_sheet_source;
	class water_tiles;

	// The animated water (HB-0714, plans/completed/water_and_fish.md 1-2): the per-pixel water mask and signed shore distance,
	// baked at runtime per 8x8-tile chunk from the map and its tile art, and the world-layer pass that ripples and
	// foams the ground with them. A chunk's bake runs on a worker when it first nears the view; the frame only uploads
	// finished chunks, a few at a time, so a bake never stalls a frame. A chunk not ready yet shows its still tile art.
	class water_surface
	{
	public:
		// Takes the map's water as the table sees it (a water-flagged tile on neither list counts as masked, logged);
		// reads the masked tiles' art now, while the map load has the sheets decoded. No table, no animated water.
		void reset(const hb::shared::game::map_data& map, tile_sheet_source& sheets, const water_tiles& table);
		// Drops every chunk and the map: a map change, or the setting turned off (the cache is freed). Bakes still
		// running finish on their worker and are discarded.
		void clear();
		// Whether reset ran for the current map (a dry map counts); false after clear().
		[[nodiscard]] bool is_loaded() const { return m_loaded; }

		// Uploads finished chunks, queues the bakes the view needs and gathers the chunks under it. `origin` is where
		// world (0,0) lands in the target; `view` is the world layer's view size. True when water is under the view
		// (then draw runs the pass; the fish layer, HB-0721, is drawn between the two).
		[[nodiscard]] bool prepare(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
		                           double frame_seconds);
		// Runs the pass over the ground already drawn in the world layer, adding the fish layer at `fish_gain`
		// (0 = none drawn this frame) and the rain's drops at `rain01` (HB-0727, 0 = dry). Only after a prepare that
		// returned true.
		void draw(renderer& target, float fish_gain, float rain01);

		// HB-0721, the fish's steering: signed px to the waterline at a world pixel, bilinear over the baked chunks'
		// field (water_bake::steer_field). Dry land and a chunk not baked yet read as the far bank. Main thread only.
		[[nodiscard]] float shore_px_at(float world_x, float world_y) const;
		// HB-0736: whether the visual water body under a world pixel hosts ambient fish, i.e. some tile of the body
		// carries the map's water bit (a town canal does not). False outside the map and on a dry map.
		[[nodiscard]] bool hosts_fish(float world_x, float world_y) const;
		// HB-0905: a rocky or painted tile's pixel mask as read at reset (water_bake::mask_water per pixel), or nullptr
		// when the tile is not one (or this map's water was never read)
		[[nodiscard]] const std::array<std::uint8_t, water_bake::tile_pixel_count>* tile_mask(std::uint16_t tile_id) const
		{
			const auto found = m_tile_masks.find(tile_id);
			return found != m_tile_masks.end() ? &found->second : nullptr;
		}

	private:
		static constexpr int chunk_tiles = water_bake::chunk_tiles;
		static constexpr int chunk_px = water_bake::chunk_px;
		static constexpr int pad_tiles = water_bake::input_pad_tiles;
		static constexpr int shore_pad_tiles = water_bake::shore_pad_tiles;
		static constexpr int tile_px = water_bake::tile_px;
		static constexpr std::size_t tile_pixel_count = water_bake::tile_pixel_count;
		// 96 chunks of 256 KB = 24 MB of GPU memory: a zoomed-out view and its prefetch ring fit with room to spare
		static constexpr std::size_t chunk_cache_limit = 96;
		// finished chunks uploaded per frame: a 256 KB upload each, so the frame never pays for a burst
		static constexpr int uploads_per_frame = 2;
		// bakes queued at once: a view's worth plus its ring, so a far walk does not queue chunks it has left
		static constexpr std::size_t bakes_in_flight = 12;
		// two workers: a shoreline's chunks land in a few frames and the game thread keeps its cores
		static constexpr std::size_t bake_workers = 2;

		enum class chunk_kind : std::uint8_t
		{
			dry,   // no water within a tile of it: the mask's cleared "dry land" already describes it
			deep,  // every tile around it is clean water: the shared all-water texture
			shore, // baked on a worker
			failed, // a shore chunk whose bake or upload failed: retried with backoff (retry_state)
		};

		// when a failed shore chunk next tries again, and how often it has failed
		struct retry_state
		{
			std::uint64_t next_frame = 0;
			int failures = 0;
		};

		struct cached_chunk
		{
			std::unique_ptr<texture> pixels;
			std::vector<std::int8_t> field; // the fish's steering copy (water_bake::steer_field)
			std::uint64_t last_used = 0;
		};

		// a worker's finished bake, waiting for the frame to upload it
		struct finished_bake
		{
			int key = 0;
			std::uint64_t generation = 0;
			std::vector<std::uint8_t> pixels;
			std::vector<std::int8_t> field;
			double milliseconds = 0.0;
			std::string error; // why the bake failed, empty when it did not
		};

		// one field cell, in world cells (water_bake::field_cell_px); clamped to the map edge
		[[nodiscard]] float field_cell(int cell_x, int cell_y) const;

		[[nodiscard]] chunk_kind kind_of(int chunk_x, int chunk_y) const;
		[[nodiscard]] water_bake::tile_water water_at(int tile_x, int tile_y) const; // clamped to the map edge
		[[nodiscard]] std::uint16_t tile_at(int tile_x, int tile_y) const; // clamped to the map edge
		// The chunk's texture when it is ready; otherwise queues its bake (shore) and returns nullptr.
		[[nodiscard]] const texture* chunk_texture(renderer& target, int chunk_x, int chunk_y);
		void request_bake(int chunk_x, int chunk_y);
		// Uploads up to uploads_per_frame finished bakes of the current map.
		void upload_finished(renderer& target);
		void evict_unused();
		// Marks a shore chunk failed and schedules its retry (doubling delay, capped attempts).
		void mark_failed(int key);
		// Flood-fills m_water into bodies and sets m_fish_tile; a body hosts fish if a tile has the map water bit.
		void build_fish_bodies(const hb::shared::game::map_data& map);

		int m_width = 0;  // tiles
		int m_height = 0;
		int m_chunks_x = 0;
		int m_chunks_y = 0;
		std::vector<std::uint16_t> m_tile_id;
		std::vector<water_bake::tile_water> m_water; // per map tile, from water_tiles: dry, full, masked or painted
		std::vector<std::uint8_t> m_no_foam;          // per map tile: 1 = its water edges get no foam (water_tiles)
		// per map tile: 1 = in a visual water body that hosts ambient fish (HB-0736)
		std::vector<std::uint8_t> m_fish_tile;
		std::vector<chunk_kind> m_chunk_kinds;
		std::unordered_map<int, retry_state> m_retries; // failed shore chunks only, by key
		// masked and painted tiles only, keyed by tile_id: water_bake::mask_water / mask_foam / mask_front bits per pixel
		std::unordered_map<std::uint16_t, std::array<std::uint8_t, tile_pixel_count>> m_tile_masks;
		std::unordered_map<int, cached_chunk> m_chunks;
		std::unique_ptr<texture> m_deep;
		bool m_deep_failed = false; // the shared deep texture could not be made: no deep chunk retries it
		std::vector<std::pair<const texture*, rect>> m_visible; // this frame's chunks and where they land, reused
		std::unordered_set<int> m_pending;     // queued or finished, not uploaded yet (main thread only)
		std::vector<finished_bake> m_uploads;  // collected from the workers, waiting for an upload slot
		// bumped by clear(): a bake of an older map is skipped (read by the workers) or dropped at upload
		std::atomic<std::uint64_t> m_generation{0};
		bool m_loaded = false;
		std::uint64_t m_frame = 0;
		double m_seconds = 0.0;
		int m_origin_x = 0; // prepare's origin, for draw
		int m_origin_y = 0;
		// field_cell's last chunk: most reads land in the chunk the previous one did. Dropped wherever chunks go.
		static constexpr int no_field_key = -1;
		mutable int m_field_key = no_field_key;
		mutable const std::vector<std::int8_t>* m_field = nullptr;

		std::mutex m_finished_mutex;
		std::vector<finished_bake> m_finished; // guarded by m_finished_mutex: the workers' hand-back
		worker_pool m_workers{bake_workers};   // last: joined before anything a running bake writes to goes away
	};

}
