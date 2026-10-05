#include "light_emitters.h"
#include "client_config.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace hb::client::light_emitters
{
	// This file implements free functions only; the store and the parse helpers have no class to belong to.
	namespace
	{

		emitter_store& store()
		{
			static emitter_store data;
			return data;
		}

		void clear_store()
		{
			store().by_display_id.clear();
			store().by_tile_id.clear();
		}

		// An authored [r, g, b] array as an opaque colour.
		color parse_tint(const nlohmann::json& rgb)
		{
			return color{rgb.at(0).get<std::uint8_t>(), rgb.at(1).get<std::uint8_t>(), rgb.at(2).get<std::uint8_t>(),
			             authored_tint_alpha};
		}

		// `owner_id` is carried only so a clamp warning can name whose value it rewrote.
		light_source_def parse_light(const nlohmann::json& node, std::uint16_t owner_id)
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
			// bounded ABOVE only, and visibly so: a cost bound, and a negative value is already unlit
			light.brightness = std::min(node.at("brightness").get<float>(), flame_brightness_max);
			if (node.contains("tint") && !node.at("tint").is_null())
			{
				light.tint = parse_tint(node.at("tint"));
			}
			if (node.contains("flicker") && !node.at("flicker").is_null())
			{
				// clamped to flame_flicker_max, and it SAYS SO: the data lives inside tiles.hba, so the log is
				// the only place a clipped authored value shows up
				const float authored_flicker = node.at("flicker").get<float>();
				const float bounded_flicker = std::clamp(authored_flicker, 0.0f, flame_flicker_max);
				if (bounded_flicker != authored_flicker)
				{
					log::warning("light emitter {} authors flicker {} - clamped to {}", owner_id, authored_flicker,
					             bounded_flicker);
				}
				light.flicker = bounded_flicker;
			}
			// every key below is OPTIONAL; its absence reproduces exactly what shipped before it existed
			const auto optional_float = [&node](const std::string& key, float fallback)
			{
				return node.contains(key) && !node.at(key).is_null() ? node.at(key).get<float>() : fallback;
			};
			light.cone_degrees =
				std::clamp(optional_float("cone_degrees", light.cone_degrees), cone_degrees_min, cone_degrees_full);
			// unbounded on purpose: a bearing has no out-of-range value, and both consumers are wrap-invariant
			light.cone_facing_degrees = optional_float("cone_facing_degrees", light.cone_facing_degrees);
			light.cone_softness = std::clamp(optional_float("cone_softness", light.cone_softness), 0.0f, 1.0f);
			// a coned fitting says so at load: its dark side is easy to mistake for a bug
			if (light.cone_degrees < cone_degrees_full)
			{
				log::info("light emitter {} is CONED: {} degrees facing {}, softness {}", owner_id,
				          light.cone_degrees, light.cone_facing_degrees, light.cone_softness);
			}
			light.halo_radius = std::max(0.0f, optional_float("halo_radius", light.halo_radius));
			if (node.contains("halo_tint") && !node.at("halo_tint").is_null())
			{
				light.halo_tint = parse_tint(node.at("halo_tint"));
				light.halo_tint_authored = true;
			}
			light.flicker_sway_degrees =
				std::max(0.0f, optional_float("flicker_sway_degrees", light.flicker_sway_degrees));
			light.flicker_seconds =
				std::max(flicker_seconds_min, optional_float("flicker_seconds", light.flicker_seconds));
			return light;
		}

		// Fills the emitter store from an already-parsed document. source_label is only for the summary log.
		bool populate(const nlohmann::json& document, std::string_view source_label)
		{
			clear_store();
			emitter_store& data = store();
			std::size_t light_count = 0;
			for (const auto& entry : document.at("light_emitters"))
			{
				// an entry lights an OBJECT (keyed by display id) or a ground TILE (keyed by tile id)
				const bool is_tile = entry.contains("tile_id");
				object_lights lights;
				lights.display_id =
					is_tile ? entry.at("tile_id").get<std::uint16_t>() : entry.at("object_id").get<std::uint16_t>();
				for (const auto& light_node : entry.at("lights"))
				{
					lights.sources.push_back(parse_light(light_node, lights.display_id));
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
			return populate(client_config::parse_with_comments(file), emitters_file.filename().string());
		}
		catch (const std::exception& error)
		{
			log::error("light emitters parse failed: {}", error.what());
			clear_store();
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
			return populate(client_config::parse_with_comments(bytes.begin(), bytes.end()),
			                "light_emitters.json (archive)");
		}
		catch (const std::exception& error)
		{
			log::error("light emitters parse failed: {}", error.what());
			clear_store();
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
