#include "object_shadows.h"

#include "client_config.h"

#include "shared/util/config.h" // dump_authored_json
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>
#include <stdexcept>
#include <system_error>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING
#include <fstream>
#include <iterator>
#endif

namespace hb::client::object_shadows
{

	namespace
	{
		// index = display id; an empty slot is an unlisted id
		using id_table = std::vector<std::optional<caster>>;

		// A range entry is [first, last], both inclusive.
		constexpr std::size_t range_size = 2;

		// Every key an entry object may carry; any other is reported (once per name) as a likely typo.
		constexpr std::array<std::string_view, 10> known_keys{
			"display_id", "ids", "casts", "contact_row", "crop_top", "offset_x", "offset_y", "length", "squash",
			"strength"};

		struct table
		{
			id_table archive; // the archive's entries alone, so an overlay reload starts clean
			id_table merged;  // what find() reads: the archive with the overlay laid on top
#ifdef DEF_CLAUDE_TESTING
			id_table overlay; // the overlay file's own entries, kept so a save rewrites them
			std::set<std::uint16_t> edited; // ids the editor changed since the last load, reload or save
			bool overlay_failed = false;    // the overlay file exists but could not be read: a save would destroy it
			std::filesystem::path overlay_path;
			std::uint64_t revision = 0;
#endif
		};

		table& store()
		{
			static table data;
			return data;
		}

		std::int64_t parse_integer(const nlohmann::json& node, std::string_view key)
		{
			if (!node.is_number_integer())
			{
				throw std::runtime_error(std::string(key) + " must be an integer");
			}
			return node.get<std::int64_t>();
		}

		std::uint16_t parse_id(const nlohmann::json& node)
		{
			const std::int64_t id = parse_integer(node, "display id");
			if (id < 0 || id > std::numeric_limits<std::uint16_t>::max())
			{
				throw std::runtime_error("display id " + std::to_string(id) + " is out of range");
			}
			return static_cast<std::uint16_t>(id);
		}

		std::pair<std::uint16_t, std::uint16_t> parse_range(const nlohmann::json& node)
		{
			if (!node.is_array() || node.size() != range_size)
			{
				throw std::runtime_error("a range must be [first, last]");
			}
			const std::uint16_t first = parse_id(node[0]);
			const std::uint16_t last = parse_id(node[1]);
			if (first > last)
			{
				throw std::runtime_error("range [" + std::to_string(first) + ", " + std::to_string(last)
				                         + "] is reversed");
			}
			return {first, last};
		}

		int parse_row(const nlohmann::json& node, std::string_view knob)
		{
			const std::int64_t row = parse_integer(node, knob);
			if (row < 0 || row > std::numeric_limits<std::uint16_t>::max())
			{
				throw std::runtime_error(std::string(knob) + " is out of range"); // a frame is at most u16 rows
			}
			return static_cast<int>(row);
		}

		int parse_offset(const nlohmann::json& node, std::string_view knob)
		{
			const std::int64_t offset = parse_integer(node, knob);
			if (offset < -max_offset || offset > max_offset)
			{
				throw std::runtime_error(std::string(knob) + " is out of range");
			}
			return static_cast<int>(offset);
		}

		float parse_scale(const nlohmann::json& node, std::string_view knob, bool zero_allowed, float maximum)
		{
			if (!node.is_number())
			{
				throw std::runtime_error(std::string(knob) + " must be a number");
			}
			const float value = node.get<float>();
			if (value < 0.0f || (!zero_allowed && value == 0.0f) || value > maximum)
			{
				throw std::runtime_error(std::string(knob) + " is out of range");
			}
			return value;
		}

		caster parse_knobs(const nlohmann::json& node)
		{
			caster entry;
			if (node.contains("casts"))
			{
				entry.casts = node.at("casts").get<bool>();
			}
			if (node.contains("contact_row"))
			{
				entry.contact_row = parse_row(node.at("contact_row"), "contact_row");
			}
			if (node.contains("crop_top"))
			{
				entry.crop_top = parse_row(node.at("crop_top"), "crop_top");
			}
			if (node.contains("offset_x"))
			{
				entry.offset_x = parse_offset(node.at("offset_x"), "offset_x");
			}
			if (node.contains("offset_y"))
			{
				entry.offset_y = parse_offset(node.at("offset_y"), "offset_y");
			}
			if (node.contains("length"))
			{
				entry.length = parse_scale(node.at("length"), "length", false, max_length);
			}
			if (node.contains("squash"))
			{
				entry.squash = parse_scale(node.at("squash"), "squash", false, max_squash);
			}
			if (node.contains("strength"))
			{
				entry.strength = parse_scale(node.at("strength"), "strength", true, max_strength);
			}
			return entry;
		}

