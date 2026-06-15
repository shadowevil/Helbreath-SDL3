#include "pattern_library.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <fstream>

namespace hb::tools::mapedit
{

namespace
{

constexpr int library_version = 1;

} // namespace

pattern_library::pattern_library(std::filesystem::path path) : m_path(std::move(path))
{
	load();
}

void pattern_library::load()
{
	if (!std::filesystem::exists(m_path)) return;
	try
	{
		std::ifstream file(m_path);
		const nlohmann::json doc = nlohmann::json::parse(file);
		for (const auto& entry : doc.at("patterns"))
		{
			tile_pattern pattern;
			pattern.name = entry.at("name").get<std::string>();
			pattern.width = entry.at("width").get<int>();
			pattern.height = entry.at("height").get<int>();
			for (const auto& cell : entry.at("cells"))
			{
				pattern_cell pc;
				pc.dx = cell.at("dx").get<int>();
				pc.dy = cell.at("dy").get<int>();
				pc.has_tile = cell.value("has_tile", false);
				pc.tile = cell.value("tile", std::uint16_t{0});
				pc.has_attribute = cell.value("has_attribute", false);
				pc.attribute = cell.value("attribute", std::uint8_t{0});
				pattern.cells.push_back(pc);
			}
			if (pattern.valid()) m_patterns.push_back(std::move(pattern));
		}
		log::info("pattern library loaded: {} patterns from {}", m_patterns.size(), m_path.string());
	}
	catch (const std::exception& error)
	{
		log::warning("could not read pattern library {}: {}", m_path.string(), error.what());
	}
}

void pattern_library::save() const
{
	try
	{
		nlohmann::ordered_json doc;
		doc["version"] = library_version;
		nlohmann::ordered_json patterns = nlohmann::ordered_json::array();
		for (const tile_pattern& pattern : m_patterns)
		{
			nlohmann::ordered_json entry;
			entry["name"] = pattern.name;
			entry["width"] = pattern.width;
			entry["height"] = pattern.height;
			nlohmann::ordered_json cells = nlohmann::ordered_json::array();
			for (const pattern_cell& cell : pattern.cells)
			{
				cells.push_back({{"dx", cell.dx},
				                 {"dy", cell.dy},
				                 {"has_tile", cell.has_tile},
				                 {"tile", cell.tile},
				                 {"has_attribute", cell.has_attribute},
				                 {"attribute", cell.attribute}});
			}
			entry["cells"] = std::move(cells);
			patterns.push_back(std::move(entry));
		}
		doc["patterns"] = std::move(patterns);

		if (m_path.has_parent_path()) std::filesystem::create_directories(m_path.parent_path());
		std::ofstream file(m_path, std::ios::trunc);
		file << doc.dump(2) << '\n';
	}
	catch (const std::exception& error)
	{
		log::error("could not write pattern library {}: {}", m_path.string(), error.what());
	}
}

void pattern_library::add(const tile_pattern& pattern)
{
	const auto existing = std::ranges::find(m_patterns, pattern.name, &tile_pattern::name);
	if (existing != m_patterns.end()) *existing = pattern;
	else m_patterns.push_back(pattern);
	save();
}

void pattern_library::remove(std::size_t index)
{
	if (index >= m_patterns.size()) return;
	m_patterns.erase(m_patterns.begin() + static_cast<std::ptrdiff_t>(index));
	save();
}

} // namespace hb::tools::mapedit
