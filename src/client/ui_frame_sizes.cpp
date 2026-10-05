#include "ui_frame_sizes.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <exception>

namespace hb::client
{
	bool ui_frame_sizes::load(const std::vector<std::uint8_t>& json_bytes)
	{
		m_entries.clear();
		if (json_bytes.empty())
		{
			log::warning("ui frame sizes: {} is missing - every UI frame keeps atlas / bake density", data_entry);
			return false;
		}
		nlohmann::json document;
		try
		{
			document = client_config::parse_with_comments(json_bytes.begin(), json_bytes.end());
		}
		catch (const std::exception& error)
		{
			log::error("ui frame sizes: {} parse failed: {}", data_entry, error.what());
			return false;
		}
		if (!document.contains("entries") || !document["entries"].is_array())
		{
			log::error("ui frame sizes: {} has no 'entries' array", data_entry);
			return false;
		}
		for (const nlohmann::json& item : document["entries"])
		{
			entry parsed;
			try
			{
				parsed.group = item.at("group").get<std::string>();
				parsed.sprite = item.at("sprite").get<std::size_t>();
				parsed.frames = item.at("frames").get<std::vector<std::size_t>>();
				parsed.density = item.value("density", 0.0f);
				parsed.logical_width = item.value("logical_width", 0);
				parsed.logical_height = item.value("logical_height", 0);
			}
			catch (const std::exception& error)
			{
				log::warning("ui frame sizes: skipped a malformed entry: {}", error.what());
				continue;
			}
			if (parsed.density <= 0.0f && (parsed.logical_width <= 0 || parsed.logical_height <= 0))
			{
				log::warning("ui frame sizes: skipped an entry for {}/{} with neither a density nor a size",
				             parsed.group, parsed.sprite);
				continue;
			}
			m_entries.push_back(std::move(parsed));
		}
		log::info("ui frame sizes: {} entr(ies) loaded", m_entries.size());
		return true;
	}

	void ui_frame_sizes::apply(std::string_view group, std::size_t sprite_index,
	                           std::vector<hb::shared::sprite_sheet::sprite_frame>& frames) const
	{
		for (const entry& item : m_entries)
		{
			if (item.group != group || item.sprite != sprite_index)
			{
				continue;
			}
			for (const std::size_t index : item.frames)
			{
				if (index >= frames.size())
				{
					log::warning("ui frame sizes: {}/{} frame {} is past the sheet's {} frame(s)", group, sprite_index,
					             index, frames.size());
					continue;
				}
				hb::shared::sprite_sheet::sprite_frame& frame = frames[index];
				if (item.density > 0.0f)
				{
					frame.design_width = static_cast<std::uint16_t>(std::lround(frame.width / item.density));
					frame.design_height = static_cast<std::uint16_t>(std::lround(frame.height / item.density));
					continue;
				}
				frame.design_width = static_cast<std::uint16_t>(item.logical_width);
				frame.design_height = static_cast<std::uint16_t>(item.logical_height);
			}
		}
	}

} // namespace hb::client
