#include "frame_manifest.h"

#include "asset_archives.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <exception>
#include <vector>

namespace hb::client
{
	namespace
	{
		constexpr std::string_view frames_key = "frames";
		constexpr std::string_view ranges_key = "ranges";
		constexpr std::string_view range_start_key = "start";
		constexpr std::string_view range_order_key = "order";
		constexpr char range_separator = '.'; // "<range>.<part>"
	} // namespace

	bool frame_manifest::load(const asset_archives& archives, std::string_view entry_path)
	{
		m_path = std::string(entry_path);
		m_indices.clear();
		m_reported.clear();
		const std::vector<std::uint8_t> bytes = archives.read_data(entry_path);
		if (bytes.empty())
		{
			log::warning("frame manifest: no {} in the archive set - its names resolve to nothing", entry_path);
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			if (document.contains(frames_key))
			{
				for (const auto& [name, index] : document.at(frames_key).items())
				{
					m_indices[name] = index.get<std::size_t>();
				}
			}
			if (document.contains(ranges_key))
			{
				for (const auto& [range, body] : document.at(ranges_key).items())
				{
					const std::size_t start = body.at(range_start_key).get<std::size_t>();
					std::size_t offset = 0;
					for (const auto& part : body.at(range_order_key))
					{
						m_indices[range + range_separator + part.get<std::string>()] = start + offset;
						++offset;
					}
				}
			}
		}
		catch (const std::exception& error)
		{
			m_indices.clear();
			log::warning("frame manifest: {} parse failed: {}", entry_path, error.what());
			return false;
		}
		return true;
	}

	std::optional<std::size_t> frame_manifest::find(std::string_view name) const
	{
		const auto found = m_indices.find(name);
		if (found == m_indices.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	std::optional<std::size_t> frame_manifest::resolve(std::string_view name) const
	{
		const std::optional<std::size_t> found = find(name);
		if (!found.has_value() && m_reported.emplace(name).second)
		{
			log::warning("frame manifest: '{}' is not a frame name in {} - it draws nothing", name, m_path);
		}
		return found;
	}

} // namespace hb::client
