#pragma once

#include "shared/game/sprite_sheet.h"

#include "hba/archive.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

// One former pak sprite, decoded from the .hba set. The client used to get an undecoded image
// blob per pak sprite and run it through stb_image; the .hba stores raw RGBA sheets, so the
// pixels arrive ready to upload and the frame table (atlas rect + pivot) comes from the entry
// meta. A gap/placeholder slot (a sprite the converter skipped) is left empty.
struct loaded_sprite
{
	std::vector<hb::shared::sprite_sheet::sprite_frame> frames; // empty for a gap slot
	std::vector<std::uint8_t> rgba;                    // sheet pixels, RGBA8 (empty for a gap)
	int width = 0;
	int height = 0;

	[[nodiscard]] bool empty() const { return rgba.empty(); }
};

// Read-only mount of the client's shipping archive set (<runtime>/data/*.hba), the drop-in
// replacement for the loose .pak tree.
//
// A logical pak "X.pak" becomes the GROUP of entries "<prefix>/NN" inside one archive; a split
// pak (tiles1/tiles2) is the concatenation of adjacent groups. The converter keeps each sprite's
// ORIGINAL index even when it skips an empty slot, so load_group rebuilds a dense, gap-preserving
// slot list - the slot order the whole client addresses by (asset_ids.h, tile/object arithmetic,
// player action layout) is preserved exactly.
//
// Backed by hb::hba::mount (file-backed, lazy): mounting every archive - including the ~450MB
// split minimaps - costs kilobytes of RAM, and a sprite's pixels are read + decoded from disk
// only when its group is loaded.
class asset_archives
{
public:
	// Mounts every category archive found under data_dir. A missing archive is skipped (logged),
	// so a partial set still boots and only the missing content renders empty.
	explicit asset_archives(std::filesystem::path data_dir);

	// Reconstructs the ordered sprite list of a logical pak group "<prefix>" from its
	// "<prefix>/NN" entries: sized to (max index + 1), gaps left as empty sprites. Empty when the
	// prefix holds no entries.
	[[nodiscard]] std::vector<loaded_sprite> load_group(std::string_view prefix) const;

	// Loads ONE sheet at an exact entry path (effects.hba packs one sheet per effect at
	// sprites/effects/<id>). Empty loaded_sprite when the path is absent.
	[[nodiscard]] loaded_sprite load_sprite(std::string_view path) const;

	// Concatenates split groups "<base>1", "<base>2", ... preserving global sprite indices
	// (the .hba equivalent of the original split-sheet tile sets). Falls back to load_group(base)
	// when there is no "1".
	[[nodiscard]] std::vector<loaded_sprite> load_split_group(std::string_view base) const;

	// Raw bytes of a data entry (json / ttf / ogg), read on demand. Empty if absent.
	[[nodiscard]] std::vector<std::uint8_t> read_data(std::string_view path) const;

	// Whether any mounted archive holds an entry at exactly path.
	[[nodiscard]] bool contains(std::string_view path) const;

	// Whether any mounted archive holds at least one "<prefix>/..." entry (a non-empty logical group).
	// Cheap: scans entry paths only, never materializes pixels - the existence test for a sprite group
	// (a model pak, an entity pak) without the cost of load_group's decode.
	[[nodiscard]] bool contains_group(std::string_view prefix) const;

	// True when at least one archive mounted (a fully missing data/ dir yields an empty set).
	[[nodiscard]] bool any_mounted() const { return !m_mounts.empty(); }

private:
	struct mounted_archive
	{
		std::string name;
		hb::hba::archive archive;
	};

	[[nodiscard]] loaded_sprite decode_sprite(const hb::hba::archive& archive,
	                                          const hb::hba::entry& item) const;

	std::filesystem::path m_data_dir;
	std::vector<mounted_archive> m_mounts;
};

} // namespace hb::client
