#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace hb::client
{
	class asset_archives;
}

namespace hb::client::item_catalog
{

	// item_atlases.pak sprite-slot order: 0 = ground icons, 1 = pack/inventory icons, 2 = equip overlays. The
	// gendered_view frame indices below index INTO these sprites (ground/pack -> 0/1, equip -> 2). Public so a
	// renderer (the inventory panel) can pick the right slot of the item_atlases collection to draw a frame.
	inline constexpr std::size_t ground_atlas_sprite = 0;
	inline constexpr std::size_t pack_atlas_sprite = 1;
	inline constexpr std::size_t equip_atlas_sprite = 2;
	inline constexpr std::size_t atlas_sprite_count = 3;

	// One sex's view of an item display: the atlas frame indices, or -1 when that frame is absent.
	// ground/pack index item_atlases sprites 0/1 (inventory + ground icons); equip indexes sprite 2
	// (the paper-doll overlay). The on-character animated MODEL is a separate per-item pak (see model).
	struct gendered_view
	{
		bool present = false; // false = this sex has no view (the piece is gender-locked the other way)
		int ground_frame = -1;
		int pack_frame = -1;
		int equip_frame = -1;
	};

	// A renderable item look, keyed by display_id. model names the on-character pak (empty = icon-only:
	// no paper-doll, just the inventory/ground icon - potions, rings, gems).
	struct item_display
	{
		std::uint16_t display_id = 0;
		std::string model;
		gendered_view male;
		gendered_view female;

		// the view to draw for a character of the given sex, falling back to the other sex's view for a
		// gender-locked piece. nullptr only when the display has neither view.
		[[nodiscard]] const gendered_view* view_for(int sex) const;

	private:
		static constexpr int male_sex_index = 0;
		static constexpr int female_sex_index = 1;
	};

	// Parse the display catalog from items.json into the process-wide store. Returns false only when the
	// file is missing or unparseable (fatal at boot). Logs the entry count.
	[[nodiscard]] bool load(const std::filesystem::path& items_file);

	// Same, from already-read bytes (the .hba data entry). Empty bytes are treated as a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// Verify the loaded catalog is ready to render: every frame index sits within the item atlas, every
	// referenced model has a sprite group in the archive set, and no display_id repeats. Logs a readiness
	// summary and each problem. Returns true when no HARD problem is present (out-of-range frame or duplicate
	// id); missing model groups are warnings, not failures. Reads the atlas group once from the archive set.
	[[nodiscard]] bool verify(const asset_archives& archives);

	[[nodiscard]] const item_display* get(int display_id);
	[[nodiscard]] const item_display* get_by_model(std::string_view model);
	[[nodiscard]] std::size_t size();

	// The atlas frame for an item's display, for the given wearer sex: the pack icon (equip_view = false) or the
	// on-doll equip overlay (equip_view = true), or -1 when the display / view is unknown. The one resolver the
	// inventory, the Character paper-doll, and its slots share instead of each re-walking get()->view_for().
	[[nodiscard]] int frame_for(int display_id, int sex, bool equip_view);

} // namespace hb::client::item_catalog
