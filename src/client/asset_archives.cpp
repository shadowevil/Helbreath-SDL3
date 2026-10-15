#include "asset_archives.h"

#include "shared/util/log.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <system_error>
#include <utility>

namespace hb::client
{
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

	std::int32_t sprite_group_entry_index(std::string_view path, std::string_view group_dir)
	{
		if (path.size() <= group_dir.size() || path.compare(0, group_dir.size(), group_dir) != 0)
		{
			return -1;
		}
		const std::string_view leaf = path.substr(group_dir.size());
		if (leaf.find('/') != std::string_view::npos)
		{
			return -1; // a deeper path, not a direct "<prefix>/NN" sprite
		}
		return sprite_group_index(leaf);
	}

	std::vector<hb::shared::sprite_sheet::sprite_frame> sheet_frames(const hb::hba::spritesheet_meta& sheet)
	{
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		frames.reserve(sheet.frames.size());
		for (const hb::hba::frame& f : sheet.frames)
		{
			hb::shared::sprite_sheet::sprite_frame frame;
			frame.x = f.x;
			frame.y = f.y;
			frame.width = f.w;
			frame.height = f.h;
			frame.pivot_x = f.pivot_x;
			frame.pivot_y = f.pivot_y;
			frames.push_back(frame);
		}
		return frames;
	}

	namespace
	{
		std::vector<std::uint8_t> g_mount_key;
	}

	void asset_archives::set_mount_key(std::span<const std::uint8_t> key)
	{
		g_mount_key.assign(key.begin(), key.end());
	}

	std::span<const std::uint8_t> asset_archives::mount_key()
	{
		return g_mount_key;
	}

	asset_archives::asset_archives(const std::filesystem::path& data_dir)
	{
		for (std::string_view name : category_names)
		{
			const std::filesystem::path path = data_dir / (std::string(name) + std::string(archive_file_extension));
			std::error_code ec;
			if (!std::filesystem::exists(path, ec))
			{
				log::warning("asset archives: {} not found - its content will render empty", path.string());
				continue;
			}
			try
			{
				m_mounts.push_back(hb::hba::archive::mount(path, mount_key()));
				log::info("asset archives: mounted {} ({} entries)", path.filename().string(), m_mounts.back().size());
			}
			catch (const std::exception& error)
			{
				log::error("asset archives: failed to mount {}: {}", path.string(), error.what());
			}
		}

		// after every mount is in place, since the directory borrows them by address
		for (const hb::hba::archive& mount : m_mounts)
		{
			for (const hb::hba::entry* item : mount.entries())
			{
				m_directory.push_back({item->path, &mount, item});
			}
		}
		// stable, so a path two mounts share keeps mount order and the later mount still wins a group slot
		std::stable_sort(m_directory.begin(), m_directory.end(),
		                 [](const directory_entry& left, const directory_entry& right)
		                 { return left.path < right.path; });
	}

	std::span<const asset_archives::directory_entry> asset_archives::entries_under(std::string_view prefix) const
	{
		const std::string dir = std::string(prefix) + "/";
		const auto first = std::lower_bound(m_directory.begin(), m_directory.end(), std::string_view(dir),
		                                    [](const directory_entry& entry, std::string_view key)
		                                    { return entry.path < key; });
		auto last = first;
		while (last != m_directory.end() && last->path.starts_with(dir))
		{
			++last;
		}
		return {first, last};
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
		// dimensions and the whole frame table arrive with the archive's directory: no pixel byte is read
		const auto& sheet = std::get<hb::hba::spritesheet_meta>(item.meta);
		out.width = sheet.sheet_w;
		out.height = sheet.sheet_h;
		out.frames = sheet_frames(sheet);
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
		std::vector<group_hit> hits;
		std::int32_t max_index = -1;

		for (const directory_entry& entry : entries_under(prefix))
		{
			const std::int32_t index = sprite_group_entry_index(entry.path, dir);
			if (index < 0)
			{
				continue;
			}
			hits.push_back({index, entry.archive, entry.item});
			max_index = std::max(max_index, index);
		}

		if (max_index < 0)
		{
			return {};
		}

		// Dense, gap-preserving slot list: a skipped sprite stays an empty slot at its own index.
		std::vector<sprite_sheet_slot> slots(static_cast<std::size_t>(max_index) + 1);
		for (const group_hit& h : hits)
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
		// the eager loader IS the lazy one materialized, so the slot scan has exactly one implementation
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
		// first mount holding the exact path wins
		for (const hb::hba::archive& mount : m_mounts)
		{
			if (const hb::hba::entry* item = mount.find(path))
			{
				return materialize_slot(describe_sprite(mount, *item));
			}
		}
		return {};
	}

	std::vector<std::uint8_t> asset_archives::read_data(std::string_view path) const
	{
		for (const hb::hba::archive& mount : m_mounts)
		{
			if (mount.contains(path))
			{
				return mount.materialize(path);
			}
		}
		return {};
	}

	bool asset_archives::contains_group(std::string_view prefix) const
	{
		return !entries_under(prefix).empty();
	}

	bool asset_archives::contains(std::string_view path) const
	{
		for (const hb::hba::archive& mount : m_mounts)
		{
			if (mount.contains(path))
			{
				return true;
			}
		}
		return false;
	}

} // namespace hb::client
