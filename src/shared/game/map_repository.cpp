#include "shared/game/map_repository.h"

#include "shared/util/log.h"

#include <cctype>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <utility>

namespace hb::shared::game
{

	namespace
	{

		std::string lowercase_extension(const std::filesystem::path& path)
		{
			std::string extension = path.extension().string();
			for (char& character : extension)
			{
				character = static_cast<char>(std::tolower(static_cast<std::uint8_t>(character)));
			}
			return extension;
		}

	} // namespace

	void map_repository::scan(const std::filesystem::path& directory)
	{
		m_by_name.clear();

		if (!std::filesystem::is_directory(directory))
		{
			log::warning("map directory not found: {}", directory.string());
			return;
		}

		for (const auto& dir_entry : std::filesystem::directory_iterator(directory))
		{
			if (!dir_entry.is_regular_file())
				continue;
			if (lowercase_extension(dir_entry.path()) != ".map")
				continue;

			map_header_info header;
			try
			{
				header = read_map_header(dir_entry.path());
			}
			catch (const std::exception& error)
			{
				log::warning("skipping map file: {}", error.what());
				continue;
			}

			const auto existing = m_by_name.find(header.internal_name);
			if (existing != m_by_name.end())
			{
				// Duplicate internal name is unrecoverable: which file wins is undefined, so
				// fail loudly rather than silently shadow one map with another.
				throw std::runtime_error(std::format("duplicate map name '{}' in {} and {}",
				                                     header.internal_name, existing->second.path.string(),
				                                     dir_entry.path().string()));
			}

			entry record;
			record.path = dir_entry.path();
			record.width = header.width;
			record.height = header.height;
			record.content_hash = header.content_hash;
			m_by_name.emplace(header.internal_name, std::move(record));
		}

		log::info("map repository: {} maps in {}", m_by_name.size(), directory.string());
	}

	bool map_repository::contains(std::string_view internal_name) const
	{
		return m_by_name.find(internal_name) != m_by_name.end();
	}

	const std::filesystem::path* map_repository::path_of(std::string_view internal_name) const
	{
		const auto found = m_by_name.find(internal_name);
		if (found == m_by_name.end())
			return nullptr;
		return &found->second.path;
	}

	map_data map_repository::load(std::string_view internal_name) const
	{
		const auto found = m_by_name.find(internal_name);
		if (found == m_by_name.end())
		{
			throw std::runtime_error(std::format("unknown map '{}'", internal_name));
		}
		return load_map(found->second.path);
	}

	std::vector<std::string> map_repository::names() const
	{
		std::vector<std::string> result;
		result.reserve(m_by_name.size());
		for (const auto& [name, record] : m_by_name)
		{
			result.push_back(name);
		}
		return result;
	}

} // namespace hb::shared::game
