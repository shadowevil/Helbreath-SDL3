#include "object_tint.h"

#include "appearance_colors.h"

#include "shared/game/tile_geometry.h"

#include <string_view>
#include <vector>

namespace hb::client::object_tint
{
	namespace game = hb::shared::game;

	bool load_object_art(renderer& target, const asset_archives& archives, sprite_collection& sprites,
	                     std::string_view art_group)
	{
		// the masks first: which art sheets keep their pixels follows from which mask sheets exist. A missing mask
		// group only leaves the tinted objects whole-sprite recoloured, so it is not a load failure
		static_cast<void>(sprites.load_group(target, archives, object_mask_group, object_mask_slot_base, false,
		                                     sprite_collection::native_render_density, ui_smoothing::never, true));
		std::vector<std::size_t> keep_art_sheets;
		for (std::size_t slot = object_mask_slot_base; slot < sprites.slot_count(); ++slot)
		{
			if (sprites.find(slot) != nullptr)
			{
				keep_art_sheets.push_back(slot - object_mask_slot_base);
			}
		}
		return sprites.load_group(target, archives, art_group, 0, false, sprite_collection::native_render_density,
		                          ui_smoothing::never, false, keep_art_sheets);
	}

	sprite* tinted_art(renderer& target, sprite_collection& sprites, std::uint16_t display_id,
	                   std::uint16_t color_id)
	{
		if (display_id == 0 || color_id == 0)
		{
			return nullptr;
		}
		const game::object_sheet_cell cell = game::object_sheet_cell_of(display_id);
		sprite* art = sprites.find(cell.sprite);
		sprite* masks = sprites.find(object_mask_slot_base + cell.sprite);
		if (art == nullptr || cell.frame >= art->get_frame_count())
		{
			return nullptr;
		}
		// the mask is the same frame index of the art sheet's mask sheet, used only when it is the frame's size
		int mask = sprite::no_mask;
		if (masks != nullptr && cell.frame < masks->get_frame_count())
		{
			const hb::shared::sprite_sheet::sprite_frame art_frame = art->get_frame(cell.frame);
			const hb::shared::sprite_sheet::sprite_frame mask_frame = masks->get_frame(cell.frame);
			if (mask_frame.width == art_frame.width && mask_frame.height == art_frame.height)
			{
				mask = cell.frame;
			}
		}
		const appearance::palette_tint tint = appearance::color_of(game::appearance_usage::object, color_id);
		return art->recolored(target, cell.frame, masks != nullptr ? *masks : *art, mask, tint);
	}

} // namespace hb::client::object_tint
