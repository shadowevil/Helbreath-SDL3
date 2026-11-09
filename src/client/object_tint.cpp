#include "object_tint.h"

#include "appearance_colors.h"

#include "shared/game/appearance.h"

namespace hb::client::object_tint
{
	namespace game = hb::shared::game;

	sprite* tinted_art(renderer& target, sprite& art, std::size_t frame, const sprite* masks, std::uint16_t color_id)
	{
		if (color_id == 0 || frame >= art.get_frame_count())
		{
			return nullptr;
		}
		// the mask is the same frame index of the mask sheet, used only when it is the frame's size
		int mask = sprite::no_mask;
		if (masks != nullptr && frame < masks->get_frame_count())
		{
			const hb::shared::sprite_sheet::sprite_frame art_frame = art.get_frame(frame);
			const hb::shared::sprite_sheet::sprite_frame mask_frame = masks->get_frame(frame);
			if (mask_frame.width == art_frame.width && mask_frame.height == art_frame.height)
			{
				mask = static_cast<int>(frame);
			}
		}
		const appearance::palette_tint tint = appearance::color_of(game::appearance_usage::object, color_id);
		return art.recolored(target, frame, masks != nullptr ? *masks : art, mask, tint);
	}

} // namespace hb::client::object_tint
