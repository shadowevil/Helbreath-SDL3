#include "item_catalog.h"

#include "asset_archives.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <array>
#include <format>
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
			take("inventory_frame", view.inventory_frame);
			take("equip_frame", view.equip_frame);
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
				if (entry.contains("effect") && !entry.at("effect").is_null())
				{
					display.effect = entry.at("effect").get<std::string>();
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

	std::string atlas_sheet_path(std::size_t atlas_sprite)
	{
		return std::format("{}/{}", item_atlas_group, atlas_sheet_names.at(atlas_sprite));
	}

	int gendered_view::frame_in(std::size_t atlas_sprite) const
	{
		return atlas_sprite == ground_atlas_sprite ? ground_frame
		       : atlas_sprite == inventory_atlas_sprite ? inventory_frame
		                                                : equip_frame;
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
		std::array<loaded_sprite, atlas_sheet_names.size()> sheets{};
		std::array<int, atlas_sprite_count> atlas_frames{};
		for (std::size_t s = 0; s < sheets.size(); ++s)
		{
			sheets[s] = archives.load_sprite(atlas_sheet_path(s));
			if (s < atlas_sprite_count && sheets[s].empty())
			{
				log::error("item catalog verify: cannot read atlas sheet '{}'", atlas_sheet_path(s));
				return false;
			}
		}
		for (std::size_t s = 0; s < atlas_sprite_count; ++s)
		{
			atlas_frames[s] = static_cast<int>(sheets[s].frames.size());
		}
		// an index-aligned tint mask must match its art frame's size exactly (HB-0441 / HB-0458); a 0x0 mask frame
		// is a placeholder for an unmasked art frame
		int misfit_masks = 0;
		for (std::size_t s = 0; s < atlas_sprite_count; ++s)
		{
			const loaded_sprite& masks = sheets[tint_mask_sprite_of(s)];
			for (std::size_t f = 0; f < masks.frames.size(); ++f)
			{
				const hb::shared::sprite_sheet::sprite_frame& mask = masks.frames[f];
				if (mask.width == 0 && mask.height == 0)
				{
					continue;
				}
				if (f >= sheets[s].frames.size() || sheets[s].frames[f].width != mask.width ||
				    sheets[s].frames[f].height != mask.height)
				{
					log::warning("item catalog: tint mask frame {} of '{}' does not fit its art frame", f,
					             atlas_sheet_path(tint_mask_sprite_of(s)));
					++misfit_masks;
				}
			}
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
			in_range("inventory", view.inventory_frame, atlas_frames[inventory_atlas_sprite]);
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

		log::info("item catalog ready: {} display(s) ({} model, {} icon-only); atlas ground={} inventory={} equip={}",
		          data.displays.size(), data.displays.size() - static_cast<std::size_t>(icon_only), icon_only,
		          atlas_frames[ground_atlas_sprite], atlas_frames[inventory_atlas_sprite], atlas_frames[equip_atlas_sprite]);
		if (out_of_range > 0 || misfit_masks > 0 || duplicate_ids > 0 || !missing_models.empty())
		{
			log::warning("item catalog verify: {} out-of-range frame(s), {} misfit tint mask(s), {} duplicate id(s), "
			             "{} missing model pak(s)",
			             out_of_range, misfit_masks, duplicate_ids, static_cast<int>(missing_models.size()));
		}
		return out_of_range == 0 && misfit_masks == 0 && duplicate_ids == 0;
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
		return equip_view ? view->equip_frame : view->inventory_frame;
	}

	std::size_t size()
	{
		return store().displays.size();
	}

} // namespace hb::client::item_catalog
