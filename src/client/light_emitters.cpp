#include "light_emitters.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace hb::client::light_emitters
{
namespace
{

struct emitter_store
{
	std::unordered_map<std::uint16_t, object_lights> by_display_id;
	std::unordered_map<std::uint16_t, object_lights> by_tile_id;
};

emitter_store& store()
{
	static emitter_store data;
	return data;
}

light_source_def parse_light(const nlohmann::json& node)
{
	light_source_def light;
	light.x = node.at("x").get<int>();
	light.y = node.at("y").get<int>();
	light.ambient_x = node.at("ambient_x").get<int>();
	light.ambient_y = node.at("ambient_y").get<int>();
	// radii are authored in tiles (the map's natural unit); the renderer wants world pixels
	light.ambient_radius_x =
		node.at("ambient_x_width").get<float>() * static_cast<float>(hb::shared::game::tile_pixels);
	light.ambient_radius_y =
		node.at("ambient_y_height").get<float>() * static_cast<float>(hb::shared::game::tile_pixels);
	light.brightness = node.at("brightness").get<float>();
	if (node.contains("tint") && !node.at("tint").is_null())
	{
		const auto& tint = node.at("tint");
		light.tint = color{tint.at(0).get<std::uint8_t>(), tint.at(1).get<std::uint8_t>(),
		                   tint.at(2).get<std::uint8_t>(), 255};
	}
	if (node.contains("flicker") && !node.at("flicker").is_null())
	{
		light.flicker = node.at("flicker").get<float>();
	}
	return light;
}

// Fills the emitter store from an already-parsed document. source_label is only for the summary log.
bool populate(const nlohmann::json& document, std::string_view source_label)
{
	emitter_store& data = store();
	data.by_display_id.clear();
	data.by_tile_id.clear();
	std::size_t light_count = 0;
	for (const auto& entry : document.at("light_emitters"))
	{
		// an entry lights either an OBJECT (streamed, keyed by display id) or a ground TILE
		// (static art baked into the map grid, keyed by tile id) - same light schema either way
		const bool is_tile = entry.contains("tile_id");
		object_lights lights;
		lights.display_id =
			is_tile ? entry.at("tile_id").get<std::uint16_t>() : entry.at("object_id").get<std::uint16_t>();
		for (const auto& light_node : entry.at("lights"))
		{
			lights.sources.push_back(parse_light(light_node));
		}
		light_count += lights.sources.size();
		const std::uint16_t id = lights.display_id;
		(is_tile ? data.by_tile_id : data.by_display_id).emplace(id, std::move(lights));
	}
	log::info("light emitters loaded: {} light(s) on {} object(s) + {} tile(s) from {}", light_count,
	          data.by_display_id.size(), data.by_tile_id.size(), source_label);
	return true;
}

} // namespace

bool load(const std::filesystem::path& emitters_file)
{
	std::ifstream file(emitters_file);
	if (!file.is_open())
	{
		log::error("light emitters not found: {}", emitters_file.string());
		return false;
	}
	try
	{
		return populate(nlohmann::json::parse(file, nullptr, true, true), emitters_file.filename().string());
	}
	catch (const std::exception& error)
	{
		log::error("light emitters parse failed: {}", error.what());
		store().by_display_id.clear();
		store().by_tile_id.clear();
		return false;
	}
}

bool load(std::span<const std::uint8_t> bytes)
{
	if (bytes.empty())
	{
		log::error("light emitters: no light_emitters.json data in the archive set");
		return false;
	}
	try
	{
		return populate(nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, true, true),
		                "light_emitters.json (archive)");
	}
	catch (const std::exception& error)
	{
		log::error("light emitters parse failed: {}", error.what());
		store().by_display_id.clear();
		store().by_tile_id.clear();
		return false;
	}
}

const object_lights* find(std::uint16_t display_id)
{
	const emitter_store& data = store();
	const auto found = data.by_display_id.find(display_id);
	return found != data.by_display_id.end() ? &found->second : nullptr;
}

const object_lights* find_tile(std::uint16_t tile_id)
{
	const emitter_store& data = store();
	const auto found = data.by_tile_id.find(tile_id);
	return found != data.by_tile_id.end() ? &found->second : nullptr;
}

bool any_tile_lights()
{
	return !store().by_tile_id.empty();
}

std::size_t size()
{
	return store().by_display_id.size() + store().by_tile_id.size();
}

} // namespace hb::client::light_emitters
