#pragma once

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

	// the item icon sheets' asset group, and the sprite slots the gendered_view frame indices index into
	inline constexpr std::string_view item_atlas_group = "sprites/item_atlases";
	inline constexpr std::size_t ground_atlas_sprite = 0;
	inline constexpr std::size_t pack_atlas_sprite = 1;
	inline constexpr std::size_t equip_atlas_sprite = 2;
	inline constexpr std::size_t atlas_sprite_count = 3;
	// HB-0441: the tint masks live in their own atlas sprite after the three art sheets; a view's *_tint_mask_frame
	// indexes it
	inline constexpr std::size_t tint_mask_atlas_sprite = 3;

	// an item model's sprite group is this prefix plus item_display::model
	inline constexpr std::string_view model_group_prefix = "sprites/items/";

	inline constexpr int no_frame = -1; // an atlas frame the view does not have

	// One sex's view of an item display: its atlas frame indices. The on-character model is a separate pak.
	struct gendered_view
	{
		bool present = false; // false = this sex has no view (the piece is gender-locked the other way)
		int ground_frame = no_frame;
		int pack_frame = no_frame;
		int equip_frame = no_frame;
		// HB-0441: each frame's tint mask, a same-sized frame of the mask atlas (white = recolor, black = keep);
		// no_frame = the whole frame recolors when the item has a tint. Masks are only ever referenced, never drawn.
		int ground_tint_mask_frame = no_frame;
		int pack_tint_mask_frame = no_frame;
		int equip_tint_mask_frame = no_frame;

		// the frame and its tint mask for one of the atlas sprites (ground / pack / equip_atlas_sprite)
		[[nodiscard]] int frame_in(std::size_t atlas_sprite) const;
		[[nodiscard]] int tint_mask_in(std::size_t atlas_sprite) const;
	};

	// A renderable item look, keyed by display_id; an empty model is icon-only (potions, rings, gems).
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

	// the pack icon or (equip_view) the paper-doll overlay frame for a wearer sex, or no_frame; the one
	// resolver the inventory and the Character window share
	[[nodiscard]] int frame_for(int display_id, int sex, bool equip_view);

	// HB-0441: the tint mask of the frame frame_for picks (no_frame = the whole frame recolors)
	[[nodiscard]] int tint_mask_for(int display_id, int sex, bool equip_view);

} // namespace hb::client::item_catalog
