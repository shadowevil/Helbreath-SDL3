#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	class asset_archives;
	class renderer;
	class shadow_caster;
	class sprite_collection;
} // namespace hb::client

// HB-0722: data/object_art.json (tiles.hba) maps a display id to its own sheet and first frame, so dynamic objects
// (trees, ore rocks, animated objects) live in sprites/dynamic_objects/<kind>/ without renumbering any display id. An
// id not listed keeps its stride cell in sprites/objects (shared/game/tile_geometry.h object_sheet_cell_of).
namespace hb::client::object_art
{
	inline constexpr std::string_view table_path = "data/object_art.json";

	// Sheets beside an object's own sheet, by name suffix: its tint mask (frame for frame) and a felled tree's art.
	inline constexpr std::string_view mask_suffix = "_mask";
	inline constexpr std::string_view stump_suffix = "_stump";

	// Each listed sheet takes three consecutive slots of the dynamic sprite collection: its art, stump and mask.
	inline constexpr std::size_t stump_slot_offset = 1;
	inline constexpr std::size_t mask_slot_offset = 2;
	inline constexpr std::size_t slots_per_sheet = 3;

	struct sheet
	{
		std::string folder; // the entry path up to the last '/'
		std::array<std::string, slots_per_sheet> names; // art, stump, mask entry names inside `folder`
		std::size_t slot = 0; // the art's slot; the stump and mask follow it
	};

	struct entry
	{
		std::uint16_t display_id = 0;
		std::size_t first_frame = 0;
		std::size_t sheet_index = 0; // into sheets()
	};

	// Parses the archive entry into the process-wide table. False (table emptied) when missing or malformed.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The listed display id's entry, or nullptr (it draws from its stride cell).
	[[nodiscard]] const entry* find(std::uint16_t display_id);

	// The art slot of a listed display id's own sheet.
	[[nodiscard]] std::size_t slot_of(const entry& listed);

	// Every distinct listed sheet, in slot order (the pivot reload walks it).
	[[nodiscard]] const std::vector<sheet>& sheets();

	// Decodes every listed sheet with its stump and mask into `sprites` and `shadows` (one decode feeds both); the
	// art sheets that have a mask and the masks keep their pixels for runtime tints. False when nothing loaded.
	[[nodiscard]] bool load_art(renderer& target, const asset_archives& archives, sprite_collection& sprites,
	                            shadow_caster& shadows);
} // namespace hb::client::object_art
