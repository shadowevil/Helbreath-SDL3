#include "item_catalog.h"

#include "asset_archives.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::client::item_catalog
{
	// A free-function API (item_catalog.h), not a class, so this state has no class to be a private member
	// of; the anonymous namespace is its only encapsulation.
	namespace
	{

		catalog_store& store()
		{
			static catalog_store data;
			return data;
		}

		gendered_view parse_view(const nlohmann::json& node)
		{
			gendered_view view;
			if (node.is_null())
			{
				return view; // present stays false: gender-locked the other way
			}
			view.present = true;
			const auto take = [&node](std::string_view key, int& out)
			{
				if (node.contains(key) && !node.at(key).is_null())
				{
					out = node.at(key).get<int>();
				}
			};
			take("ground_frame", view.ground_frame);
			take("pack_frame", view.pack_frame);
			take("equip_frame", view.equip_frame);
			take("ground_tint_mask_frame", view.ground_tint_mask_frame);
			take("pack_tint_mask_frame", view.pack_tint_mask_frame);
			take("equip_tint_mask_frame", view.equip_tint_mask_frame);
			return view;
		}

		// Populates the store from an already-parsed document. source_label is only for the summary log line.
		bool populate(const nlohmann::json& document, std::string_view source_label)
		{
			catalog_store& data = store();
			data.displays.clear();
			data.by_id.clear();
			for (const auto& entry : document.at("displays"))
			{
				item_display display;
				display.display_id = entry.at("display_id").get<std::uint16_t>();
				if (entry.contains("model") && !entry.at("model").is_null())
				{
					display.model = entry.at("model").get<std::string>();
				}
				if (entry.contains("male"))
				{
					display.male = parse_view(entry.at("male"));
				}
				if (entry.contains("female"))
				{
					display.female = parse_view(entry.at("female"));
				}
				const std::size_t index = data.displays.size();
				const int id = display.display_id;
				data.displays.push_back(std::move(display));
				data.by_id.emplace(id, index);
			}
			log::info("item catalog loaded: {} display(s) from {}", data.displays.size(), source_label);
			return true;
		}

	} // namespace

	int gendered_view::frame_in(std::size_t atlas_sprite) const
	{
		return atlas_sprite == ground_atlas_sprite ? ground_frame
		       : atlas_sprite == pack_atlas_sprite ? pack_frame
		                                           : equip_frame;
	}

	int gendered_view::tint_mask_in(std::size_t atlas_sprite) const
	{
		return atlas_sprite == ground_atlas_sprite ? ground_tint_mask_frame
		       : atlas_sprite == pack_atlas_sprite ? pack_tint_mask_frame
		                                           : equip_tint_mask_frame;
	}

	const gendered_view* item_display::view_for(int sex) const
	{
		const gendered_view& primary = (sex == female_sex_index) ? female : male;
		const gendered_view& fallback = (sex == female_sex_index) ? male : female;
		if (primary.present)
		{
			return &primary;
		}
		if (fallback.present)
		{
			return &fallback;
		}
		return nullptr;
	}

	bool load(const std::filesystem::path& items_file)
	{
		std::ifstream file(items_file);
		if (!file.is_open())
		{
			log::error("item catalog not found: {}", items_file.string());
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(file);
			return populate(document, items_file.filename().string());
		}
		catch (const std::exception& error)
		{
			log::error("item catalog parse failed: {}", error.what());
			return false;
		}
	}

	bool load(std::span<const std::uint8_t> bytes)
	{
		if (bytes.empty())
		{
			log::error("item catalog: no items.json data in the archive set");
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			return populate(document, "items.json (archive)");
		}
		catch (const std::exception& error)
		{
			log::error("item catalog parse failed: {}", error.what());
			return false;
		}
	}

	bool verify(const asset_archives& archives)
	{
		std::array<int, atlas_sprite_count> atlas_frames{};
		const std::vector<loaded_sprite> atlas = archives.load_group(item_atlas_group);
		if (atlas.empty())
		{
			log::error("item catalog verify: cannot read atlas group '{}'", item_atlas_group);
			return false;
		}
		for (std::size_t s = 0; s < atlas.size() && s < atlas_sprite_count; ++s)
		{
			atlas_frames[s] = static_cast<int>(atlas[s].frames.size());
		}

		const catalog_store& data = store();
		int out_of_range = 0;
		int duplicate_ids = 0;
		int icon_only = 0;
		std::unordered_set<int> seen_ids;
		std::unordered_set<std::string> checked_models;
		std::unordered_set<std::string> missing_models;

		const auto check_view = [&](const item_display& display, std::string_view sex, const gendered_view& view)
		{
			if (!view.present)
			{
				return;
			}
			const auto in_range = [&](std::string_view role, int frame, int frame_count)
			{
				if (frame < 0)
				{
					return; // an absent frame (null) is allowed
				}
				if (frame >= frame_count)
				{
					log::warning("item catalog: display #{} {} {}_frame {} is past the atlas ({} frames)",
					             display.display_id, sex, role, frame, frame_count);
					++out_of_range;
				}
			};
			in_range("ground", view.ground_frame, atlas_frames[ground_atlas_sprite]);
			in_range("pack", view.pack_frame, atlas_frames[pack_atlas_sprite]);
			in_range("equip", view.equip_frame, atlas_frames[equip_atlas_sprite]);
			// a tint mask must be in the mask atlas and match its frame's size exactly (HB-0441)
			const std::size_t mask_count =
				atlas.size() > tint_mask_atlas_sprite ? atlas[tint_mask_atlas_sprite].frames.size() : 0;
			for (std::size_t s = 0; s < atlas_sprite_count && s < atlas.size(); ++s)
			{
				const int frame = view.frame_in(s);
				const int mask = view.tint_mask_in(s);
				if (mask < 0)
				{
					continue;
				}
				const int frame_count = atlas_frames[s];
				if (frame < 0 || frame >= frame_count || static_cast<std::size_t>(mask) >= mask_count ||
				    atlas[tint_mask_atlas_sprite].frames[static_cast<std::size_t>(mask)].width !=
				        atlas[s].frames[static_cast<std::size_t>(frame)].width ||
				    atlas[tint_mask_atlas_sprite].frames[static_cast<std::size_t>(mask)].height !=
				        atlas[s].frames[static_cast<std::size_t>(frame)].height)
				{
					log::warning("item catalog: display #{} {} tint mask {} in atlas {} does not fit its frame {}",
					             display.display_id, sex, mask, s, frame);
					++out_of_range;
				}
			}
		};

		for (const item_display& display : data.displays)
		{
			if (!seen_ids.insert(display.display_id).second)
			{
				log::warning("item catalog: duplicate display_id #{}", display.display_id);
				++duplicate_ids;
			}
			check_view(display, "male", display.male);
			check_view(display, "female", display.female);
			if (display.model.empty())
			{
				++icon_only;
			}
			else if (checked_models.insert(display.model).second)
			{
				if (!archives.contains_group(std::string(model_group_prefix) + display.model))
				{
					missing_models.insert(display.model);
				}
			}
		}

		for (const std::string& model : missing_models)
		{
			log::warning("item catalog: model group missing for '{}' (expected {}{})", model, model_group_prefix,
			             model);
		}

		log::info("item catalog ready: {} display(s) ({} model, {} icon-only); atlas ground={} pack={} equip={}",
		          data.displays.size(), data.displays.size() - static_cast<std::size_t>(icon_only), icon_only,
		          atlas_frames[ground_atlas_sprite], atlas_frames[pack_atlas_sprite], atlas_frames[equip_atlas_sprite]);
		if (out_of_range > 0 || duplicate_ids > 0 || !missing_models.empty())
		{
			log::warning("item catalog verify: {} out-of-range frame(s), {} duplicate id(s), {} missing model pak(s)",
			             out_of_range, duplicate_ids, static_cast<int>(missing_models.size()));
		}
		return out_of_range == 0 && duplicate_ids == 0;
	}

	const item_display* get(int display_id)
	{
		const catalog_store& data = store();
		const auto found = data.by_id.find(display_id);
		return found != data.by_id.end() ? &data.displays[found->second] : nullptr;
	}

	int frame_for(int display_id, int sex, bool equip_view)
	{
		const item_display* display = get(display_id);
		if (display == nullptr)
		{
			return no_frame;
		}
		const gendered_view* view = display->view_for(sex);
		if (view == nullptr)
		{
			return no_frame;
		}
		return equip_view ? view->equip_frame : view->pack_frame;
	}

	int tint_mask_for(int display_id, int sex, bool equip_view)
	{
		const item_display* display = get(display_id);
		const gendered_view* view = display != nullptr ? display->view_for(sex) : nullptr;
		if (view == nullptr)
		{
			return no_frame;
		}
		return equip_view ? view->equip_tint_mask_frame : view->pack_tint_mask_frame;
	}

	std::size_t size()
	{
		return store().displays.size();
	}

} // namespace hb::client::item_catalog
