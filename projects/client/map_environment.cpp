#include "map_environment.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <string>
#include <unordered_map>

namespace hb::client::map_environment
{
namespace
{

struct environment_store
{
	std::unordered_map<std::string, map_light> by_map;
};

environment_store& store()
{
	static environment_store data;
	return data;
}

// Reads one of the file's map lists into the store under the given light mode. A map listed twice
// keeps the FIRST mode and logs the conflict - silent last-wins would hide an authoring mistake.
void read_list(const nlohmann::json& document, const char* key, map_light light,
               environment_store& data)
{
	if (!document.contains(key))
	{
		return; // both lists are optional - an absent one simply lists no maps
	}
	for (const auto& entry : document.at(key))
	{
		auto name = entry.get<std::string>();
		const auto [where, inserted] = data.by_map.emplace(std::move(name), light);
		if (!inserted)
		{
			log::warning("map environments: '{}' listed more than once; keeping the first entry",
			             where->first);
		}
	}
}

} // namespace

bool load(const std::filesystem::path& environments_file)
{
	std::ifstream file(environments_file);
	if (!file.is_open())
	{
		log::error("map environments not found: {}", environments_file.string());
		return false;
	}
	try
	{
		const nlohmann::json document = nlohmann::json::parse(file, nullptr, true, true);
		environment_store& data = store();
		data.by_map.clear();
		read_list(document, "indoor_maps", map_light::indoor, data);
		read_list(document, "night_maps", map_light::night, data);
		std::size_t indoor_count = 0;
		for (const auto& [name, light] : data.by_map)
		{
			if (light == map_light::indoor)
			{
				++indoor_count;
			}
		}
		log::info("map environments loaded: {} indoor, {} night map(s) from {}", indoor_count,
		          data.by_map.size() - indoor_count, environments_file.filename().string());
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("map environments parse failed: {}", error.what());
		store().by_map.clear();
		return false;
	}
}

map_light light_of(std::string_view map_name)
{
	const environment_store& data = store();
	const auto found = data.by_map.find(std::string(map_name));
	return found != data.by_map.end() ? found->second : map_light::cycle;
}

std::size_t listed_count()
{
	return store().by_map.size();
}

} // namespace hb::client::map_environment
