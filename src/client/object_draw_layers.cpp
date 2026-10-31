#include "object_draw_layers.h"

#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING
#include "dev_directory.h"

#include "shared/util/config.h" // write_authored_json_atomic

#include <fstream>
#include <iterator>
#include <system_error>
#endif

namespace hb::client::object_draw_layers
{

	namespace
	{
		// index = display id; an empty slot is an unlisted id
		using id_table = std::vector<std::optional<draw_layer>>;

		constexpr std::string_view key_layers = "layers";
		constexpr std::string_view key_display_id = "display_id";
		constexpr std::string_view key_ids = "ids";
		constexpr std::string_view key_layer = "layer";
		constexpr std::size_t range_size = 2; // "ids" is [first, last], both inclusive

		// every key an entry may carry; any other is reported (once per name) as a likely typo
		constexpr std::array<std::string_view, 3> known_keys{key_display_id, key_ids, key_layer};

		struct table
		{
			id_table merged; // what layer_of() reads: the archive with the overlay laid on top
#ifdef DEF_CLAUDE_TESTING
			id_table archive;            // the archive's entries alone, so an id set back to it leaves the overlay
			id_table overlay;            // the overlay file's own entries, rewritten by a save
			bool overlay_failed = false; // the file exists but did not parse: a save would destroy it
			std::filesystem::path overlay_path;
#endif
		};

		table& store()
		{
			static table data;
			return data;
		}

		std::uint16_t parse_id(const nlohmann::json& node)
		{
			if (!node.is_number_integer())
			{
				throw std::runtime_error("a display id must be an integer");
			}
			const std::int64_t id = node.get<std::int64_t>();
			if (id <= 0 || id > std::numeric_limits<std::uint16_t>::max())
			{
				throw std::runtime_error("display id " + std::to_string(id) + " is out of range");
			}
			return static_cast<std::uint16_t>(id);
		}

		draw_layer parse_layer(const nlohmann::json& node)
		{
			if (node.is_string() && node.get<std::string>() == ground_name)
			{
				return draw_layer::ground;
			}
			if (node.is_string() && node.get<std::string>() == sorted_name)
			{
				return draw_layer::sorted;
			}
			throw std::runtime_error("layer must be \"ground\" or \"sorted\"");
		}

		void assign(id_table& ids, std::uint16_t first, std::uint16_t last, draw_layer layer)
		{
			if (ids.size() <= last)
			{
				ids.resize(static_cast<std::size_t>(last) + 1);
			}
			for (std::size_t id = first; id <= last; ++id)
			{
				ids[id] = layer;
			}
		}

		// One "layers" element: {"display_id": n, "layer": ...} or {"ids": [first, last], "layer": ...}. A later
		// element replaces an earlier one per id.
		void parse_element(const nlohmann::json& node, id_table& ids, std::set<std::string>& unknown_keys)
		{
			if (!node.is_object())
			{
				throw std::runtime_error("an entry must be an object");
			}
			for (const auto& item : node.items())
			{
				if (std::ranges::find(known_keys, item.key()) == known_keys.end())
				{
					unknown_keys.insert(item.key());
				}
			}
			const bool single = node.contains(std::string(key_display_id));
			if (single == node.contains(std::string(key_ids)))
			{
				throw std::runtime_error("an entry names exactly one of display_id and ids");
			}
			const draw_layer layer = parse_layer(node.at(std::string(key_layer)));
			if (single)
			{
				const std::uint16_t id = parse_id(node.at(std::string(key_display_id)));
				assign(ids, id, id, layer);
				return;
			}
			const nlohmann::json& range = node.at(std::string(key_ids));
			if (!range.is_array() || range.size() != range_size)
			{
				throw std::runtime_error("ids must be [first, last]");
			}
			const std::uint16_t first = parse_id(range[0]);
			const std::uint16_t last = parse_id(range[1]);
			if (first > last)
			{
				throw std::runtime_error("ids [" + std::to_string(first) + ", " + std::to_string(last) + "] is reversed");
			}
			assign(ids, first, last, layer);
		}

		id_table parse_document(std::span<const std::uint8_t> bytes)
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			id_table ids;
			std::set<std::string> unknown_keys;
			const nlohmann::json& layers = document.at(std::string(key_layers));
			if (!layers.is_array())
			{
				throw std::runtime_error("layers must be an array"); // the callers log it and every object sorts
			}
			for (const nlohmann::json& node : layers)
			{
				parse_element(node, ids, unknown_keys);
			}
			for (const std::string& key : unknown_keys)
			{
				log::warning("object draw layers: unknown key '{}' ignored (a typo?)", key);
			}
			return ids;
		}

