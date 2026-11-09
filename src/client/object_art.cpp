#include "object_art.h"

#include "asset_archives.h"
#include "client_config.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <limits>
#include <stdexcept>

namespace hb::client::object_art
{

	namespace
	{
		// the art entry's own slot within its three
		constexpr std::size_t art_slot_offset = 0;
		// an index_of cell for an unlisted display id
		constexpr std::size_t not_listed = std::numeric_limits<std::size_t>::max();

		struct table
		{
			std::vector<sheet> sheets;
			std::vector<entry> entries;
			// flat by display id (object_art_of runs per object per frame): the entry's index, or not_listed
			std::vector<std::size_t> index_of;
		};

		table& store()
		{
			static table data;
			return data;
		}

		std::size_t sheet_index_of(table& data, const std::string& sprite)
		{
			const std::string folder = sprite.substr(0, sprite.rfind('/'));
			const std::string name = sprite.substr(folder.size() + 1);
			for (std::size_t i = 0; i < data.sheets.size(); ++i)
			{
				if (data.sheets[i].folder == folder && data.sheets[i].names[art_slot_offset] == name)
				{
					return i;
				}
			}
			sheet added;
			added.folder = folder;
			added.names[art_slot_offset] = name;
			added.names[stump_slot_offset] = name + std::string(stump_suffix);
			added.names[mask_slot_offset] = name + std::string(mask_suffix);
			added.slot = data.sheets.size() * slots_per_sheet;
			data.sheets.push_back(std::move(added));
			return data.sheets.size() - 1;
		}
	} // namespace

	bool load(std::span<const std::uint8_t> bytes)
	{
		table& data = store();
		data = table{};
		if (bytes.empty())
		{
			log::error("object art: no {} in the archive set", table_path);
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			for (const nlohmann::json& node : document.at("objects"))
			{
				entry listed;
				listed.display_id = node.at("display_id").get<std::uint16_t>();
				listed.first_frame = node.at("first_frame").get<std::size_t>();
				const std::string sprite = node.at("sprite").get<std::string>();
				if (data.index_of.size() <= listed.display_id)
				{
					data.index_of.resize(static_cast<std::size_t>(listed.display_id) + 1, not_listed);
				}
				if (listed.display_id == 0 || sprite.find('/') == std::string::npos || sprite.back() == '/' ||
				    data.index_of[listed.display_id] != not_listed)
				{
					throw std::runtime_error("display id " + std::to_string(listed.display_id) +
					                         " is zero, listed twice, or has no sheet folder and name");
				}
				listed.sheet_index = sheet_index_of(data, sprite);
				data.index_of[listed.display_id] = data.entries.size();
				data.entries.push_back(listed);
			}
			return true;
		}
		catch (const std::exception& error)
		{
			log::error("object art parse failed: {}", error.what());
			data = table{};
			return false;
		}
	}

	const entry* find(std::uint16_t display_id)
	{
		const table& data = store();
		if (display_id >= data.index_of.size() || data.index_of[display_id] == not_listed)
		{
			return nullptr;
		}
		return &data.entries[data.index_of[display_id]];
	}

	std::size_t slot_of(const entry& listed)
	{
		return store().sheets[listed.sheet_index].slot;
	}

	const std::vector<sheet>& sheets()
	{
		return store().sheets;
	}

	bool load_art(renderer& target, const asset_archives& archives, sprite_collection& sprites, shadow_caster& shadows)
	{
		const std::vector<sheet>& listed = store().sheets;
		std::vector<loaded_sprite> decoded(listed.size() * slots_per_sheet);
		for (const sheet& own : listed)
		{
			decoded[own.slot] = archives.load_sprite(own.folder + "/" + own.names[art_slot_offset]);
			decoded[own.slot + stump_slot_offset] = archives.load_sprite(own.folder + "/" + own.names[stump_slot_offset]);
			if (decoded[own.slot].empty())
			{
				log::warning("object art: no sheet '{}/{}' - its objects draw from the object sheets", own.folder,
				             own.names[art_slot_offset]);
			}
		}
		// the masks join after the shadow bake: a mask never casts
		const bool shadowed = shadows.load_decoded(decoded, table_path);
		std::vector<std::size_t> keep_pixel_slots;
		for (const sheet& own : listed)
		{
			decoded[own.slot + mask_slot_offset] = archives.load_sprite(own.folder + "/" + own.names[mask_slot_offset]);
			if (!decoded[own.slot + mask_slot_offset].empty())
			{
				keep_pixel_slots.push_back(own.slot);
				keep_pixel_slots.push_back(own.slot + mask_slot_offset);
			}
		}
		return shadowed && sprites.load_decoded(target, std::move(decoded), table_path, keep_pixel_slots);
	}

} // namespace hb::client::object_art
