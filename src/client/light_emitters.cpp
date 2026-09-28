#include "light_emitters.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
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

		// `owner_id` is the object or tile id the entry lights, carried in ONLY so a clamp can name what it
		// clipped. A warning that says a value was rewritten without saying whose is a warning nobody can act on.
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
			// BOUNDED ABOVE ONLY - see flame_brightness_max. This is a cost bound, not a look bound: brightness is
			// spent downstream as repeated additive draws, linearly and without saturating, so a typo here buys
			// hundreds of full-ellipse draws per lamp head per frame. std::min rather than std::clamp because the
			// absence of a floor is deliberate and should be visible in the code - see light_source_def::brightness
			// for why a negative value already resolves to "unlit" without one.
			light.brightness = std::min(node.at("brightness").get<float>(), flame_brightness_max);
			if (node.contains("tint") && !node.at("tint").is_null())
			{
				const auto& tint = node.at("tint");
				light.tint = color{tint.at(0).get<std::uint8_t>(), tint.at(1).get<std::uint8_t>(),
				                   tint.at(2).get<std::uint8_t>(), 255};
			}
			if (node.contains("flicker") && !node.at("flicker").is_null())
			{
				// CLAMPED, and to flame_flicker_max rather than to 1.0 - see the constant. An authored 1.0 does not
				// gutter the flame, it switches the lamp off at the noise trough, while the shadow pass carries on
				// from the unflickered intensity - so the lamp goes on casting shadows from a pool that is not
				// there. This key reached the renderer with no bound at all; the one optional key still parsed
				// without one is cone_facing_degrees below, and that is on purpose (it is a bearing).
				//
				// IT SAYS SO WHEN IT CLIPS, matching the gain clamp in effect_player, and for a reason beyond
				// courtesy to the author: light_emitters.json lives compressed inside tiles.hba, so a bound added
				// here cannot be checked against the shipped data by reading a file. A ceiling that silently
				// rewrites authored values is exactly the kind of change that looks fine and shifts a look nobody
				// asked to change. One line at load turns "we think nothing is affected" into something the log
				// answers on the next run.
				const float authored_flicker = node.at("flicker").get<float>();
				const float bounded_flicker = std::clamp(authored_flicker, 0.0f, flame_flicker_max);
				if (bounded_flicker != authored_flicker)
				{
					log::warning("light emitter {} authors flicker {} - clamped to {}", owner_id, authored_flicker,
					             bounded_flicker);
				}
				light.flicker = bounded_flicker;
			}
			// EVERY KEY BELOW IS OPTIONAL, and its absence must reproduce exactly what shipped before it existed -
			// the file holds a lot of hand-placed lamps and none of them should need re-authoring to keep working.
			const auto optional_float = [&node](const char* key, float fallback)
			{
				return node.contains(key) && !node.at(key).is_null() ? node.at(key).get<float>() : fallback;
			};
			// the cone. 360 degrees is "throws everywhere", i.e. the bare flame every existing entry authors
			light.cone_degrees = std::clamp(optional_float("cone_degrees", light.cone_degrees), 1.0f, 360.0f);
			// UNBOUNDED ON PURPOSE, and the only OPTIONAL key here that is: a bearing has no out-of-range value to
			// reject. Wrapping it into 0..360 would be pointless too - both consumers are already wrap-invariant
			// (the pool draw takes cos/sin of it, and the shadow claim folds the difference through
			// std::remainder), and the sway added in gather_object_lights deliberately drifts past either end. So
			// leave it alone rather than "fixing" it for symmetry with the clamped keys around it.
			light.cone_facing_degrees = optional_float("cone_facing_degrees", light.cone_facing_degrees);
			light.cone_softness = std::clamp(optional_float("cone_softness", light.cone_softness), 0.0f, 1.0f);
			// A CONED FITTING SAYS SO AT LOAD, because a cone is the one authored value whose effect is easy to
			// mistake for a bug. It throws light over part of the ground and leaves the rest dark, so the first
			// report is "this lamp's light is missing on one side" rather than "this lamp is aimed" - and the data
			// that decides it lives compressed inside tiles.hba, where it cannot be read to check. One line naming
			// the fitting and its bearing turns that into a lookup.
			if (light.cone_degrees < 360.0f)
			{
				log::info("light emitter {} is CONED: {} degrees facing {}, softness {}", owner_id,
				          light.cone_degrees, light.cone_facing_degrees, light.cone_softness);
			}
			// the halo around the source, separate from the pool it throws
			light.halo_radius = std::max(0.0f, optional_float("halo_radius", light.halo_radius));
			if (node.contains("halo_tint") && !node.at("halo_tint").is_null())
			{
				const auto& halo = node.at("halo_tint");
				light.halo_tint = color{halo.at(0).get<std::uint8_t>(), halo.at(1).get<std::uint8_t>(),
				                        halo.at(2).get<std::uint8_t>(), 255};
				light.halo_tint_authored = true;
			}
			// the flame's restlessness: `flicker` (above) varies how bright it burns, this varies where it throws
			light.flicker_sway_degrees =
				std::max(0.0f, optional_float("flicker_sway_degrees", light.flicker_sway_degrees));
			light.flicker_seconds = std::max(0.02f, optional_float("flicker_seconds", light.flicker_seconds));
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
