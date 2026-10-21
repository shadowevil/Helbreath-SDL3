#include "backdrop_flames.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <exception>
#include <string>
#include <system_error>

namespace hb::client
{
	namespace
	{
		// The ui_screens slot keys are decimal indices.
		constexpr int slot_key_base = 10;
	} // namespace

	bool backdrop_flames::load(const std::vector<std::uint8_t>& json_bytes)
	{
		m_backdrops.clear();
		if (json_bytes.empty())
		{
			log::warning("backdrops: {} is missing - the menu screens draw no flames", data_entry);
			return false;
		}
		nlohmann::json document;
		try
		{
			document = client_config::parse_with_comments(json_bytes.begin(), json_bytes.end());
		}
		catch (const std::exception& error)
		{
			log::error("backdrops: {} parse failed: {}", data_entry, error.what());
			return false;
		}
		if (!document.is_object())
		{
			log::error("backdrops: {} is not an object keyed by ui_screens slot", data_entry);
			return false;
		}
		for (const auto& [key, item] : document.items())
		{
			std::size_t slot = 0;
			const char* key_end = key.data() + key.size();
			const std::from_chars_result parsed_key = std::from_chars(key.data(), key_end, slot, slot_key_base);
			if (parsed_key.ec != std::errc{} || parsed_key.ptr != key_end)
			{
				log::warning("backdrops: skipped slot key '{}' - not a whole number", key);
				continue;
			}
			if (find(slot) != nullptr)
			{
				log::warning("backdrops: duplicate entry for slot {} ('{}') - keeping the first", slot, key);
				continue;
			}
			backdrop parsed;
			parsed.slot = slot;
			try
			{
				for (const nlohmann::json& flame : item.at("flames"))
				{
					parsed.flames.push_back(backdrop_flame{flame.at("x").get<int>(), flame.at("y").get<int>(),
					                                       flame.value("phase", 0.0)});
				}
				// anything left out keeps backdrop_flame_style's defaults
				parsed.style.min_intensity = item.value("min_intensity", parsed.style.min_intensity);
				parsed.style.max_intensity = item.value("max_intensity", parsed.style.max_intensity);
				parsed.style.image_radius = item.value("image_radius", parsed.style.image_radius);
				parsed.style.radius_jitter = item.value("radius_jitter", parsed.style.radius_jitter);
			}
			catch (const std::exception& error)
			{
				log::warning("backdrops: skipped malformed entry '{}': {}", key, error.what());
				continue;
			}
			m_backdrops.push_back(std::move(parsed));
		}
		log::info("backdrops: {} backdrop(s) loaded", m_backdrops.size());
		return true;
	}

	const backdrop_flames::backdrop* backdrop_flames::find(std::size_t slot) const
	{
		const auto found = std::ranges::find(m_backdrops, slot, &backdrop::slot);
		return found != m_backdrops.end() ? &*found : nullptr;
	}

} // namespace hb::client
