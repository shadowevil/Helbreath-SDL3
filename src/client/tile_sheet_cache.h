#pragma once

#include "asset_archives.h"
#include "tile_sheet_set.h"
#include "worker_pool.h"

#include "shared/game/map_file.h"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The distinct main-group sheets the given tile ids live on (tile id 0, none, uses no sheet).
	[[nodiscard]] std::vector<std::size_t> sheets_used_by(std::span<const std::uint16_t> tile_ids);

	// The session's main tile sheet group: its directory read once, sheets decoded on worker threads and kept
	// across map entries up to a byte budget. A map's sheets can be decoded before the map is entered.
	// Everything but the decode itself runs on the game thread.
	class tile_sheet_cache final : public tile_sheet_source
	{
	public:
		tile_sheet_cache(const asset_archives& archives, std::string_view base_prefix);
		~tile_sheet_cache() override;

		tile_sheet_cache(const tile_sheet_cache&) = delete;
		tile_sheet_cache& operator=(const tile_sheet_cache&) = delete;

		[[nodiscard]] std::size_t sprite_count() const override { return m_slots.size(); }

		[[nodiscard]] const std::vector<hb::shared::sprite_sheet::sprite_frame>& frames_at(
			std::size_t index) const override
		{
			return m_slots[index].frames;
		}

		// Queues every listed sheet that is neither cached nor on its way.
		void request(std::span<const std::size_t> sheet_indices) override;

		// Waits for the sheet's decode (queuing it first if nobody has). The pointer is valid until trim().
		[[nodiscard]] const decoded_tile_sheet* decoded(std::size_t index) override;

		// Starts reading the map and decoding the sheets its tiles use, before the map is entered.
		void prefetch_map(const std::filesystem::path& map_path);

		// The map a finished prefetch read for `map_path`, handed over once; empty if none is ready.
		[[nodiscard]] std::optional<hb::shared::game::map_data> take_prefetched_map(
			const std::filesystem::path& map_path);

		// Evicts least-recently-used sheets until the decoded bytes fit the budget. Call when no decoded()
		// pointer is held (after an atlas build).
		void trim();

		[[nodiscard]] std::size_t resident_bytes() const;

	private:
		enum class sheet_state : std::uint8_t
		{
			idle,   // not decoded, nobody asked
			queued, // a worker has it
			ready,
			failed, // not retried
		};

		struct sheet_entry
		{
			decoded_tile_sheet sheet;
			sheet_state state = sheet_state::idle;
			std::uint64_t last_used = 0;
		};

		// A finished prefetch's map, kept for the entry that asked for it.
		struct prefetched_map
		{
			std::filesystem::path path;
			hb::shared::game::map_data map;
		};

		// 96 MiB: about 22 of the 4.4 MB sheets - a large map's whole set plus part of the last one's.
		static constexpr std::size_t budget_bytes = std::size_t{96} * 1024 * 1024;
		static constexpr std::size_t bytes_per_kilobyte = 1024;

		// Caller holds m_mutex. Marks the sheet queued and hands it to a worker.
		void queue_locked(std::size_t index);
		// The worker half: decodes one sheet and publishes it.
		void decode_job(std::size_t index);
		// The worker half of a prefetch: reads the map, then queues the sheets its tiles use.
		void prefetch_job(const std::filesystem::path& map_path);

		const std::string m_base_prefix;
		const std::vector<sprite_sheet_slot> m_slots; // the group's directory, read once

		mutable std::mutex m_mutex; // guards everything below it but the pool
		std::condition_variable m_settled;
		std::vector<sheet_entry> m_entries;
		std::size_t m_resident_bytes = 0;
		std::uint64_t m_use_clock = 0;
		std::optional<prefetched_map> m_prefetched;

		// Last: destroyed first, so no job outlives the state it writes.
		worker_pool m_workers;
	};

} // namespace hb::client