		void assign(id_table& ids, std::uint16_t first, std::uint16_t last, const caster& entry)
		{
			if (ids.size() <= last)
			{
				ids.resize(static_cast<std::size_t>(last) + 1);
			}
			for (std::size_t id = first; id <= last; ++id)
			{
				ids[id] = entry;
			}
		}

		// One "casters" element: an id, a [first, last] range, or an object naming "display_id" or "ids" plus knobs.
		// A later element replaces an earlier one per id.
		void parse_element(const nlohmann::json& node, id_table& ids, std::set<std::string>& unknown_keys)
		{
			if (node.is_number_integer())
			{
				const std::uint16_t id = parse_id(node);
				assign(ids, id, id, caster{});
				return;
			}
			if (node.is_array())
			{
				const auto [first, last] = parse_range(node);
				assign(ids, first, last, caster{});
				return;
			}
			if (!node.is_object())
			{
				throw std::runtime_error("a caster must be an id, a [first, last] range or an object");
			}
			for (const auto& item : node.items())
			{
				if (std::ranges::find(known_keys, item.key()) == known_keys.end())
				{
					unknown_keys.insert(item.key());
				}
			}
			if (node.contains("display_id") && node.contains("ids"))
			{
				throw std::runtime_error("an entry names both display_id and ids");
			}
			const caster entry = parse_knobs(node);
			if (node.contains("display_id"))
			{
				const std::uint16_t id = parse_id(node.at("display_id"));
				assign(ids, id, id, entry);
				return;
			}
			const auto [first, last] = parse_range(node.at("ids"));
			assign(ids, first, last, entry);
		}

		id_table parse_document(std::span<const std::uint8_t> bytes)
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			id_table ids;
			std::set<std::string> unknown_keys;
			for (const auto& node : document.at("casters"))
			{
				parse_element(node, ids, unknown_keys);
			}
			for (const std::string& key : unknown_keys)
			{
				log::warning("object shadows: unknown key '{}' ignored (a typo?)", key);
			}
			return ids;
		}

		std::size_t count_casting(const id_table& ids)
		{
			std::size_t count = 0;
			for (const std::optional<caster>& entry : ids)
			{
				if (entry.has_value() && entry->casts)
				{
					++count;
				}
			}
			return count;
		}

#ifdef DEF_CLAUDE_TESTING
		// Lays the overlay file over the archive table into `merged`. False (merged = the archive) when malformed;
		// a missing file is simply no overlay.
		bool apply_overlay(table& data)
		{
			data.merged = data.archive;
			data.overlay.clear();
			data.edited.clear();
			data.overlay_failed = false;
			++data.revision;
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
				log::info("object shadows: local overlay {} applied", data.overlay_path.string());
				return true;
			}
			catch (const std::exception& error)
			{
				log::error("object shadows: local overlay {} ignored: {}", data.overlay_path.string(), error.what());
				data.overlay_failed = true;
				return false;
			}
		}
#endif
	} // namespace

	bool load(std::span<const std::uint8_t> bytes)
	{
		table& data = store();
		data.archive.clear();
		data.merged.clear();
#ifdef DEF_CLAUDE_TESTING
		++data.revision; // every path below changes what find() answers, the failures included
#endif
		if (bytes.empty())
		{
			log::error("object shadows: no object_shadows.json data in the archive set - no object casts a shadow");
			return false;
		}
		try
		{
			data.archive = parse_document(bytes);
		}
		catch (const std::exception& error)
		{
			log::error("object shadows parse failed: {}", error.what());
			data.archive.clear();
			return false;
		}
#ifdef DEF_CLAUDE_TESTING
		static_cast<void>(apply_overlay(data));
#else
		data.merged = data.archive;
#endif
		log::info("object shadows loaded: {} caster(s)", count_casting(data.merged));
		return true;
	}

	const caster* find(std::uint16_t display_id)
	{
		const id_table& ids = store().merged;
		if (display_id >= ids.size() || !ids[display_id].has_value())
		{
			return nullptr;
		}
		return &*ids[display_id];
	}

	bool casts(std::uint16_t display_id)
	{
		const caster* entry = find(display_id);
		return entry != nullptr && entry->casts;
	}

	shadow_projection shaped(const caster& entry, const shadow_projection& light)
	{
		return shadow_projection{light.x_per_height * entry.length, light.y_per_height * entry.length * entry.squash,
		                         light.strength * entry.strength};
	}

	shadow_bake_knobs bake_knobs_of(const caster& entry)
	{
		return shadow_bake_knobs{entry.contact_row, entry.crop_top};
	}

