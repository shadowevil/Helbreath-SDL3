#include "asset_archives.h"

#include "shared/util/log.h"

#include <charconv>
#include <cstdint>
#include <system_error>
#include <utility>

namespace hb::client
{
	namespace
	{

		// The category archives, in mount order. All are file-backed and cheap to mount; the big split
		// minimaps archive costs only its directory until an entry is materialized.
		constexpr std::array<std::string_view, 7> category_names{"general",  "items",  "entities",
		                                                         "tiles",    "sounds", "minimaps",
		                                                         "effects"}; // spell/combat effect sheets (effects.hba)

	} // namespace

	std::int32_t sprite_group_index(std::string_view text)
	{
		if (text.empty())
		{
			return -1;
		}
		std::int32_t value = 0;
		const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
		if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value < 0)
		{
			return -1;
		}
		return value;
	}

	asset_archives::asset_archives(std::filesystem::path data_dir) : m_data_dir(std::move(data_dir))
	{
		for (std::string_view name : category_names)
		{
			const std::filesystem::path path = m_data_dir / (std::string(name) + ".hba");
			std::error_code ec;
			if (!std::filesystem::exists(path, ec))
			{
				log::warning("asset archives: {} not found - its content will render empty", path.string());
				continue;
			}
			try
			{
				m_mounts.push_back({std::string(name), hb::hba::archive::mount(path)});
				log::info("asset archives: mounted {} ({} entries)", path.filename().string(),
				          m_mounts.back().archive.size());
			}
			catch (const std::exception& error)
			{
				log::error("asset archives: failed to mount {}: {}", path.string(), error.what());
			}
		}
	}

	std::vector<std::uint8_t> sprite_sheet_slot::materialize_pixels() const
	{
		if (source == nullptr)
		{
			return {}; // a gap slot has no entry to read
		}
		return source->materialize(source_path); // THE pixel read: everything else came from the mount
	}

	sprite_sheet_slot asset_archives::describe_sprite(const hb::hba::archive& archive,
	                                                  const hb::hba::entry& item)
	{
		sprite_sheet_slot out;
		if (item.type() != hb::hba::entry_type::spritesheet)
		{
			return out; // a non-sheet entry under a sprite prefix is not expected; treat it as a gap
		}
		// Dimensions and the WHOLE frame table live in the entry meta, which arrives with the archive's
		// directory at mount time. Nothing below reads a single pixel byte.
		const auto& sheet = std::get<hb::hba::spritesheet_meta>(item.meta);
		out.width = sheet.sheet_w;
		out.height = sheet.sheet_h;
		out.frames.reserve(sheet.frames.size());
		for (const hb::hba::frame& f : sheet.frames)
		{
			hb::shared::sprite_sheet::sprite_frame frame;
			frame.x = f.x;
			frame.y = f.y;
			frame.width = f.w;
			frame.height = f.h;
			frame.pivot_x = f.pivot_x;
			frame.pivot_y = f.pivot_y;
			out.frames.push_back(frame);
		}
		out.source = &archive;
		out.source_path = item.path;
		return out;
	}

	loaded_sprite asset_archives::materialize_slot(sprite_sheet_slot&& slot)
	{
		loaded_sprite out;
		if (slot.is_gap())
		{
			return out; // stays empty, so loaded_sprite::empty() keeps meaning "gap slot"
		}
		out.width = slot.width;
		out.height = slot.height;
		out.rgba = slot.materialize_pixels(); // before the move: frames are gone afterwards, pixels are not
		out.frames = std::move(slot.frames);
		return out;
	}

	std::vector<sprite_sheet_slot> asset_archives::load_group_slots(std::string_view prefix) const
	{
		const std::string dir = std::string(prefix) + "/";

		struct hit
		{
			std::int32_t index;
			const hb::hba::archive* archive;
			const hb::hba::entry* item;
		};
		std::vector<hit> hits;
		std::int32_t max_index = -1;

		for (const mounted_archive& mount : m_mounts)
		{
			for (const hb::hba::entry* item : mount.archive.entries())
			{
				if (item->path.size() <= dir.size() || item->path.compare(0, dir.size(), dir) != 0)
				{
					continue;
				}
				const std::string_view leaf(item->path.data() + dir.size(), item->path.size() - dir.size());
				if (leaf.find('/') != std::string_view::npos)
				{
					continue; // a deeper path, not a direct "<prefix>/NN" sprite
				}
				const std::int32_t index = sprite_group_index(leaf);
				if (index < 0)
				{
					continue;
				}
				hits.push_back({index, &mount.archive, item});
				max_index = std::max(max_index, index);
			}
		}

		if (max_index < 0)
		{
			return {};
		}

		// Dense, gap-preserving slot list: a skipped sprite stays an empty slot at its own index.
		std::vector<sprite_sheet_slot> slots(static_cast<std::size_t>(max_index) + 1);
		for (const hit& h : hits)
		{
			slots[static_cast<std::size_t>(h.index)] = describe_sprite(*h.archive, *h.item);
		}
		return slots;
	}

	std::vector<sprite_sheet_slot> asset_archives::load_split_group_slots(std::string_view base) const
	{
		std::vector<sprite_sheet_slot> result;
		const std::string base_str(base);
		bool any = false;
		for (int part = 1;; ++part)
		{
			std::vector<sprite_sheet_slot> group = load_group_slots(base_str + std::to_string(part));
			if (group.empty())
			{
				break;
			}
			any = true;
			for (sprite_sheet_slot& slot : group)
			{
				result.push_back(std::move(slot));
			}
		}
		if (!any)
		{
			return load_group_slots(base); // single, un-split group
		}
		return result;
	}

	std::vector<loaded_sprite> asset_archives::load_group(std::string_view prefix) const
	{
		// The eager loader IS the lazy one, materialized immediately - so the slot scan (indices, gaps,
		// ordering) has exactly one implementation and the two paths cannot drift apart.
		std::vector<sprite_sheet_slot> slots = load_group_slots(prefix);
		std::vector<loaded_sprite> sprites(slots.size());
		for (std::size_t i = 0; i < slots.size(); ++i)
		{
			sprites[i] = materialize_slot(std::move(slots[i]));
		}
		return sprites;
	}

	loaded_sprite asset_archives::load_sprite(std::string_view path) const
	{
		// A single sprite sheet at an EXACT path (not a numbered group like load_group): effects.hba stores
		// one sheet per effect at sprites/effects/<id>. First mount that has it wins.
		for (const mounted_archive& mount : m_mounts)
		{
			if (const hb::hba::entry* item = mount.archive.find(path))
			{
				return materialize_slot(describe_sprite(mount.archive, *item));
			}
		}
		return {};
	}

	std::vector<std::uint8_t> asset_archives::read_data(std::string_view path) const
	{
		for (const mounted_archive& mount : m_mounts)
		{
			if (mount.archive.contains(path))
			{
				return mount.archive.materialize(path);
			}
		}
		return {};
	}

	bool asset_archives::contains_group(std::string_view prefix) const
	{
		const std::string dir = std::string(prefix) + "/";
		for (const mounted_archive& mount : m_mounts)
		{
			for (const hb::hba::entry* item : mount.archive.entries())
			{
				if (item->path.size() > dir.size() && item->path.compare(0, dir.size(), dir) == 0)
				{
					return true;
				}
			}
		}
		return false;
	}

	bool asset_archives::contains(std::string_view path) const
	{
		for (const mounted_archive& mount : m_mounts)
		{
			if (mount.archive.contains(path))
			{
				return true;
			}
		}
		return false;
	}

} // namespace hb::client
