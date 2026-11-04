#include "item_art.h"

#include "appearance_colors.h"
#include "content_cache.h"
#include "item_catalog.h"

#include "shared/game/affix.h" // affix_color_of: dye > affix > type

#include <unordered_map>

namespace hb::client::item_art
{
#ifdef DEF_CLAUDE_TESTING
	// A free-function API, so the testing override has no class to live in; the anonymous namespace is its only
	// encapsulation (as item_catalog's store).
	namespace
	{
		std::unordered_map<int, appearance::palette_tint>& forced_tints()
		{
			static std::unordered_map<int, appearance::palette_tint> tints;
			return tints;
		}
	} // namespace

	void force_tint(int display_id, std::optional<appearance::palette_tint> tint)
	{
		if (tint.has_value())
		{
			forced_tints()[display_id] = *tint;
		}
		else
		{
			forced_tints().erase(display_id);
		}
	}
#endif

	appearance::item_color color_of_item(const content_cache& content, int item_id)
	{
		const hb::shared::net::item_cache_row* def =
			item_id > 0 ? content.item_of(static_cast<std::uint16_t>(item_id)) : nullptr;
		return appearance::item_color{def != nullptr ? def->color_id : std::uint16_t{0},
		                              hb::shared::game::appearance_usage::item};
	}

	appearance::item_color color_of_piece(const content_cache& content, int item_id, std::uint16_t wire_color_id)
	{
		if (wire_color_id != 0)
		{
			return appearance::item_color{wire_color_id, hb::shared::game::appearance_usage::item};
		}
		return color_of_item(content, item_id);
	}

	appearance::item_color color_of_copy(const content_cache& content, int item_id, std::uint16_t dye_id, int affix_id)
	{
		namespace game = hb::shared::game;
		// decision #2: the tint is the affix's attribute's
		const hb::shared::net::affix_cache_row* affix = content.affix_of(affix_id);
		const hb::shared::net::affix_attribute_cache_row* attribute =
			affix != nullptr ? content.affix_attribute_of(*affix) : nullptr;
		const int affix_color = attribute != nullptr ? attribute->color_id : 0;
		const int type_color = color_of_item(content, item_id).id;
		// an affix tints weapons only (melee or ranged, as in 1999): armour and shields keep their own colour
		const hb::shared::net::item_cache_row* def =
			item_id > 0 ? content.item_of(static_cast<std::uint16_t>(item_id)) : nullptr;
		const game::affix_item_class item_class =
			def != nullptr ? game::affix_item_class_of(def->item_type, def->item_sub_type, def->equip_position,
			                                           def->max_stack, def->ammo_sub_type)
			               : game::affix_item_class::none;
		return appearance::item_color{
			static_cast<std::uint16_t>(game::affix_color_of(dye_id, affix_color, type_color, item_class)),
			game::appearance_usage::item};
	}

	std::optional<appearance::palette_tint> tint_for(int display_id, const appearance::item_color& piece_color)
	{
#ifdef DEF_CLAUDE_TESTING
		const std::unordered_map<int, appearance::palette_tint>& tints = forced_tints();
		if (const auto own = tints.find(display_id); own != tints.end())
		{
			return own->second;
		}
		if (const auto every = tints.find(any_display); every != tints.end())
		{
			return every->second;
		}
#else
		static_cast<void>(display_id);
#endif
		if (piece_color.id == 0)
		{
			return std::nullopt;
		}
		return appearance::color_of(piece_color.usage, piece_color.id);
	}

	frame_ref resolve(renderer& target, sprite_collection& atlases, std::size_t atlas_sprite, int display_id,
	                  int frame, const appearance::item_color& piece_color)
	{
		sprite& atlas = atlases[atlas_sprite];
		const frame_ref plain{&atlas, static_cast<std::size_t>(frame)};
		const std::optional<appearance::palette_tint> tint = tint_for(display_id, piece_color);
		if (!tint.has_value() || frame < 0)
		{
			return plain;
		}
		// HB-0458: the mask is the same frame index of the art sheet's mask sheet, when it has one of the frame's size
		sprite* masks = atlases.find(item_catalog::tint_mask_sprite_of(atlas_sprite));
		int mask = sprite::no_mask;
		if (masks != nullptr && static_cast<std::size_t>(frame) < masks->get_frame_count())
		{
			const hb::shared::sprite_sheet::sprite_frame art_frame = atlas.get_frame(static_cast<std::size_t>(frame));
			const hb::shared::sprite_sheet::sprite_frame mask_frame = masks->get_frame(static_cast<std::size_t>(frame));
			if (mask_frame.width != 0 && mask_frame.width == art_frame.width && mask_frame.height == art_frame.height)
			{
				mask = frame;
			}
		}
		sprite* tinted = atlas.recolored(target, static_cast<std::size_t>(frame),
		                                 masks != nullptr ? *masks : atlas, mask, *tint);
		return tinted != nullptr ? frame_ref{tinted, 0} : plain;
	}

} // namespace hb::client::item_art