#ifdef DEF_CLAUDE_TESTING
	void set_local_overlay_path(std::filesystem::path path)
	{
		store().overlay_path = std::move(path);
	}

	bool reload()
	{
		return apply_overlay(store());
	}

	std::uint64_t revision()
	{
		return store().revision;
	}

	void set_session_edit(std::uint16_t display_id, const caster& entry)
	{
		table& data = store();
		if (data.merged.size() <= display_id)
		{
			data.merged.resize(static_cast<std::size_t>(display_id) + 1);
		}
		data.merged[display_id] = entry;
		data.edited.insert(display_id);
		++data.revision;
	}

	std::vector<std::uint16_t> session_edited_ids()
	{
		const std::set<std::uint16_t>& edited = store().edited;
		return std::vector<std::uint16_t>(edited.begin(), edited.end());
	}

	namespace
	{
		// a float widened to double prints as 0.800000011920929; three decimals is finer than any knob step
		constexpr double decimal_scale = 1000.0;
		double tidy(float value)
		{
			return std::round(static_cast<double>(value) * decimal_scale) / decimal_scale;
		}

		nlohmann::json caster_to_json(std::uint16_t display_id, const caster& entry)
		{
			nlohmann::json node = {{"display_id", display_id}, {"casts", entry.casts}};
			if (entry.contact_row.has_value())
			{
				node["contact_row"] = *entry.contact_row;
			}
			if (entry.crop_top.has_value())
			{
				node["crop_top"] = *entry.crop_top;
			}
			node["offset_x"] = entry.offset_x;
			node["offset_y"] = entry.offset_y;
			node["length"] = tidy(entry.length);
			node["squash"] = tidy(entry.squash);
			node["strength"] = tidy(entry.strength);
			return node;
		}
	} // namespace

	bool save_local_overlay(std::string& error)
	{
		table& data = store();
		if (data.overlay_path.empty())
		{
			error = "no overlay path";
			return false;
		}
		if (data.overlay_failed)
		{
			// the file on disk holds entries this session never loaded: writing would replace them with the edits alone
			error = "the local file did not load; fix or remove it first";
			log::error("object shadows: save refused, {} did not load", data.overlay_path.string());
			return false;
		}
		nlohmann::json casters = nlohmann::json::array();
		const std::size_t span = std::max(data.overlay.size(), data.merged.size());
		for (std::size_t id = 0; id < span; ++id)
		{
			const auto display_id = static_cast<std::uint16_t>(id);
			const bool in_overlay = id < data.overlay.size() && data.overlay[id].has_value();
			if (!in_overlay && !data.edited.contains(display_id))
			{
				continue;
			}
			// an edited id carries the merged (edited) knobs; an untouched overlay id keeps its own
			const std::optional<caster>& source =
				data.edited.contains(display_id) ? data.merged[id] : data.overlay[id];
			if (source.has_value())
			{
				casters.push_back(caster_to_json(display_id, *source));
			}
		}
		const nlohmann::json document = {{"casters", casters}};
		std::filesystem::path scratch_path = data.overlay_path;
		scratch_path += ".tmp"; // beside the target, so the rename stays on one volume
		{
			std::ofstream file(scratch_path, std::ios::binary | std::ios::trunc);
			if (!file)
			{
				error = "cannot open " + scratch_path.string();
				return false;
			}
			file << hb::shared::config::dump_authored_json(document) << '\n';
			file.close();
			if (!file)
			{
				error = "write failed for " + scratch_path.string();
				return false;
			}
		}
		std::error_code file_error;
		if (std::filesystem::exists(data.overlay_path, file_error))
		{
			std::filesystem::path backup_path = data.overlay_path;
			backup_path += ".bak"; // the previous file, kept until the next save
			std::filesystem::copy_file(data.overlay_path, backup_path,
			                           std::filesystem::copy_options::overwrite_existing, file_error);
			if (file_error)
			{
				error = "cannot back up " + data.overlay_path.string();
				return false;
			}
		}
		std::filesystem::rename(scratch_path, data.overlay_path, file_error);
		if (file_error)
		{
			error = "cannot replace " + data.overlay_path.string();
			return false;
		}
		if (!apply_overlay(data))
		{
			error = "the saved file did not parse back";
			return false;
		}
		return true;
	}
#endif
} // namespace hb::client::object_shadows
