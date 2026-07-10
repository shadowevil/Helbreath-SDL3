#include "asset_archives.h"

#include "shared/util/log.h"

#include <charconv>
#include <system_error>
#include <utility>

namespace hb::client
{
namespace
{

// The category archives, in mount order. All are file-backed and cheap to mount; the big split
// minimaps archive costs only its directory until an entry is materialized.
constexpr const char* category_names[] = {"general",  "items",  "entities",
                                          "tiles",    "sounds", "minimaps",
                                          "effects"}; // spell/combat effect sheets (effects.hba)

// Parses a sprite group's numeric leaf ("00", "07", "100"); returns -1 when not a plain integer.
[[nodiscard]] long parse_index(std::string_view text)
{
	if (text.empty())
	{
		return -1;
	}
	long value = 0;
	const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
	if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value < 0)
	{
		return -1;
	}
	return value;
}

} // namespace

asset_archives::asset_archives(std::filesystem::path data_dir) : m_data_dir(std::move(data_dir))
{
	for (const char* name : category_names)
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
			m_mounts.push_back({name, hb::hba::archive::mount(path)});
			log::info("asset archives: mounted {} ({} entries)", path.filename().string(),
			          m_mounts.back().archive.size());
		}
		catch (const std::exception& error)
		{
			log::error("asset archives: failed to mount {}: {}", path.string(), error.what());
		}
	}
}

loaded_sprite asset_archives::decode_sprite(const hb::hba::archive& archive,
                                            const hb::hba::entry& item) const
{
	loaded_sprite out;
	if (item.type() != hb::hba::entry_type::spritesheet)
	{
		return out; // a non-sheet entry under a sprite prefix is not expected; render empty
	}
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
	out.rgba = archive.materialize(item.path); // read + decode the pixels from disk on demand
	return out;
}

std::vector<loaded_sprite> asset_archives::load_group(std::string_view prefix) const
{
	const std::string dir = std::string(prefix) + "/";

	struct hit
	{
		long index;
		const hb::hba::archive* archive;
		const hb::hba::entry* item;
	};
	std::vector<hit> hits;
	long max_index = -1;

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
			const long index = parse_index(leaf);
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
	std::vector<loaded_sprite> sprites(static_cast<std::size_t>(max_index) + 1);
	for (const hit& h : hits)
	{
		sprites[static_cast<std::size_t>(h.index)] = decode_sprite(*h.archive, *h.item);
	}
	return sprites;
}

std::vector<loaded_sprite> asset_archives::load_split_group(std::string_view base) const
{
	std::vector<loaded_sprite> result;
	const std::string base_str(base);
	bool any = false;
	for (int part = 1;; ++part)
	{
		std::vector<loaded_sprite> group = load_group(base_str + std::to_string(part));
		if (group.empty())
		{
			break;
		}
		any = true;
		for (loaded_sprite& sprite : group)
		{
			result.push_back(std::move(sprite));
		}
	}
	if (!any)
	{
		return load_group(base); // single, un-split group
	}
	return result;
}

loaded_sprite asset_archives::load_sprite(std::string_view path) const
{
	// A single sprite sheet at an EXACT path (not a numbered group like load_group): effects.hba stores
	// one sheet per effect at sprites/effects/<id>. First mount that has it wins.
	for (const mounted_archive& mount : m_mounts)
	{
		if (const hb::hba::entry* item = mount.archive.find(path))
		{
			return decode_sprite(mount.archive, *item);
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
