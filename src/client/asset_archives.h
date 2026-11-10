#pragma once

#include "shared/game/sprite_sheet.h"

#include "hba/archive.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	constexpr std::string_view archive_file_extension = ".hba";

	// The slot index a sprite-group leaf names ("00", "07", "100"), or -1 when it is not a plain non-negative
	// integer. THE entry -> slot rule, shared with the live-pivot reload so the two cannot drift.
	[[nodiscard]] std::int32_t sprite_group_index(std::string_view leaf);

	// The slot a DIRECT "<group_dir>NN" entry fills (group_dir ends in '/'), or -1 for any other path.
	[[nodiscard]] std::int32_t sprite_group_entry_index(std::string_view path, std::string_view group_dir);

	// A sheet's frame table (atlas rect + pivot) from its entry meta, in the client's own frame type.
	[[nodiscard]] std::vector<hb::shared::sprite_sheet::sprite_frame> sheet_frames(const hb::hba::spritesheet_meta& sheet);

	// One sheet's GEOMETRY without its pixels, read from the mounted directory at no pixel cost, plus the
	// handle to decode them later. is_gap() is the gap test; never test an undecoded pixel buffer for one.
	struct sprite_sheet_slot
	{
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames; // empty for a gap slot
		int width = 0;
		int height = 0;

		// NON-OWNING: borrows the asset_archives that produced this slot, whose mount list never changes after
		// construction. Null exactly when this is a gap slot.
		const hb::hba::archive* source = nullptr;
		std::string source_path;

		[[nodiscard]] bool is_gap() const { return source == nullptr; }

		// Reads + DECODES this sheet's RGBA8 pixels now (empty for a gap). Not cached - each call re-reads.
		// Propagates the archive's own read/decode exceptions.
		[[nodiscard]] std::vector<std::uint8_t> materialize_pixels() const;
	};

	// One former pak sprite, decoded from the .hba set: raw RGBA ready to upload, frame table from the entry
	// meta. The EAGER shape - pixels always read, so empty() is a valid gap test.
	struct loaded_sprite
	{
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames; // empty for a gap slot
		std::vector<std::uint8_t> rgba;                    // sheet pixels, RGBA8 (empty for a gap)
		int width = 0;
		int height = 0;

		[[nodiscard]] bool empty() const { return rgba.empty(); }
	};

	// Read-only, lazy mount of the client's archive set (<runtime>/data/*.hba). A logical pak "X.pak" is the
	// entry group "<prefix>/NN", rebuilt gap-preserving so every original sprite index stays addressable.
	class asset_archives
	{
	public:
		// Mounts every category archive found under data_dir. A missing archive is skipped (logged),
		// so a partial set still boots and only the missing content renders empty.
		explicit asset_archives(const std::filesystem::path& data_dir);

		// Process-wide key for encrypted archives (32 bytes, copied). Set before any mount; an empty span
		// clears it, and an empty key mounts exactly as before. Used by every client .hba mount.
		static void set_mount_key(std::span<const std::uint8_t> key);

		// The stored key; empty when none was set.
		[[nodiscard]] static std::span<const std::uint8_t> mount_key();

		// Pinned in place: slots and the merged directory borrow the mounts by address.
		asset_archives(const asset_archives&) = delete;
		asset_archives& operator=(const asset_archives&) = delete;
		asset_archives(asset_archives&&) = delete;
		asset_archives& operator=(asset_archives&&) = delete;

		// The ordered, gap-preserving sprite list of group "<prefix>" (empty when it holds nothing). EAGER:
		// every sheet decodes here; use load_group_slots only for a known subset asked for during a load.
		[[nodiscard]] std::vector<loaded_sprite> load_group(std::string_view prefix) const;

		// Loads ONE sheet at an exact entry path (effects.hba packs one sheet per effect at
		// sprites/effects/<id>). Empty loaded_sprite when the path is absent.
		[[nodiscard]] loaded_sprite load_sprite(std::string_view path) const;

		// load_group's slot list WITHOUT pixels - frames and dimensions from the mounted directory, each slot
		// decoding its own sheet on demand (the per-map tile atlas).
		[[nodiscard]] std::vector<sprite_sheet_slot> load_group_slots(std::string_view prefix) const;

		// The slot lists of split groups "<base>1", "<base>2", ... concatenated with global indices kept (the
		// original split tile sets); load_group_slots(base) when there is no "1".
		[[nodiscard]] std::vector<sprite_sheet_slot> load_split_group_slots(std::string_view base) const;

		// Raw bytes of a data entry (json / ttf / ogg), read on demand. Empty if absent.
		[[nodiscard]] std::vector<std::uint8_t> read_data(std::string_view path) const;

		// Whether any mounted archive holds an entry at exactly path.
		[[nodiscard]] bool contains(std::string_view path) const;

		// Whether any archive holds a "<prefix>/..." entry - a cheap existence test that reads no pixels.
		[[nodiscard]] bool contains_group(std::string_view prefix) const;

	private:
		// The category archives, in mount order; effects.hba holds the spell/combat effect sheets, models.hba the 3D
		// player models (.glb) and their data/player_models.json.
		static constexpr auto category_names = std::to_array<std::string_view>(
			{"general", "items", "entities", "tiles", "sounds", "minimaps", "effects", "models"});

		// One mounted entry in the merged directory; a path held by two mounts appears once per mount.
		struct directory_entry
		{
			std::string_view path; // borrows the entry's own path
			const hb::hba::archive* archive = nullptr;
			const hb::hba::entry* item = nullptr;
		};

		// One direct "<prefix>/NN" entry found while scanning a group.
		struct group_hit
		{
			std::int32_t index = 0;
			const hb::hba::archive* archive = nullptr;
			const hb::hba::entry* item = nullptr;
		};

		// The entries under "<prefix>/" in the merged directory, by path then mount order.
		[[nodiscard]] std::span<const directory_entry> entries_under(std::string_view prefix) const;

		// Builds one slot from an entry's META alone - no pixel read.
		[[nodiscard]] static sprite_sheet_slot describe_sprite(const hb::hba::archive& archive,
		                                                       const hb::hba::entry& item);

		// A slot plus its pixels, read now. The eager loaders are exactly this over the slot list.
		[[nodiscard]] static loaded_sprite materialize_slot(sprite_sheet_slot&& slot);

		// Built once, in the constructor, and never mutated afterwards - sprite_sheet_slot::source borrows into it.
		std::vector<hb::hba::archive> m_mounts;
		// Every mount's entries merged and sorted once, so a group scan is a range lookup rather than a walk
		// of every archive (whose entries() sorts on each call).
		std::vector<directory_entry> m_directory;
	};

} // namespace hb::client
