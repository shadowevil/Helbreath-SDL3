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

	// The animated water (HB-0714, plans/water_and_fish.md 1-2): the per-pixel water mask and signed shore distance,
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

		// Runs the pass over the ground already drawn in the world layer. `origin` is where world (0,0) lands in the
		// target; `view` is the world layer's view size. Uploads finished chunks and queues the bakes it needs first.
		void draw(renderer& target, int origin_x, int origin_y, int view_width, int view_height, double frame_seconds);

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
		};

		struct cached_chunk
		{
			std::unique_ptr<texture> pixels;
			std::uint64_t last_used = 0;
		};

		// a worker's finished bake, waiting for the frame to upload it
		struct finished_bake
		{
			int key = 0;
			std::uint64_t generation = 0;
			std::vector<std::uint8_t> pixels;
			double milliseconds = 0.0;
		};

		[[nodiscard]] chunk_kind kind_of(int chunk_x, int chunk_y) const;
		[[nodiscard]] water_bake::tile_water water_at(int tile_x, int tile_y) const; // clamped to the map edge
		[[nodiscard]] std::uint16_t tile_at(int tile_x, int tile_y) const; // clamped to the map edge
		// The chunk's texture when it is ready; otherwise queues its bake (shore) and returns nullptr.
		[[nodiscard]] const texture* chunk_texture(renderer& target, int chunk_x, int chunk_y);
		void request_bake(int chunk_x, int chunk_y);
		// Uploads up to uploads_per_frame finished bakes of the current map.
		void upload_finished(renderer& target);
		void evict_unused();

		int m_width = 0;  // tiles
		int m_height = 0;
		int m_chunks_x = 0;
		int m_chunks_y = 0;
		std::vector<std::uint16_t> m_tile_id;
		std::vector<water_bake::tile_water> m_water; // per map tile, from water_tiles: dry, full, masked or painted
		std::vector<std::uint8_t> m_no_foam;          // per map tile: 1 = its water edges get no foam (water_tiles)
		std::vector<chunk_kind> m_chunk_kinds;
		// masked and painted tiles only, keyed by tile_id: water_bake::mask_water / mask_foam / mask_front bits per pixel
		std::unordered_map<std::uint16_t, std::array<std::uint8_t, tile_pixel_count>> m_tile_masks;
		std::unordered_map<int, cached_chunk> m_chunks;
		std::unique_ptr<texture> m_deep;
		std::vector<std::pair<const texture*, rect>> m_visible; // this frame's chunks and where they land, reused
		std::unordered_set<int> m_pending;     // queued or finished, not uploaded yet (main thread only)
		std::vector<finished_bake> m_uploads;  // collected from the workers, waiting for an upload slot
		// bumped by clear(): a bake of an older map is skipped (read by the workers) or dropped at upload
		std::atomic<std::uint64_t> m_generation{0};
		bool m_loaded = false;
		std::uint64_t m_frame = 0;
		double m_seconds = 0.0;

		std::mutex m_finished_mutex;
		std::vector<finished_bake> m_finished; // guarded by m_finished_mutex: the workers' hand-back
		worker_pool m_workers{bake_workers};   // last: joined before anything a running bake writes to goes away
	};

}
