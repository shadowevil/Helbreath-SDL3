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

	// The slot index a sprite-group leaf names ("00", "07", "100"), or -1 when the leaf is not a plain
	// non-negative integer. THE rule that maps an archive entry "<prefix>/NN" onto a collection slot, shared
	// rather than re-derived: the live-pivot reload reads that same mapping back out of a .hba on disk
	// (pivot_reload.h), and a second copy of it would be free to drift from the one the loader uses.
	[[nodiscard]] std::int32_t sprite_group_index(std::string_view leaf);

	// One sheet's GEOMETRY - frame table and dimensions - WITHOUT its pixels, plus the handle needed to
	// read them later. Everything here comes from the archive's mounted DIRECTORY (entry meta), so a
	// whole group of these costs no pixel read at all: the expensive part is the decode, and it happens
	// only when materialize_pixels() is called. That is what lets a consumer which needs only some of a
	// group's sheets pay for only those (the 44-sheet tile group decodes to ~194 MB of RGBA, while a map
	// references at most 19 of them).
	//
	// GAP and NOT-YET-DECODED are different facts and must stay different. is_gap() is the honest gap
	// test - the converter skipped that slot, so there is no entry to read - and it answers without
	// touching pixels. "Pixels not fetched yet" is simply the caller not having called
	// materialize_pixels(). Never fold the two together by testing a pixel buffer for emptiness: that is
	// what loaded_sprite::empty() means, and it may only mean it because a loaded_sprite is always
	// eagerly decoded.
	struct sprite_sheet_slot
	{
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames; // empty for a gap slot
		int width = 0;
		int height = 0;

		// The mount holding this sheet's pixels, and its entry path within that mount. NON-OWNING: it
		// borrows the asset_archives that produced this slot and stays valid only for that object's
		// lifetime. Safe because asset_archives builds its mount list once, in its constructor, and never
		// touches it again - so no later insertion can move the archive this points at. Null exactly when
		// this is a gap slot.
		const hb::hba::archive* source = nullptr;
		std::string source_path;

		[[nodiscard]] bool is_gap() const { return source == nullptr; }

		// Reads + DECODES this sheet's pixels from the archive now: RGBA8, width * height * 4 bytes.
		// Empty for a gap slot. Not cached - each call re-reads, so a caller that keeps the pixels holds
		// onto them itself. Propagates the archive's own read/decode exceptions.
		[[nodiscard]] std::vector<std::uint8_t> materialize_pixels() const;
	};

	// One former pak sprite, decoded from the .hba set. The client used to get an undecoded image
	// blob per pak sprite and run it through stb_image; the .hba stores raw RGBA sheets, so the
	// pixels arrive ready to upload and the frame table (atlas rect + pivot) comes from the entry
	// meta. A gap/placeholder slot (a sprite the converter skipped) is left empty.
	//
	// This is the EAGER shape: its pixels are always already read, which is what makes empty() a valid
	// gap test. A consumer that wants the pixels deferred takes sprite_sheet_slot instead.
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
	// only when its group is loaded. Frames and dimensions come from the mounted DIRECTORY, so they
	// are available without any pixel read at all (load_group_slots).
	class asset_archives
	{
	public:
		// Mounts every category archive found under data_dir. A missing archive is skipped (logged),
		// so a partial set still boots and only the missing content renders empty.
		explicit asset_archives(std::filesystem::path data_dir);

		// Reconstructs the ordered sprite list of a logical pak group "<prefix>" from its
		// "<prefix>/NN" entries: sized to (max index + 1), gaps left as empty sprites. Empty when the
		// prefix holds no entries.
		//
		// EAGER: every sheet in the group is decoded here. That is the right default - a consumer that
		// uploads or scans a whole group wants its pixels up front, and deferring them would turn a load
		// cost into a stall inside a frame. Use load_group_slots when, and only when, the consumer knows
		// which sheets it needs and asks for them during a load.
		[[nodiscard]] std::vector<loaded_sprite> load_group(std::string_view prefix) const;

		// Loads ONE sheet at an exact entry path (effects.hba packs one sheet per effect at
		// sprites/effects/<id>). Empty loaded_sprite when the path is absent.
		[[nodiscard]] loaded_sprite load_sprite(std::string_view path) const;

		// The same ordered, gap-preserving slot list as load_group, but WITHOUT the pixels: frames and
		// dimensions only, each slot carrying the handle to decode its own sheet on demand. Costs no
		// pixel read - the whole list comes from the mounted directory.
		//
		// For a consumer that needs a KNOWN SUBSET of a large group and asks for it during a load
		// (the per-map tile atlas). Not a general replacement for load_group: see that overload.
		[[nodiscard]] std::vector<sprite_sheet_slot> load_group_slots(std::string_view prefix) const;

		// Concatenates the pixel-less slot lists of split groups "<base>1", "<base>2", ... preserving
		// global sprite indices (the .hba equivalent of the original split-sheet tile sets). Falls back
		// to load_group_slots(base) when there is no "1".
		[[nodiscard]] std::vector<sprite_sheet_slot> load_split_group_slots(std::string_view base) const;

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

		// Builds one slot from an entry's META alone - no pixel read. Static because it needs nothing
		// from the mount list beyond the archive it is handed.
		[[nodiscard]] static sprite_sheet_slot describe_sprite(const hb::hba::archive& archive,
		                                                       const hb::hba::entry& item);

		// A slot plus its pixels, read now. The eager loaders are exactly this over the slot list.
		[[nodiscard]] static loaded_sprite materialize_slot(sprite_sheet_slot&& slot);

		std::filesystem::path m_data_dir;

		// Built once, in the constructor, and never mutated afterwards - sprite_sheet_slot::source
		// borrows into it, so an insertion after construction would dangle every outstanding slot.
		std::vector<mounted_archive> m_mounts;
	};

} // namespace hb::client
