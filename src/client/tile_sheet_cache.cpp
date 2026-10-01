#include "tile_sheet_cache.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace hb::client
{
	std::vector<std::size_t> sheets_used_by(std::span<const std::uint16_t> tile_ids)
	{
		std::vector<std::size_t> sheets;
		for (const std::uint16_t id : tile_ids)
		{
			if (id != hb::shared::game::tile_id_none)
			{
				sheets.push_back(hb::shared::game::tile_sheet_cell_of(id).sprite);
			}
		}
		std::sort(sheets.begin(), sheets.end());
		sheets.erase(std::unique(sheets.begin(), sheets.end()), sheets.end());
		return sheets;
	}

	tile_sheet_cache::tile_sheet_cache(const asset_archives& archives, std::string_view base_prefix)
		: m_base_prefix(base_prefix), m_slots(archives.load_split_group_slots(base_prefix)),
		  m_entries(m_slots.size()), m_workers(worker_pool::default_worker_count())
	{
	}

	tile_sheet_cache::~tile_sheet_cache() = default;

	std::size_t tile_sheet_cache::resident_bytes() const
	{
		const std::scoped_lock lock(m_mutex);
		return m_resident_bytes;
	}

	void tile_sheet_cache::queue_locked(std::size_t index)
	{
		m_entries[index].state = sheet_state::queued;
		m_workers.submit([this, index]() { decode_job(index); });
	}

	void tile_sheet_cache::request(std::span<const std::size_t> sheet_indices)
	{
		const std::scoped_lock lock(m_mutex);
		for (const std::size_t index : sheet_indices)
		{
			if (index < m_entries.size() && m_entries[index].state == sheet_state::idle && !m_slots[index].is_gap())
			{
				queue_locked(index);
			}
		}
	}

	void tile_sheet_cache::decode_job(std::size_t index)
	{
		const sprite_sheet_slot& source = m_slots[index];
		std::vector<std::uint8_t> pixels;
		try
		{
			pixels = source.materialize_pixels();
		}
		catch (const std::exception& error)
		{
			hb::log::error("tile sheet {} of '{}': decode failed: {}", index, m_base_prefix, error.what());
		}
		{
			const std::scoped_lock lock(m_mutex);
			sheet_entry& entry = m_entries[index];
			if (pixels.empty())
			{
				entry.state = sheet_state::failed;
			}
			else
			{
				m_resident_bytes += pixels.size();
				entry.sheet.pixels = std::move(pixels);
				entry.sheet.width = source.width;
				entry.sheet.height = source.height;
				entry.sheet.loaded = true;
				entry.state = sheet_state::ready;
			}
		}
		m_settled.notify_all();
	}

	const decoded_tile_sheet* tile_sheet_cache::decoded(std::size_t index)
	{
		if (index >= m_entries.size())
		{
			return nullptr;
		}
		if (m_slots[index].is_gap())
		{
			hb::log::error("tile sheet {}: empty/gap slot", index);
			return nullptr;
		}
		std::unique_lock lock(m_mutex);
		sheet_entry& entry = m_entries[index];
		if (entry.state == sheet_state::idle)
		{
			report_late_tile_decode(m_base_prefix, index, m_slots[index]);
			queue_locked(index);
		}
		m_settled.wait(lock, [&entry]() { return entry.state == sheet_state::ready || entry.state == sheet_state::failed; });
		if (entry.state == sheet_state::failed)
		{
			return nullptr; // logged by the job
		}
		entry.last_used = ++m_use_clock;
		return &entry.sheet;
	}

	void tile_sheet_cache::prefetch_map(const std::filesystem::path& map_path)
	{
		m_workers.submit([this, map_path]() { prefetch_job(map_path); });
	}

	void tile_sheet_cache::prefetch_job(const std::filesystem::path& map_path)
	{
		hb::shared::game::map_data map;
		try
		{
			map = hb::shared::game::load_map(map_path);
		}
		catch (const std::exception& error)
		{
			// the entry reads the map itself and reports it there; a prefetch only loses its head start
			hb::log::debug("tile prefetch skipped '{}': {}", map_path.string(), error.what());
			return;
		}
		const std::vector<std::size_t> sheets = sheets_used_by(map.tile_id);
		request(sheets);
		const std::scoped_lock lock(m_mutex);
		m_prefetched = prefetched_map{map_path, std::move(map)};
	}

	std::optional<hb::shared::game::map_data> tile_sheet_cache::take_prefetched_map(
		const std::filesystem::path& map_path)
	{
		const std::scoped_lock lock(m_mutex);
		if (!m_prefetched.has_value() || m_prefetched->path != map_path)
		{
			return std::nullopt;
		}
		std::optional<hb::shared::game::map_data> taken(std::move(m_prefetched->map));
		m_prefetched.reset();
		return taken;
	}

	void tile_sheet_cache::trim()
	{
		const std::scoped_lock lock(m_mutex);
		while (m_resident_bytes > budget_bytes)
		{
			sheet_entry* oldest = nullptr;
			for (sheet_entry& entry : m_entries)
			{
				if (entry.state == sheet_state::ready && (oldest == nullptr || entry.last_used < oldest->last_used))
				{
					oldest = &entry;
				}
			}
			if (oldest == nullptr)
			{
				return;
			}
			m_resident_bytes -= oldest->sheet.pixels.size();
			oldest->sheet = decoded_tile_sheet{};
			oldest->state = sheet_state::idle;
		}
		hb::log::debug("tile sheet cache: {} KB decoded", m_resident_bytes / bytes_per_kilobyte);
	}

} // namespace hb::client
