#include "item_model_library.h"

#include "asset_archives.h"
#include "model_gpu.h" // max_cover_zone
#include "player_model_library.h" // same_skeleton

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <chrono>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace
	{
		using json = nlohmann::json;

		constexpr std::uint32_t zone_bit = 1; // one mask bit per zone id
		constexpr std::size_t band_range_size = 2; // bands: rank -> [min, max]
		constexpr std::size_t max_zone_count = static_cast<std::size_t>(max_cover_zone) + 1;
		constexpr float bake_report_ms = 25.0f; // the mean-luminance pass reports only past this (a costly bake)
		constexpr float channel_max = 255.0f;
		constexpr float white_luma = 1.0f;
		constexpr std::uint32_t underwear_hidden_flag = 1; // hides_underwear_mask: non-zero = the underwear region is hidden
		constexpr std::size_t rgba_bytes = 4;
		constexpr std::size_t alpha_offset = 3;
		constexpr auto kind_names = std::to_array<std::pair<std::string_view, item_kind>>({
			{"rigid", item_kind::rigid},
			{"soft", item_kind::soft},
			{"hybrid", item_kind::hybrid},
			{"cloth", item_kind::cloth},
		});

		template <typename entry_type>
		[[nodiscard]] std::string_view entry_key_of(const entry_type& entry)
		{
			return entry.info.key;
		}

		// A rank as one canonical text: a whole-number text drops its sign and leading zeros ("02" -> "2"), any other
		// text stays as written. Item ranks and band keys both pass through it, so a numeric rank meets its band.
		[[nodiscard]] std::string normal_rank(const std::string& text)
		{
			std::int64_t value = 0;
			const char* end = text.data() + text.size();
			const auto [stop, fault] = std::from_chars(text.data(), end, value);
			return !text.empty() && fault == std::errc() && stop == end ? std::to_string(value) : text;
		}

		[[nodiscard]] std::string text_of(const json& row, std::string_view name)
		{
			const auto found = row.find(std::string(name));
			return found != row.end() && found->is_string() ? found->get<std::string>() : std::string();
		}

		[[nodiscard]] std::vector<std::string> texts_of(const json& row, std::string_view name)
		{
			std::vector<std::string> out;
			const auto found = row.find(std::string(name));
			if (found != row.end() && found->is_array())
			{
				for (const json& entry : *found)
				{
					if (entry.is_string())
					{
						out.push_back(entry.get<std::string>());
					}
				}
			}
			return out;
		}

		[[nodiscard]] bool whole_number(const json& value, std::uint32_t max, std::uint32_t& out)
		{
			if (!value.is_number_integer() || value.get<std::int64_t>() < 0 || value.get<std::int64_t>() > max)
			{
				return false;
			}
			out = value.get<std::uint32_t>();
			return true;
		}

		// A zone list (names, or ids) into a bit mask; false (logged by the caller) on an unknown zone.
		[[nodiscard]] bool read_zone_mask(const json& row, std::string_view name, std::span<const std::string> zones,
		                                  std::uint32_t& out)
		{
			out = 0;
			const auto found = row.find(std::string(name));
			if (found == row.end())
			{
				return true;
			}
			if (!found->is_array())
			{
				return false;
			}
			for (const json& entry : *found)
			{
				std::uint32_t zone = 0;
				if (entry.is_string())
				{
					const auto at = std::ranges::find(zones, entry.get<std::string>());
					if (at == zones.end())
					{
						return false;
					}
					zone = static_cast<std::uint32_t>(at - zones.begin());
				}
				else if (!whole_number(entry, max_cover_zone, zone))
				{
					return false;
				}
				out |= zone_bit << zone;
			}
			return true;
		}

		// "covers" / "covers_doll" per sex: a zone list serves both sexes, an object {"male": [...], "female": [...]}
		// names each (a sex it leaves out covers none); false (logged by the caller) on a bad shape or zone
		[[nodiscard]] bool read_sex_zone_masks(std::string_view item, const json& row, std::string_view name,
		                                       std::span<const std::string> zones,
		                                       std::span<const std::string> group_names,
		                                       std::array<std::vector<std::uint32_t>, model_sex_count>& out)
		{
			const std::size_t groups = std::max<std::size_t>(group_names.size(), 1);
			for (std::vector<std::uint32_t>& by_group : out)
			{
				by_group.assign(groups, 0);
			}
			const auto found = row.find(std::string(name));
			if (found == row.end())
			{
				return true;
			}
			// one sex's value: a zone list serves every group; an object names each group's list (one it leaves out
			// covers none)
			const auto read_value = [&](const json& value, std::vector<std::uint32_t>& by_group)
			{
				if (value.is_array())
				{
					std::uint32_t every = 0;
					if (!read_zone_mask(json{{"zones", value}}, "zones", zones, every))
					{
						return false;
					}
					by_group.assign(groups, every);
					return true;
				}
				if (!value.is_object())
				{
					return false;
				}
				// a group key cover_groups does not list would silently cover nothing: say so (once per item and field)
				for (const auto& [group_name, list] : value.items())
				{
					static_cast<void>(list);
					if (std::ranges::find(group_names, group_name) == group_names.end())
					{
						log::warning("item models: {} {} names cover group \"{}\", which {} (its zones are ignored)", item,
						             name, group_name,
						             group_names.empty() ? "the file's cover_groups does not define (there is none)"
						                                 : "cover_groups does not list");
					}
				}
				for (std::size_t group = 0; group < group_names.size(); ++group)
				{
					const auto list = value.find(group_names[group]);
					if (list != value.end()
					    && !read_zone_mask(json{{"zones", *list}}, "zones", zones, by_group[group]))
					{
						return false;
					}
				}
				return true;
			};
			const bool per_sex = found->is_object()
			                     && (found->empty() || found->contains(std::string(model_sex_names[0]))
			                         || found->contains(std::string(model_sex_names[1])));
			if (!per_sex)
			{
				// a list for every sex (or an object of groups, the same for both sexes)
				if (!read_value(*found, out[0]))
				{
					return false;
				}
				out[1] = out[0];
				return true;
			}
			for (std::size_t sex = 0; sex < model_sex_count; ++sex)
			{
				const auto one = found->find(std::string(model_sex_names[sex]));
				if (one != found->end() && !read_value(*one, out[sex]))
				{
					return false;
				}
			}
			return true;
		}

		// "cover_groups": name -> a clip list, or "*" for every clip no other group names; none = no groups
		[[nodiscard]] std::vector<cover_group> read_cover_groups(const json& document)
		{
			std::vector<cover_group> groups;
			const auto found = document.find("cover_groups");
			if (found == document.end() || !found->is_object())
			{
				return groups;
			}
			for (const auto& [name, value] : found->items())
			{
				cover_group group;
				group.name = name;
				if (value.is_string() && value.get<std::string>() == cover_group_rest)
				{
					group.rest = true;
				}
				else
				{
					group.clips = texts_of(json{{"clips", value}}, "clips");
				}
				groups.push_back(std::move(group));
			}
			return groups;
		}

		[[nodiscard]] bool read_curl(const json& row, std::string_view hand, std::array<float, item_finger_count>& out)
		{
			out = {};
			const auto curl = row.find("curl");
			if (curl == row.end())
			{
				return true;
			}
			const auto side = curl->is_object() ? curl->find(std::string(hand)) : curl->end();
			if (curl->is_object() && side == curl->end())
			{
				return true;
			}
			if (!curl->is_object() || !side->is_array() || side->size() != item_finger_count
			    || !std::ranges::all_of(*side, [](const json& value) { return value.is_number(); }))
			{
				return false;
			}
			for (std::size_t finger = 0; finger < item_finger_count; ++finger)
			{
				out[finger] = (*side)[finger].get<float>();
			}
			return true;
		}

		// The mean luminance of an image's visible texels (alpha > 0), as tint_recolor's frame mean takes it.
		[[nodiscard]] float mean_luminance(const model_gpu_image& image)
		{
			double sum = 0.0;
			std::size_t seen = 0;
			for (std::size_t at = 0; at + rgba_bytes <= image.rgba.size(); at += rgba_bytes)
			{
				if (image.rgba[at + alpha_offset] == 0)
				{
					continue;
				}
				const std::array<float, 3> texel{image.rgba[at] / channel_max, image.rgba[at + 1] / channel_max,
				                                 image.rgba[at + 2] / channel_max};
				sum += model_tint_math::luminance(texel);
				++seen;
			}
			return seen > 0 ? static_cast<float>(sum / static_cast<double>(seen)) : 0.0f;
		}

		// The names of a hold_classes array: the rows are objects with a "name" (a bare string is taken as a name too)
		[[nodiscard]] std::vector<std::string> hold_names_of(const json& document)
		{
			std::vector<std::string> out;
			const auto found = document.find("hold_classes");
			if (found == document.end() || !found->is_array())
			{
				return out;
			}
			for (const json& row : *found)
			{
				const std::string name = row.is_string() ? row.get<std::string>() : row.is_object() ? text_of(row, "name") : "";
				if (!name.empty())
				{
					out.push_back(name);
				}
			}
			return out;
		}

		// A rank as a number: a whole-number rank is itself; a named one is its place in the file's `rank_order`
		// array, else among the bands by their nearest standoff (underwear < legwear < armour); 0 when neither names it.
		[[nodiscard]] std::int32_t rank_order_of(const std::string& rank, std::span<const std::string> order,
		                                         std::span<const item_band> bands)
		{
			std::int32_t value = 0;
			const char* end = rank.data() + rank.size();
			const auto [stop, fault] = std::from_chars(rank.data(), end, value);
			if (!rank.empty() && fault == std::errc() && stop == end)
			{
				return value; // a negative rank is refused by the caller (it has the key to name)
			}
			if (const auto listed = std::ranges::find(order, rank); listed != order.end())
			{
				return static_cast<std::int32_t>(listed - order.begin());
			}
			const auto mine = std::ranges::find(bands, rank, &item_band::rank);
			if (mine == bands.end())
			{
				return 0;
			}
			return static_cast<std::int32_t>(
				std::ranges::count_if(bands, [&mine](const item_band& band) { return band.min_mm < mine->min_mm; }));
		}

		// One "items" row; false (logged) when malformed.
		[[nodiscard]] bool read_item(std::string_view key, const json& row, std::span<const std::string> zones,
		                             std::span<const std::string> group_names, item_model_info& out)
		{
			if (!row.is_object())
			{
				log::warning("item models: {} is not an object (skipped)", key);
				return false;
			}
			out = {};
			out.key = std::string(key);
			const auto ids = row.find("display_ids");
			if (ids == row.end() || !ids->is_array() || ids->empty())
			{
				log::warning("item models: {} has no display_ids (skipped)", key);
				return false;
			}
			for (const json& id : *ids)
			{
				std::uint32_t value = 0;
				if (!whole_number(id, std::numeric_limits<std::uint32_t>::max(), value))
				{
					log::warning("item models: {} has a display id that is not a whole number (skipped)", key);
					return false;
				}
				out.display_ids.push_back(value);
			}
			out.slot = text_of(row, "slot");
			const auto rank = row.find("rank");
			out.rank = normal_rank(rank != row.end() && rank->is_number_integer()
				                         ? std::to_string(rank->get<std::int64_t>())
				                         : text_of(row, "rank"));
			const std::string kind = text_of(row, "kind");
			const auto kind_at = std::ranges::find(kind_names, kind, &std::pair<std::string_view, item_kind>::first);
			if (kind_at == kind_names.end())
			{
				log::warning("item models: {} has kind \"{}\" (skipped)", key, kind);
				return false;
			}
			out.kind = kind_at->second;
			const auto glb = row.find("glb");
			for (std::size_t sex = 0; sex < model_sex_count; ++sex)
			{
				const std::string named = glb != row.end() && glb->is_object() ? text_of(*glb, model_sex_names[sex]) : "";
				out.glb[sex] = named.empty() ? std::format("{}{}_{}{}", item_model_entry_prefix, key,
				                                           model_sex_names[sex], item_model_entry_suffix)
				                             : named;
			}
			if (!read_sex_zone_masks(key, row, "covers", zones, group_names, out.covers)
			    || !read_sex_zone_masks(key, row, "covers_doll", zones, group_names, out.covers_doll))
			{
				log::warning("item models: {} names a cover zone that is not in zones (skipped)", key);
				return false;
			}
			// "hides_underwear": a list serves both sexes, an object names each (a sex it leaves out hides none)
			if (const auto hides = row.find("hides_underwear"); hides != row.end())
			{
				for (std::size_t sex = 0; sex < model_sex_count; ++sex)
				{
					out.hides_underwear[sex] = hides->is_array() ? texts_of(row, "hides_underwear")
					                                             : texts_of(*hides, model_sex_names[sex]);
				}
			}
			out.hold = text_of(row, "hold");
			if (!read_curl(row, "right", out.curl_right) || !read_curl(row, "left", out.curl_left))
			{
				log::warning("item models: {} has a curl that is not five numbers per hand (skipped)", key);
				return false;
			}
			out.tint_materials = texts_of(row, "tint_materials");
			const auto tris = row.find("tris");
			if (tris != row.end() && !whole_number(*tris, std::numeric_limits<std::uint32_t>::max(), out.tris))
			{
				log::warning("item models: {} has a tris count that is not a whole number (skipped)", key);
				return false;
			}
			return true;
		}
	}

	void item_model_library::resolve_underwear(item_model_info& info) const
	{
		// the body paints one underwear region, so it is hidden whole or not: any listed piece hides it
		for (std::size_t sex = 0; sex < model_sex_count; ++sex)
		{
			info.hides_underwear_mask[sex] = info.hides_underwear[sex].empty() ? 0U : underwear_hidden_flag;
		}
	}

	void item_model_library::build_clip_groups()
	{
		// the "*" group takes every clip no other group names
		for (std::size_t index = 0; index < m_cover_groups.size(); ++index)
		{
			if (m_cover_groups[index].rest)
			{
				m_rest_group = static_cast<std::uint8_t>(index);
			}
		}
		// each body clip's group, once here, so a draw is a short lookup by name (a clip two groups name goes to the
		// first, which the self-test flags)
		for (std::size_t sex = 0; sex < model_sex_count; ++sex)
		{
			if (m_bodies[sex] == nullptr)
			{
				continue;
			}
			for (const player_model::clip& clip : m_bodies[sex]->clips())
			{
				std::uint8_t group = m_rest_group;
				for (std::size_t index = 0; index < m_cover_groups.size(); ++index)
				{
					if (std::ranges::find(m_cover_groups[index].clips, clip.name) != m_cover_groups[index].clips.end())
					{
						group = static_cast<std::uint8_t>(index);
						break;
					}
				}
				m_clip_groups[sex].emplace_back(clip.name, group);
			}
		}
	}

	std::uint8_t item_model_library::cover_group_of(model_sex sex, std::string_view clip) const
	{
		const auto& table = m_clip_groups[static_cast<std::size_t>(sex)];
		const auto found = std::ranges::find_if(table, [clip](const auto& entry) { return entry.first == clip; });
		return found != table.end() ? found->second : m_rest_group; // the bind pose (no clip) is "everything else"
	}

	void item_model_library::load(const asset_archives& archives,
	                              const std::array<const player_model*, model_sex_count>& bodies)
	{
		m_archives = &archives;
		m_bodies = bodies;
		m_zones.clear();
		m_bands.clear();
		m_hold_classes.clear();
		m_cover_groups.clear();
		m_group_names.clear();
		m_clip_groups = {};
		m_rest_group = 0;
		m_items.clear();
		m_by_display.clear();
		const std::vector<std::uint8_t> bytes = archives.read_data(item_models_entry);
		if (bytes.empty())
		{
			return; // no item data: no 3D items, nothing to report
		}
		const json document = json::parse(bytes.begin(), bytes.end(), nullptr, false);
		if (!document.is_object())
		{
			log::warning("item models: {} is not a json object, no 3D items", item_models_entry);
			return;
		}
		m_zones = texts_of(document, "zones");
		if (m_zones.size() > max_zone_count)
		{
			log::warning("item models: {} zones, only {} fit a mask (the rest dropped)", m_zones.size(), max_zone_count);
			m_zones.resize(max_zone_count);
		}
		m_hold_classes = hold_names_of(document);
		m_fingers = texts_of(document, "fingers");
		m_cover_groups = read_cover_groups(document);
		for (const cover_group& group : m_cover_groups)
		{
			m_group_names.push_back(group.name);
		}
		build_clip_groups();
		m_rank_order.clear();
		for (const std::string& rank : texts_of(document, "rank_order"))
		{
			m_rank_order.push_back(normal_rank(rank));
		}
		const auto bands = document.find("bands");
		if (bands != document.end() && bands->is_object())
		{
			for (const auto& [rank, range] : bands->items())
			{
				if (range.is_array() && range.size() == band_range_size && range[0].is_number() && range[1].is_number())
				{
					m_bands.push_back({normal_rank(rank), range[0].get<float>(), range[1].get<float>()});
				}
				else
				{
					log::warning("item models: band {} is not [min, max] (skipped)", rank);
				}
			}
		}
		const auto items = document.find("items");
		if (items == document.end() || !items->is_object())
		{
			log::warning("item models: {} has no items object", item_models_entry);
			return;
		}
		for (const auto& [key, row] : items->items())
		{
			item_entry entry;
			if (!read_item(key, row, m_zones, m_group_names, entry.info))
			{
				continue;
			}
			for (const std::uint32_t display_id : entry.info.display_ids)
			{
				const auto [at, added] = m_by_display.try_emplace(display_id, m_items.size());
				if (!added)
				{
					log::warning("item models: display id {} is on {} and {} (the first stays)", display_id,
					             m_items[at->second].info.key, key);
				}
			}
			resolve_underwear(entry.info);
			entry.info.rank_order = rank_order_of(entry.info.rank, m_rank_order, m_bands);
			if (entry.info.rank_order < 0)
			{
				// one rank value for both the zone rule and the depth bias: never negative
				log::warning("item models: {} has rank {} below 0 (taken as 0)", key, entry.info.rank_order);
				entry.info.rank_order = 0;
			}
			m_items.push_back(std::move(entry));
		}
		log::info("item models: {} items, {} display ids", m_items.size(), m_by_display.size());
	}

	item_model_library::item_entry* item_model_library::find_entry(std::string_view key)
	{
		const auto found = std::ranges::find(m_items, key, entry_key_of<item_entry>);
		return found != m_items.end() ? &*found : nullptr;
	}

	const player_model* item_model_library::load_model(item_entry& entry, model_sex sex)
	{
		sex_model& slot = entry.models[static_cast<std::size_t>(sex)];
		if (slot.state != load_state::not_tried)
		{
			return slot.model.get();
		}
		slot.state = load_state::failed; // until it passes every check below
		const player_model* body = m_bodies[static_cast<std::size_t>(sex)];
		if (body == nullptr || m_archives == nullptr)
		{
			log::warning("item models: {} ({}) has no body to fit (skipped)", entry.info.key,
			             model_sex_names[static_cast<std::size_t>(sex)]);
			return nullptr;
		}
		const std::string& path = entry.info.glb[static_cast<std::size_t>(sex)];
		std::unique_ptr<player_model> model = player_model::load(*m_archives, path);
		std::size_t tail = 0;
		if (model == nullptr || !player_model_library::same_skeleton(*body, *model, path, &tail))
		{
			return nullptr;
		}
		if (tail != 0)
		{
			log::info("item models: {} carries {} tail joints past the body's", path, tail);
		}
		slot.tail_joints = tail;
		slot.model = std::move(model);
		slot.state = load_state::loaded;
		// which submeshes the item colour reaches, and how bright their textures are (the luminance tint's curve)
		const auto started = std::chrono::steady_clock::now();
		const std::span<const player_model::submesh> parts = slot.model->submeshes();
		const std::span<const model_gpu_submesh> ranges = slot.model->gpu_submeshes();
		const std::span<const model_gpu_image> images = slot.model->images();
		slot.mean_luma.assign(std::min(parts.size(), max_model_submeshes), white_luma); // untextured = the white texel
		std::vector<float> image_luma(images.size(), -1.0f); // -1: not measured yet
		for (std::size_t index = 0; index < slot.mean_luma.size(); ++index)
		{
			slot.submesh_mask |= 1U << index;
			if (std::ranges::find(entry.info.tint_materials, parts[index].material) == entry.info.tint_materials.end())
			{
				continue;
			}
			slot.tint_mask |= 1U << index;
			const std::int32_t image = index < ranges.size() ? ranges[index].image : -1;
			if (image >= 0 && static_cast<std::size_t>(image) < images.size())
			{
				float& measured = image_luma[static_cast<std::size_t>(image)];
				if (measured < 0.0f)
				{
					measured = mean_luminance(images[static_cast<std::size_t>(image)]);
				}
				slot.mean_luma[index] = measured;
			}
		}
		const float elapsed_ms =
			std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
		if (elapsed_ms > bake_report_ms)
		{
			log::info("item models: {} mean luminance took {:.1f} ms", path, elapsed_ms);
		}
		return slot.model.get();
	}

	const item_view* item_model_library::view(std::uint32_t display_id, model_sex sex)
	{
		const auto found = m_by_display.find(display_id);
		if (found == m_by_display.end())
		{
			return nullptr;
		}
		item_entry& entry = m_items[found->second];
		const player_model* const model = load_model(entry, sex);
		sex_model& slot = entry.models[static_cast<std::size_t>(sex)];
		if (model == nullptr || m_renderer == nullptr)
		{
			return nullptr;
		}
		if (slot.view.mesh != no_model_mesh)
		{
			return &slot.view;
		}
		if (slot.upload_tried)
		{
			return nullptr; // refused once: not retried per frame, the piece stays a sprite
		}
		slot.upload_tried = true;
		const std::string_view sex_name = model_sex_names[static_cast<std::size_t>(sex)];
		// the draw's palette is the body's joints then this piece's tail: a mesh with any other count cannot be posed
		const player_model* const body = m_bodies[static_cast<std::size_t>(sex)];
		if (body == nullptr || model->joints().size() != body->joints().size() + slot.tail_joints)
		{
			log::warning("item models: {} ({}) holds {} joints, not the body's plus {} tail (the piece stays a sprite)",
			             entry.info.key, sex_name, model->joints().size(), slot.tail_joints);
			return nullptr;
		}
		const model_mesh_id mesh = m_renderer->upload_model_mesh(model->gpu_mesh());
		if (mesh == no_model_mesh)
		{
			log::warning("item models: {} ({}) did not upload (the piece stays a sprite)", entry.info.key, sex_name);
			return nullptr;
		}
		slot.view.info = &entry.info;
		slot.view.model = model;
		slot.view.mesh = mesh;
		slot.view.tail_joints = static_cast<std::uint32_t>(slot.tail_joints);
		slot.view.submesh_mask = slot.submesh_mask;
		slot.view.tint_mask = slot.tint_mask;
		slot.view.mean_luma = slot.mean_luma;
		return &slot.view;
	}

	const player_model* item_model_library::find(std::uint32_t display_id, model_sex sex)
	{
		const auto found = m_by_display.find(display_id);
		return found != m_by_display.end() ? load_model(m_items[found->second], sex) : nullptr;
	}

	const player_model* item_model_library::find_key(std::string_view key, model_sex sex)
	{
		item_entry* entry = find_entry(key);
		return entry != nullptr ? load_model(*entry, sex) : nullptr;
	}

	const item_model_info* item_model_library::info(std::uint32_t display_id) const
	{
		const auto found = m_by_display.find(display_id);
		return found != m_by_display.end() ? &m_items[found->second].info : nullptr;
	}

	const item_model_info* item_model_library::info_key(std::string_view key) const
	{
		const auto found = std::ranges::find(m_items, key, entry_key_of<item_entry>);
		return found != m_items.end() ? &found->info : nullptr;
	}

	std::size_t item_model_library::tail_joints(std::string_view key, model_sex sex) const
	{
		const auto found = std::ranges::find(m_items, key, entry_key_of<item_entry>);
		return found != m_items.end() ? found->models[static_cast<std::size_t>(sex)].tail_joints : 0;
	}

} // namespace hb::client
