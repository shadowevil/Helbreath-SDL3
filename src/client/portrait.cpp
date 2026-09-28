#include "portrait.h"

#include "appearance_colors.h"
#include "item_catalog.h"
#include "item_ui_constants.h" // slot_anchor / doll_anchors / doll_anchor_offset (shared with the doll)
#include "screen.h"
#include "sprite.h"

#include "shared/game/item.h"

#include <cmath>

namespace hb::client
{
	namespace
	{
		namespace game = hb::shared::game;

		// the portrait centres on the figure's head: the doll layers (body + small pivot-positioned underwear /
		// hair overlays) are each scaled about a shared head reference so they keep their mutual alignment, and the
		// band around the head fills the disc. Tuned in doll-local pixels (the body frame is 47x139).
		constexpr float head_center_x = 28.0f;     // the head's centre column, this far right of the body frame's left
		                                           // edge (NOT the frame centre 23.5: the head sits right of centre and
		                                           // the wide shoulders/feet only make the FULL frame look symmetric)
		constexpr float head_center_y = 16.0f;     // the head's centre, this far below the body frame's top edge
		constexpr float portrait_head_px = 40.0f;  // the doll-local height that fills the disc (head + a little neck)
		constexpr float head_anchor_frac = 0.46f;  // the head centre sits this far down the disc

		// the on-doll equip anchor table + reference point live in item_ui_constants.h (doll_anchor_offset), the ONE
		// source shared with the Character sheet doll. An equip frame's on-figure position is that per-slot offset plus
		// the frame's own pivot; running it through the SAME head scaling as the base layers lands the piece on the
		// portrait exactly as it sits on the doll (the head reference cancels in the body-relative math).
	} // namespace

	portrait_compositor::portrait_compositor()
		: m_doll_male("portrait_doll_male"), m_doll_female("portrait_doll_female")
	{
	}

	sprite_collection& portrait_compositor::doll_for(screen_context& ctx, int sex)
	{
		if (sex == 1)
		{
			if (!m_female_loaded)
			{
				static_cast<void>(m_doll_female.load_group(ctx.target, ctx.archives, "sprites/equip_doll_female"));
				m_female_loaded = true;
			}
			return m_doll_female;
		}
		if (!m_male_loaded)
		{
			static_cast<void>(m_doll_male.load_group(ctx.target, ctx.archives, "sprites/equip_doll_male"));
			m_male_loaded = true;
		}
		return m_doll_male;
	}

	void portrait_compositor::draw(renderer& target, screen_context& ctx, const rect& dest,
	                               const hb::shared::game::appearance& look, std::span<const panel_item> worn)
	{
		if (dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		const int sex = look.sex % game::appearance_sex_count;
		sprite_collection& doll = doll_for(ctx, sex);
		const appearance::appearance_tints tints = appearance::tints_for(look);
		const hb::shared::sprite_sheet::sprite_frame body = doll[0].get_frame(0);
		if (body.logical_width() == 0 || body.logical_height() == 0)
		{
			return;
		}
		const int hair = look.hair_style % game::appearance_hair_style_count;
		const hb::shared::sprite_sheet::sprite_frame underwear = doll[1].get_frame(0);
		const hb::shared::sprite_sheet::sprite_frame hair_frame = doll[2].get_frame(static_cast<std::size_t>(hair));

		// the head reference in doll-local space (a layer drawn at base 0 lands at its own pivot, so the body's
		// top-left is body.pivot): the head centre sits at head_center_x across (right of the frame centre) and a
		// little below the top, so the whole figure is anchored on the HEAD rather than the frame midpoint.
		const float head_ref_x = static_cast<float>(body.pivot_x) + head_center_x;
		const float head_ref_y = static_cast<float>(body.pivot_y) + head_center_y;
		const float scale = static_cast<float>(dest.height) / portrait_head_px;
		const float anchor_x = static_cast<float>(dest.x) + static_cast<float>(dest.width) / 2.0f;
		const float anchor_y = static_cast<float>(dest.y) + static_cast<float>(dest.height) * head_anchor_frac;

		// a frame's screen rect: scale it about the head reference (preserving the pivots that align the overlays
		// onto the body), given the frame's design pivot + logical size. Equipment passes an ADJUSTED pivot (its own
		// pivot + the per-slot doll anchor offset) so it lands where the paper-doll draws it.
		const auto place_px = [&](int pivot_x, int pivot_y, int lw, int lh)
		{
			const int lx = static_cast<int>(std::lround(anchor_x + (static_cast<float>(pivot_x) - head_ref_x) * scale));
			const int ly = static_cast<int>(std::lround(anchor_y + (static_cast<float>(pivot_y) - head_ref_y) * scale));
			return rect{lx, ly, static_cast<int>(std::lround(static_cast<float>(lw) * scale)),
			            static_cast<int>(std::lround(static_cast<float>(lh) * scale))};
		};
		const auto place = [&](const hb::shared::sprite_sheet::sprite_frame& f)
		{ return place_px(f.pivot_x, f.pivot_y, f.logical_width(), f.logical_height()); };

		// composite one equip slot's worn piece(s), placed with the SAME per-slot doll anchor the Character
		// paper-doll uses, so it sits on the portrait exactly as on the doll (scaled to the head).
		sprite& equip = ctx.item_atlases[item_catalog::equip_atlas_sprite];
		const auto draw_slot = [&](int slot)
		{
			int off_x = 0;
			int off_y = 0;
			if (!doll_anchor_offset(slot, sex, off_x, off_y))
			{
				return;
			}
			for (const panel_item& item : worn)
			{
				if (item.location != static_cast<int>(game::item_location::equipped) || item.equip_position != slot)
				{
					continue;
				}
				const int frame = item_catalog::frame_for(item.display_id, sex, true);
				if (frame < 0)
				{
					continue;
				}
				const hb::shared::sprite_sheet::sprite_frame ef = equip.get_frame(static_cast<std::size_t>(frame));
				equip.draw_scaled(target, static_cast<std::size_t>(frame),
				                  place_px(ef.pivot_x + off_x, ef.pivot_y + off_y, ef.logical_width(), ef.logical_height()));
			}
		};

		// clip to the disc (not the rect) so the figure's shoulders never spill into the metal ring or square off
		// at the bottom - the portrait reads as a proper round avatar.
		target.push_circle_clip(dest);
		doll[0].draw_tinted_scaled(target, 0, place(body), tints.skin);
		doll[1].draw_tinted_scaled(target, 0, place(underwear), tints.underwear);
		doll[2].draw_tinted_scaled(target, static_cast<std::size_t>(hair), place(hair_frame), tints.hair);
		// the head/upper-body armor, then the cape OVER it: the cape art bakes a body-shaped hole, so drawing the
		// whole cape on top reads correctly (the clasps land over the armor, the figure shows through the cutout).
		// There is no hand slot in the head crop, so nothing needs to sit over the cape here. Lower-body pieces
		// (legs, feet) fall below the head crop and simply clip away.
		draw_slot(static_cast<int>(game::equip_position::body)); // chest armor
		draw_slot(static_cast<int>(game::equip_position::arms)); // shirt
		draw_slot(static_cast<int>(game::equip_position::head)); // helm / hat
		draw_slot(static_cast<int>(game::equip_position::back)); // cape - over the armor (its cutout shows the figure)
		target.pop_circle_clip();
	}

} // namespace hb::client
