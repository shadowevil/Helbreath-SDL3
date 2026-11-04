#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	class asset_archives;
}

namespace hb::client::item_catalog
{

	// HB-0458: the item icon sheets are NAMED entries of this group, loaded by name into fixed sprite slots: the
	// three art sheets the gendered_view frame indices index, then each one's tint-mask sheet
	inline constexpr std::string_view item_atlas_group = "sprites/item_atlases";
	inline constexpr std::size_t ground_atlas_sprite = 0;
	inline constexpr std::size_t inventory_atlas_sprite = 1;
	inline constexpr std::size_t equip_atlas_sprite = 2;
	inline constexpr std::size_t atlas_sprite_count = 3;
	// a tint mask is index-aligned: frame N of an art sheet's mask sheet (white = recolor, black = keep) masks
	// frame N of the art; a frame past the mask sheet or of another size has no mask (the whole frame recolors)
	inline constexpr auto atlas_sheet_names = std::to_array<std::string_view>(
		{"ground", "inventory", "equip", "ground_mask", "inventory_mask", "equip_mask"});

	// the mask sheet's sprite slot for an art sheet's slot
	[[nodiscard]] constexpr std::size_t tint_mask_sprite_of(std::size_t atlas_sprite)
	{
		return atlas_sprite + atlas_sprite_count;
	}

	// the archive entry path of a sprite slot's sheet ("sprites/item_atlases/<name>")
	[[nodiscard]] std::string atlas_sheet_path(std::size_t atlas_sprite);

	// an item model's sprite group is this prefix plus item_display::model
	inline constexpr std::string_view model_group_prefix = "sprites/items/";

	inline constexpr int no_frame = -1; // an atlas frame the view does not have

	// One sex's view of an item display: its atlas frame indices (each frame's tint mask is the same index of the
	// matching mask sheet). The on-character model is a separate pak.
	struct gendered_view
	{
		bool present = false; // false = this sex has no view (the piece is gender-locked the other way)
		int ground_frame = no_frame;
		int inventory_frame = no_frame;
		int equip_frame = no_frame;

		// the frame for one of the art sheets (ground / inventory / equip_atlas_sprite)
		[[nodiscard]] int frame_in(std::size_t atlas_sprite) const;
	};

	// A renderable item look, keyed by display_id; an empty model is icon-only (potions, rings, gems).
	struct item_display
	{
		std::uint16_t display_id = 0;
		std::string model;
		std::string effect; // HB-0861: an effects.json id played on the wielder's tile at each melee swing (empty = none)
		gendered_view male;
		gendered_view female;

		// the view to draw for a character of the given sex, falling back to the other sex's view for a
		// gender-locked piece. nullptr only when the display has neither view.
		[[nodiscard]] const gendered_view* view_for(int sex) const;

	private:
		static constexpr int male_sex_index = 0;
		static constexpr int female_sex_index = 1;
	};

	// the loaded catalog: every display, indexed by display_id
	struct catalog_store
	{
		std::vector<item_display> displays;
		std::unordered_map<int, std::size_t> by_id;
	};

	// false only when items.json is missing or unparseable (fatal at boot)
	[[nodiscard]] bool load(const std::filesystem::path& items_file);

	// Same, from already-read bytes (the .hba data entry). Empty bytes are treated as a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// Checks frames against the atlas, model groups against the archives, and display_id uniqueness. False only
	// on an out-of-range frame or a duplicate id; a missing model group is a warning.
	[[nodiscard]] bool verify(const asset_archives& archives);

	[[nodiscard]] const item_display* get(int display_id);
	[[nodiscard]] std::size_t size();

	// the inventory icon or (equip_view) the paper-doll overlay frame for a wearer sex, or no_frame; the one
	// resolver the inventory and the Character window share
	[[nodiscard]] int frame_for(int display_id, int sex, bool equip_view);

} // namespace hb::client::item_catalog
