#include "minimap_cache.h"

#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace hb::client
{
	minimap_cache::minimap_cache(const asset_archives& archives)
		: m_archives(archives)
	{
	}

	std::size_t minimap_cache::resident_bytes() const
	{
		std::size_t total = 0;
		for (const std::unique_ptr<minimap_pyramid>& pyramid : m_pyramids)
		{
			total += pyramid->resident_bytes;
		}
		return total;
	}

	bool minimap_cache::upload_level(renderer& target, minimap_pyramid& pyramid, std::size_t index)
	{
		const sprite_sheet_slot& slot = pyramid.slots[index];
		std::vector<std::uint8_t> pixels;
		try
		{
			pixels = slot.materialize_pixels();
		}
		catch (const std::exception& error)
		{
			hb::log::warning("minimap: level {} of '{}' failed to decode: {}", index, pyramid.prefix, error.what());
			return false;
		}
		if (pixels.empty())
		{
			hb::log::warning("minimap: level {} is empty in group '{}'", index, pyramid.prefix);
			return false;
		}
		minimap_pyramid::level& level = pyramid.levels[index];
		// NEAREST, and UI anti-aliasing may ease its texel seams wherever the map is drawn larger than its pixels
		level.sheet = target.create_texture(pixels.data(), slot.width, slot.height, false, ui_smoothing::allowed);
		pyramid.resident_bytes += static_cast<std::size_t>(slot.width) * slot.height * rgba_bytes_per_pixel;
		return true;
	}

	minimap_pyramid* minimap_cache::acquire(renderer& target, std::string_view prefix)
	{
		const auto found = std::find_if(m_pyramids.begin(), m_pyramids.end(),
		                                [prefix](const std::unique_ptr<minimap_pyramid>& entry)
		                                { return entry->prefix == prefix; });
		minimap_pyramid* pyramid = nullptr;
		if (found != m_pyramids.end())
		{
			pyramid = found->get();
		}
		else
		{
			// interior maps have no group: the entry is kept empty so the next visit does not look again
			auto created = std::make_unique<minimap_pyramid>();
			created->prefix = std::string(prefix);
			created->slots = m_archives.load_group_slots(prefix);
			created->levels.resize(created->slots.size());
			for (std::size_t i = 0; i < created->slots.size(); ++i)
			{
				created->levels[i].width = created->slots[i].width;
				created->levels[i].height = created->slots[i].height;
			}
			pyramid = created.get();
			m_pyramids.push_back(std::move(created));
		}
		pyramid->last_used = ++m_use_clock;
		if (pyramid->levels.empty())
		{
			return nullptr;
		}

		// the corner widget's levels; with a single level there is no separate full view, so it loads too
		const std::size_t first_widget_level = pyramid->levels.size() > 1 ? full_view_level + 1 : full_view_level;
		for (std::size_t i = first_widget_level; i < pyramid->levels.size(); ++i)
		{
			if (pyramid->levels[i].sheet != nullptr)
			{
				continue;
			}
			if (pyramid->slots[i].is_gap() || !upload_level(target, *pyramid, i))
			{
				// a broken pyramid is dropped whole and not retried: the map draws no minimap
				pyramid->levels.clear();
				pyramid->resident_bytes = 0;
				return nullptr;
			}
		}
		trim(*pyramid);
		hb::log::info("minimap: {} level(s) from group '{}' ({} KB cached)", pyramid->levels.size(), pyramid->prefix,
		              resident_bytes() / bytes_per_kilobyte);
		return pyramid;
	}

	bool minimap_cache::ensure_full_view(renderer& target, minimap_pyramid& pyramid)
	{
		if (pyramid.levels.empty() || pyramid.full_view_failed)
		{
			return false;
		}
		if (pyramid.levels[full_view_level].sheet != nullptr)
		{
			return true;
		}
		if (pyramid.slots[full_view_level].is_gap() || !upload_level(target, pyramid, full_view_level))
		{
			// remembered as unusable: the big map falls back to the widget levels
			pyramid.full_view_failed = true;
			return false;
		}
		trim(pyramid);
		return true;
	}

	void minimap_cache::trim(const minimap_pyramid& keep)
	{
		std::size_t total = resident_bytes();
		while (total > budget_bytes)
		{
			minimap_pyramid* oldest = nullptr;
			for (const std::unique_ptr<minimap_pyramid>& entry : m_pyramids)
			{
				if (entry.get() == &keep || entry->resident_bytes == 0)
				{
					continue;
				}
				if (oldest == nullptr || entry->last_used < oldest->last_used)
				{
					oldest = entry.get();
				}
			}
			if (oldest == nullptr)
			{
				return; // only the map in use is resident
			}
			total -= oldest->resident_bytes;
			for (minimap_pyramid::level& level : oldest->levels)
			{
				level.sheet.reset();
			}
			oldest->resident_bytes = 0;
		}
	}

} // namespace hb::client