		std::size_t count_ground(const id_table& ids)
		{
			return static_cast<std::size_t>(std::ranges::count(ids, std::optional<draw_layer>{draw_layer::ground}));
		}

#ifdef DEF_CLAUDE_TESTING
		// Lays the overlay file over the archive table into `merged`. False (merged = the archive) when malformed; a
		// missing file is simply no overlay.
		bool apply_overlay(table& data)
		{
			data.merged = data.archive;
			data.overlay.clear();
			data.overlay_failed = false;
			std::error_code exists_error;
			if (data.overlay_path.empty() || !std::filesystem::exists(data.overlay_path, exists_error))
			{
				return true;
			}
			std::ifstream file(data.overlay_path, std::ios::binary);
			const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file),
			                                      std::istreambuf_iterator<char>()};
			try
			{
				id_table overlay = parse_document(bytes);
				if (data.merged.size() < overlay.size())
				{
					data.merged.resize(overlay.size());
				}
				for (std::size_t id = 0; id < overlay.size(); ++id)
				{
					if (overlay[id].has_value())
					{
						data.merged[id] = overlay[id];
					}
				}
				data.overlay = std::move(overlay);
				log::info("object draw layers: local overlay {} applied", data.overlay_path.string());
				return true;
			}
			catch (const std::exception& error)
			{
				log::error("object draw layers: local overlay {} ignored: {}", data.overlay_path.string(), error.what());
				data.overlay_failed = true;
				return false;
			}
		}

		std::string_view name_of(draw_layer layer)
		{
			return layer == draw_layer::ground ? ground_name : sorted_name;
		}

		draw_layer archive_layer_of(const table& data, std::uint16_t display_id)
		{
			return display_id < data.archive.size() && data.archive[display_id].has_value() ? *data.archive[display_id]
			                                                                                : draw_layer::sorted;
		}

		bool write_overlay(const table& data, const id_table& overlay, std::string& error)
		{
			nlohmann::ordered_json layers = nlohmann::ordered_json::array();
			for (std::size_t id = 0; id < overlay.size(); ++id)
			{
				if (overlay[id].has_value())
				{
					nlohmann::ordered_json entry;
					entry[std::string(key_display_id)] = id;
					entry[std::string(key_layer)] = std::string(name_of(*overlay[id]));
					layers.push_back(std::move(entry));
				}
			}
			nlohmann::ordered_json document;
			document[std::string(key_layers)] = std::move(layers);
			ensure_parent_directory(data.overlay_path);
			return hb::shared::config::write_authored_json_atomic(data.overlay_path, document, error);
		}
#endif
	} // namespace

	bool load(std::span<const std::uint8_t> bytes)
	{
		table& data = store();
		data.merged.clear();
		id_table archive;
		bool loaded = false;
		if (bytes.empty())
		{
			log::error("object draw layers: no object_draw_layers.json data in the archive set - every object sorts");
		}
		else
		{
			try
			{
				archive = parse_document(bytes);
				loaded = true;
			}
			catch (const std::exception& error)
			{
				log::error("object draw layers parse failed: {}", error.what());
				archive.clear();
			}
		}
#ifdef DEF_CLAUDE_TESTING
		data.archive = std::move(archive);
		static_cast<void>(apply_overlay(data)); // the overlay applies even when the archive's entry failed
#else
		data.merged = std::move(archive);
#endif
		log::info("object draw layers loaded: {} ground object type(s)", count_ground(data.merged));
		return loaded;
	}

	draw_layer layer_of(std::uint16_t display_id)
	{
		const id_table& ids = store().merged;
		return display_id < ids.size() && ids[display_id].has_value() ? *ids[display_id] : draw_layer::sorted;
	}

	bool is_ground(std::uint16_t display_id)
	{
		return layer_of(display_id) == draw_layer::ground;
	}

#ifdef DEF_CLAUDE_TESTING
	void set_local_overlay_path(std::filesystem::path path)
	{
		store().overlay_path = std::move(path);
	}

	bool set_and_save(std::uint16_t display_id, draw_layer layer, std::string& error)
	{
		table& data = store();
		if (data.overlay_path.empty())
		{
			error = "no overlay path";
			return false;
		}
		if (data.overlay_failed)
		{
			error = "the local file did not load; fix or remove it first";
			return false;
		}
		// the file is written first, so a failed save leaves the live table as the file still has it
		id_table overlay = data.overlay;
		if (overlay.size() <= display_id)
		{
			overlay.resize(static_cast<std::size_t>(display_id) + 1);
		}
		if (layer == archive_layer_of(data, display_id))
		{
			overlay[display_id].reset(); // back to the archive's layer: nothing left to merge
		}
		else
		{
			overlay[display_id] = layer;
		}
		if (!write_overlay(data, overlay, error))
		{
			return false;
		}
		data.overlay = std::move(overlay);
		if (data.merged.size() <= display_id)
		{
			data.merged.resize(static_cast<std::size_t>(display_id) + 1);
		}
		data.merged[display_id] = layer;
		return true;
	}

	bool overlay_sets(std::uint16_t display_id)
	{
		const id_table& overlay = store().overlay;
		return display_id < overlay.size() && overlay[display_id].has_value();
	}
#endif
} // namespace hb::client::object_draw_layers
