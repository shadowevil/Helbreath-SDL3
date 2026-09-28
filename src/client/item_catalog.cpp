#include "item_catalog.h"

#include "asset_archives.h"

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
	// Storage + parsing for the module: a free-function API (item_catalog.h) rather than a class, so this
	// state has no class to be a private member of - the anonymous namespace is its only encapsulation and
	// nothing outside this file ever needs to name it.
	namespace
	{

		// the atlas sprite-slot order (ground=0, pack=1, equip=2) and slot count are the public contract in
		// item_catalog.h, shared with the renderer; this file uses those constants directly.

		struct catalog_store
		{
			std::vector<item_display> displays;
			std::unordered_map<int, std::size_t> by_id;
			std::unordered_map<std::string, std::size_t> by_model; // first display referencing a model
		};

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
			return view;
		}

		// Populates the store from an already-parsed document. source_label is only for the summary log line.
		bool populate(const nlohmann::json& document, std::string_view source_label)
		{
			catalog_store& data = store();
			data.displays.clear();
			data.by_id.clear();
			data.by_model.clear();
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
				const std::string model = display.model;
				const int id = display.display_id;
				data.displays.push_back(std::move(display));
				data.by_id.emplace(id, index);
				if (!model.empty())
				{
					data.by_model.emplace(model, index);
				}
			}
			log::info("item catalog loaded: {} display(s) from {}", data.displays.size(), source_label);
			return true;
		}

	} // namespace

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
			const nlohmann::json document = nlohmann::json::parse(file, nullptr, true, true);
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
			const nlohmann::json document = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, true, true);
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
		std::array<int, atlas_sprite_count> atlas_frames{0, 0, 0};
		const std::vector<loaded_sprite> atlas = archives.load_group("sprites/item_atlases");
		if (atlas.empty())
		{
			log::error("item catalog verify: cannot read atlas group 'sprites/item_atlases'");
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
				if (!archives.contains_group("sprites/items/" + display.model))
				{
					missing_models.insert(display.model);
				}
			}
		}

		for (const std::string& model : missing_models)
		{
			log::warning("item catalog: model group missing for '{}' (expected sprites/items/{})", model, model);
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
			return -1;
		}
		const gendered_view* view = display->view_for(sex);
		if (view == nullptr)
		{
			return -1;
		}
		return equip_view ? view->equip_frame : view->pack_frame;
	}

	const item_display* get_by_model(std::string_view model)
	{
		const catalog_store& data = store();
		const auto found = data.by_model.find(std::string{model});
		return found != data.by_model.end() ? &data.displays[found->second] : nullptr;
	}

	std::size_t size()
	{
		return store().displays.size();
	}

} // namespace hb::client::item_catalog
