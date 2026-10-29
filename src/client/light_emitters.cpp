#include "light_emitters.h"
#include "client_config.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace hb::client::light_emitters
{
	// This file implements free functions only; the store and the parse helpers have no class to belong to.
	namespace
	{
		// The keys each level of the file may carry; anything else is warned about, never fatal.
		constexpr auto document_keys = std::to_array<std::string_view>({"light_emitters", "comment"});
		constexpr auto entry_keys =
			std::to_array<std::string_view>({"object_id", "tile_id", "map", "tile_x", "tile_y", "lights", "comment"});
		constexpr auto required_light_keys = std::to_array<std::string_view>(
			{"x", "y", "ambient_x", "ambient_y", "ambient_x_width", "ambient_y_height", "brightness"});
		// glow_rows is phase 4 (window glow): read past without a warning, not applied yet
		constexpr auto optional_light_keys = std::to_array<std::string_view>(
			{"tint", "flicker", "cone_degrees", "cone_facing_degrees", "cone_softness", "halo_radius", "halo_tint",
			 "flicker_sway_degrees", "flicker_seconds", "frames", "casts_shadows", "hidden_by_sprites", "depth_row",
			 "pool_brightness", "pool_rim", "glow_rows", "comment"});
		constexpr std::string_view frame_index_key = "frame";
		constexpr std::string_view frames_key = "frames";
		// a map cell index is never negative, and no map is wider than a 16-bit tile count
		constexpr std::int64_t tile_coordinate_max = std::numeric_limits<std::uint16_t>::max();

		emitter_store& store()
		{
			static emitter_store data;
			return data;
		}

		std::uint32_t& generation_counter()
		{
			static std::uint32_t counter = 0;
			return counter;
		}

		template <std::size_t count>
		bool is_one_of(const std::array<std::string_view, count>& keys, std::string_view key)
		{
			return std::ranges::find(keys, key) != keys.end();
		}

		// Collects every warning of one load: logged as it happens (the data lives inside tiles.hba, so the log is
		// the only place a skipped entry shows) and kept for the bridge reply.
		struct load_context
		{
			load_report& report;

			void warn(std::string text) const
			{
				log::warning("light emitters: {}", text);
				report.warnings.push_back(std::move(text));
			}
		};

		bool is_present(const nlohmann::json& node, std::string_view key)
		{
			const auto found = node.find(key);
			return found != node.end() && !found->is_null();
		}

		// An integer in [low, high]: a float, a string or an out-of-range value is refused rather than wrapped.
		bool read_ranged_integer(const nlohmann::json& node, std::string_view key, std::int64_t low, std::int64_t high,
		                         std::int64_t& out)
		{
			const auto found = node.find(key);
			if (found == node.end() || !found->is_number_integer())
			{
				return false;
			}
			// an unsigned past the signed range is out of range anyway; checked before the signed read can wrap it
			if (found->is_number_unsigned() && found->get<std::uint64_t>() > static_cast<std::uint64_t>(high))
			{
				return false;
			}
			const auto value = found->get<std::int64_t>();
			if (value < low || value > high)
			{
				return false;
			}
			out = value;
			return true;
		}

		template <std::size_t count>
		void warn_unknown_keys(const nlohmann::json& node, const std::array<std::string_view, count>& known,
		                       std::string_view where, const load_context& context)
		{
			for (const auto& [key, value] : node.items())
			{
				if (!is_one_of(known, key))
				{
					context.warn(std::format("{}: unknown key '{}' ignored", where, key));
				}
			}
		}

		void warn_unknown_light_keys(const nlohmann::json& node, std::string_view where, const load_context& context,
		                             bool allow_frame_index)
		{
			for (const auto& [key, value] : node.items())
			{
				const bool known = is_one_of(required_light_keys, key) || is_one_of(optional_light_keys, key)
				                   || (allow_frame_index && key == frame_index_key);
				if (!known)
				{
					context.warn(std::format("{}: unknown key '{}' ignored", where, key));
				}
			}
		}

		// An authored [r, g, b] array as an opaque colour.
		color parse_tint(const nlohmann::json& rgb)
		{
			return color{rgb.at(0).get<std::uint8_t>(), rgb.at(1).get<std::uint8_t>(), rgb.at(2).get<std::uint8_t>(),
			             authored_tint_alpha};
		}

		// One light from a node that holds every required key; throws nlohmann::json::exception on a wrong type.
		light_source_def parse_light(const nlohmann::json& node, std::string_view where, const load_context& context)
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
			if (is_present(node, "tint"))
			{
				light.tint = parse_tint(node.at("tint"));
			}
			if (is_present(node, "flicker"))
			{
				// clamped to flame_flicker_max, and it SAYS SO
				const float authored_flicker = node.at("flicker").get<float>();
				const float bounded_flicker = std::clamp(authored_flicker, 0.0f, flame_flicker_max);
				if (bounded_flicker != authored_flicker)
				{
					context.warn(std::format("{}: flicker {} clamped to {}", where, authored_flicker, bounded_flicker));
				}
				light.flicker = bounded_flicker;
			}
			// every key below is OPTIONAL; its absence reproduces exactly what shipped before it existed
			const auto optional_float = [&node](std::string_view key, float fallback)
			{
				return is_present(node, key) ? node.at(key).get<float>() : fallback;
			};
			const auto optional_bool = [&node](std::string_view key, bool fallback)
			{
				return is_present(node, key) ? node.at(key).get<bool>() : fallback;
			};
			light.cone_degrees =
				std::clamp(optional_float("cone_degrees", light.cone_degrees), cone_degrees_min, cone_degrees_full);
			// unbounded on purpose: a bearing has no out-of-range value, and both consumers are wrap-invariant
			light.cone_facing_degrees = optional_float("cone_facing_degrees", light.cone_facing_degrees);
			light.cone_softness = std::clamp(optional_float("cone_softness", light.cone_softness), 0.0f, 1.0f);
			light.halo_radius = std::max(0.0f, optional_float("halo_radius", light.halo_radius));
			if (is_present(node, "halo_tint"))
			{
				light.halo_tint = parse_tint(node.at("halo_tint"));
				light.halo_tint_authored = true;
			}
			light.flicker_sway_degrees =
				std::max(0.0f, optional_float("flicker_sway_degrees", light.flicker_sway_degrees));
			light.flicker_seconds =
				std::max(flicker_seconds_min, optional_float("flicker_seconds", light.flicker_seconds));
			// the pool follows the flame unless authored apart, under the same cost bound
			light.pool_brightness = std::min(optional_float("pool_brightness", light.brightness), flame_brightness_max);
			light.pool_rim = optional_bool("pool_rim", light.pool_rim);
			light.casts_shadows = optional_bool("casts_shadows", light.casts_shadows);
			light.hidden_by_sprites = optional_bool("hidden_by_sprites", light.hidden_by_sprites);
			if (is_present(node, "depth_row"))
			{
				light.depth_row = node.at("depth_row").get<int>();
			}
			return light;
		}

		// The `frames` table: each override is the light as written with that frame's keys replaced.
		void parse_frames(const nlohmann::json& node, std::string_view where, const load_context& context,
		                  authored_light& out)
		{
			const nlohmann::json& overrides = node.at(frames_key);
			if (!overrides.is_array())
			{
				context.warn(std::format("{}: 'frames' is not an array - ignored", where));
				return;
			}
			for (const nlohmann::json& entry : overrides)
			{
				std::int64_t frame = 0;
				if (!entry.is_object() || !read_ranged_integer(entry, frame_index_key, 0, frame_override_max, frame))
				{
					context.warn(std::format("{}: a frames entry needs an integer 'frame' in 0..{} - skipped", where,
					                         frame_override_max));
					continue;
				}
				const std::string frame_where = std::format("{} frame {}", where, frame);
				warn_unknown_light_keys(entry, frame_where, context, true);
				nlohmann::json merged = node;
				for (const auto& [key, value] : entry.items())
				{
					if (key != frame_index_key && key != frames_key)
					{
						merged[key] = value;
					}
				}
				try
				{
					const light_source_def resolved = parse_light(merged, frame_where, context);
					const auto index = static_cast<std::size_t>(frame);
					if (out.frames.size() <= index)
					{
						out.frames.resize(index + 1, out.light);
					}
					out.frames[index] = resolved;
				}
				catch (const nlohmann::json::exception& error)
				{
					context.warn(std::format("{}: {} - override skipped", frame_where, error.what()));
				}
			}
		}

		// One light node, or nothing (with a warning) when it lacks a required key or holds a wrong type.
		bool parse_authored_light(const nlohmann::json& node, std::string_view where, bool takes_depth_row,
		                          const load_context& context, authored_light& out)
		{
			if (!node.is_object())
			{
				context.warn(std::format("{}: not an object - skipped", where));
				return false;
			}
			for (const std::string_view key : required_light_keys)
			{
				if (!is_present(node, key))
				{
					context.warn(std::format("{}: lacks required key '{}' - skipped", where, key));
					return false;
				}
			}
			warn_unknown_light_keys(node, where, context, false);
			try
			{
				out.light = parse_light(node, where, context);
			}
			catch (const nlohmann::json::exception& error)
			{
				context.warn(std::format("{}: {} - skipped", where, error.what()));
				return false;
			}
			if (out.light.depth_row && !takes_depth_row)
			{
				context.warn(std::format("{}: depth_row applies to tile and map lights only - ignored", where));
				out.light.depth_row.reset();
			}
			if (is_present(node, frames_key))
			{
				parse_frames(node, where, context, out);
				// an override is parsed from the whole node, so it re-reads the depth_row just refused above
				if (!takes_depth_row)
				{
					for (light_source_def& frame : out.frames)
					{
						frame.depth_row.reset();
					}
				}
			}
			return true;
		}

		// How an entry is keyed (plans/completed/tile_lighting.md sect. 3, decision 10).
		enum class entry_key
		{
			object,
			tile,
			map_spot,
		};

		struct entry_identity
		{
			entry_key key = entry_key::object;
			std::uint16_t id = 0;
			std::string map;
			int tile_x = 0;
			int tile_y = 0;
			std::string label;
		};

		// Exactly one of object_id / tile_id / map, each in range; false (with a warning) otherwise.
		bool identify_entry(const nlohmann::json& entry, std::size_t index, const load_context& context,
		                    entry_identity& out)
		{
			const bool has_object = entry.contains("object_id");
			const bool has_tile = entry.contains("tile_id");
			const bool has_map = entry.contains("map");
			const std::string where = std::format("entry {}", index);
			if (static_cast<int>(has_object) + static_cast<int>(has_tile) + static_cast<int>(has_map) != 1)
			{
				context.warn(std::format("{}: needs exactly one of object_id, tile_id or map - skipped", where));
				return false;
			}
			std::int64_t value = 0;
			if (has_map)
			{
				std::int64_t tile_x = 0;
				std::int64_t tile_y = 0;
				const nlohmann::json& name = entry.at("map");
				if (!name.is_string() || name.get<std::string>().empty()
				    || !read_ranged_integer(entry, "tile_x", 0, tile_coordinate_max, tile_x)
				    || !read_ranged_integer(entry, "tile_y", 0, tile_coordinate_max, tile_y))
				{
					context.warn(std::format("{}: a map entry needs a map name and integer tile_x, tile_y in 0..{} "
					                         "- skipped",
					                         where, tile_coordinate_max));
					return false;
				}
				out.key = entry_key::map_spot;
				out.map = name.get<std::string>();
				out.tile_x = static_cast<int>(tile_x);
				out.tile_y = static_cast<int>(tile_y);
				out.label = std::format("map {} ({},{})", out.map, out.tile_x, out.tile_y);
				return true;
			}
			const std::string_view id_key = has_object ? "object_id" : "tile_id";
			if (!read_ranged_integer(entry, id_key, 0, std::numeric_limits<std::uint16_t>::max(), value))
			{
				context.warn(std::format("{}: {} must be an integer in 0..{} - skipped", where, id_key,
				                         std::numeric_limits<std::uint16_t>::max()));
				return false;
			}
			if (entry.contains("tile_x") || entry.contains("tile_y"))
			{
				context.warn(std::format("{}: tile_x / tile_y belong to map entries - ignored", where));
			}
			out.key = has_object ? entry_key::object : entry_key::tile;
			out.id = static_cast<std::uint16_t>(value);
			out.label = std::format("{} {}", has_object ? "object" : "tile", out.id);
			return true;
		}

		// Files one parsed entry into `data`; a duplicate key keeps the first and says so.
		void file_entry(entry_identity identity, object_lights lights, emitter_store& data, const load_context& context)
		{
			if (identity.key == entry_key::map_spot)
			{
				std::vector<map_spot>& spots = data.by_map[identity.map];
				const bool duplicate = std::ranges::any_of(spots, [&identity](const map_spot& spot)
				{
					return spot.tile_x == identity.tile_x && spot.tile_y == identity.tile_y;
				});
				if (duplicate)
				{
					context.warn(std::format("{}: duplicate key - the first entry is kept", identity.label));
					++context.report.skipped;
					return;
				}
				spots.push_back(map_spot{identity.tile_x, identity.tile_y, std::move(lights)});
				return;
			}
			auto& table = identity.key == entry_key::tile ? data.by_tile_id : data.by_display_id;
			if (!table.emplace(identity.id, std::move(lights)).second)
			{
				context.warn(std::format("{}: duplicate key - the first entry is kept", identity.label));
				++context.report.skipped;
			}
		}

		// Fills `data` from a parsed document; false only when the document has no light_emitters array.
		bool populate(const nlohmann::json& document, emitter_store& data, const load_context& context)
		{
			if (!document.is_object() || !document.contains("light_emitters") || !document.at("light_emitters").is_array())
			{
				context.report.error = "no 'light_emitters' array";
				return false;
			}
			warn_unknown_keys(document, document_keys, "document", context);
			std::size_t index = 0;
			for (const nlohmann::json& entry : document.at("light_emitters"))
			{
				const std::size_t entry_index = index++;
				entry_identity identity;
				if (!entry.is_object() || !identify_entry(entry, entry_index, context, identity))
				{
					if (!entry.is_object())
					{
						context.warn(std::format("entry {}: not an object - skipped", entry_index));
					}
					++context.report.skipped;
					continue;
				}
				warn_unknown_keys(entry, entry_keys, identity.label, context);
				if (!entry.contains("lights") || !entry.at("lights").is_array())
				{
					context.warn(std::format("{}: needs a 'lights' array - skipped", identity.label));
					++context.report.skipped;
					continue;
				}
				object_lights lights;
				lights.display_id = identity.id;
				const bool takes_depth_row = identity.key != entry_key::object;
				std::size_t light_index = 0;
				for (const nlohmann::json& light_node : entry.at("lights"))
				{
					const std::string where = std::format("{} light {}", identity.label, light_index++);
					authored_light light;
					if (parse_authored_light(light_node, where, takes_depth_row, context, light))
					{
						lights.sources.push_back(std::move(light));
					}
					else
					{
						++context.report.skipped;
					}
				}
				// only an AUTHORED empty map spot means "off here"; an entry whose every light failed is skipped, so a
				// typo can never darken a cell
				if (lights.sources.empty() && !entry.at("lights").empty())
				{
					context.warn(std::format("{}: every light was malformed - entry skipped", identity.label));
					++context.report.skipped;
					continue;
				}
				if (lights.sources.empty() && identity.key != entry_key::map_spot)
				{
					continue; // an object or tile entry authored with no lights lights nothing
				}
				context.report.lights += lights.sources.size();
				file_entry(std::move(identity), std::move(lights), data, context);
			}
			if (!data.by_tile_id.empty())
			{
				data.lit_tiles.assign(tile_id_count, 0);
				for (const auto& [tile_id, lights] : data.by_tile_id)
				{
					data.lit_tiles[tile_id] = 1;
				}
			}
			for (const auto& [map_name, spots] : data.by_map)
			{
				context.report.map_spots += spots.size();
			}
			context.report.objects = data.by_display_id.size();
			context.report.tiles = data.by_tile_id.size();
			return true;
		}

	} // namespace

	load_report load(std::span<const std::uint8_t> bytes, std::string_view source_label)
	{
		load_report report;
		report.source = std::string(source_label);
		const load_context context{report};
		if (bytes.empty())
		{
			report.error = "no light_emitters.json data";
			log::error("light emitters: {} from {}", report.error, source_label);
			return report;
		}
		emitter_store fresh;
		try
		{
			if (!populate(client_config::parse_with_comments(bytes.begin(), bytes.end()), fresh, context))
			{
				log::error("light emitters: {} in {} - the previous lights are kept", report.error, source_label);
				return report;
			}
		}
		catch (const std::exception& error)
		{
			report.error = error.what();
			log::error("light emitters parse failed ({}): {} - the previous lights are kept", source_label,
			           error.what());
			return report;
		}
		store() = std::move(fresh);
		++generation_counter();
		report.ok = true;
		log::info("light emitters loaded: {} light(s) on {} object(s) + {} tile(s) + {} map spot(s) from {}",
		          report.lights, report.objects, report.tiles, report.map_spots, source_label);
		return report;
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

	std::span<const std::uint8_t> lit_tile_flags()
	{
		return store().lit_tiles;
	}

	std::span<const map_spot> spots_on(std::string_view map_name)
	{
		const emitter_store& data = store();
		const auto found = data.by_map.find(std::string(map_name));
		return found != data.by_map.end() ? std::span<const map_spot>{found->second} : std::span<const map_spot>{};
	}

	std::uint32_t generation()
	{
		return generation_counter();
	}

} // namespace hb::client::light_emitters
