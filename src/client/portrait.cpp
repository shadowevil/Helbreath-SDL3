#include "portrait.h"

#include "appearance_colors.h"
#include "item_art.h"
#include "item_catalog.h"
#include "doll_layout.h" // anchor_offset (shared with the doll)
#include "player_renderer.h"   // player_female_sex
#include "screen.h"
#include "sprite.h"

#include "shared/game/animation_table.h"
#include "shared/game/item.h"

#include <cmath>

namespace hb::client
{
	namespace game = hb::shared::game;

	portrait_compositor::portrait_compositor()
		: m_doll_male("portrait_doll_male"), m_doll_female("portrait_doll_female")
	{
	}

	sprite_collection& portrait_compositor::doll_for(screen_context& ctx, int sex)
	{
		if (sex == player_female_sex)
		{
			if (!m_female_loaded)
			{
				static_cast<void>(m_doll_female.load_group(ctx.target, ctx.archives, doll_group_female, doll_first_slot,
				                                           false, sprite_collection::native_render_density,
				                                           ui_smoothing::allowed));
				m_female_loaded = true;
			}
			return m_doll_female;
		}
		if (!m_male_loaded)
		{
			static_cast<void>(m_doll_male.load_group(ctx.target, ctx.archives, doll_group_male, doll_first_slot, false,
			                                         sprite_collection::native_render_density, ui_smoothing::allowed));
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
		const hb::shared::sprite_sheet::sprite_frame body = doll[body_layer].get_frame(0);
		if (body.logical_width() == 0 || body.logical_height() == 0)
		{
			return;
		}
		const int hair = look.hair_style % game::animations().hair_style_count;
		const hb::shared::sprite_sheet::sprite_frame underwear = doll[underwear_layer].get_frame(0);
		const hb::shared::sprite_sheet::sprite_frame hair_frame =
			doll[hair_layer].get_frame(static_cast<std::size_t>(hair));

		// the figure anchors on the HEAD (doll-local; a layer drawn at 0 lands at its own pivot)
		const float head_ref_x = static_cast<float>(body.pivot_x) + head_center_x;
		const float head_ref_y = static_cast<float>(body.pivot_y) + head_center_y;
		const float scale = static_cast<float>(dest.height) / portrait_head_px;
		const float anchor_x = static_cast<float>(dest.x) + static_cast<float>(dest.width) / 2.0f;
		const float anchor_y = static_cast<float>(dest.y) + static_cast<float>(dest.height) * head_anchor_frac;

		// a frame's screen rect scaled about the head reference; equipment passes its pivot plus the doll anchor
		const auto place_px = [&](int pivot_x, int pivot_y, int lw, int lh)
		{
			const int lx = static_cast<int>(std::lround(anchor_x + (static_cast<float>(pivot_x) - head_ref_x) * scale));
			const int ly = static_cast<int>(std::lround(anchor_y + (static_cast<float>(pivot_y) - head_ref_y) * scale));
			return rect{lx, ly, static_cast<int>(std::lround(static_cast<float>(lw) * scale)),
			            static_cast<int>(std::lround(static_cast<float>(lh) * scale))};
		};
		const auto place = [&](const hb::shared::sprite_sheet::sprite_frame& f)
		{ return place_px(f.pivot_x, f.pivot_y, f.logical_width(), f.logical_height()); };

		// one slot's worn piece(s), on the SAME per-slot doll anchor as the Character sheet (doll_layout.h)
		sprite& equip = ctx.item_atlases[item_catalog::equip_atlas_sprite];
		const auto draw_slot = [&](int slot)
		{
			int off_x = 0;
			int off_y = 0;
			if (!doll_layout::anchor_offset(slot, sex, off_x, off_y))
			{
				return;
			}
			for (const panel_item& item : worn)
			{
				if (item.location != static_cast<int>(game::item_location::equipped) || item.worn_slot != slot)
				{
					continue;
				}
				const int frame = item_catalog::frame_for(item.display_id, sex, true);
				if (frame < 0)
				{
					continue;
				}
				const hb::shared::sprite_sheet::sprite_frame ef = equip.get_frame(static_cast<std::size_t>(frame));
				const item_art::frame_ref art =
					item_art::resolve(target, ctx.item_atlases, item_catalog::equip_atlas_sprite, item.display_id,
					                  frame, item_art::color_of_piece(ctx.content, item.item_id, item.color_id));
				art.art->draw_scaled(
					target, art.frame,
					place_px(ef.pivot_x + off_x, ef.pivot_y + off_y, ef.logical_width(), ef.logical_height()));
			}
		};

		// the disc, not the rect, so the shoulders never spill into the ring
		target.push_circle_clip(dest);
		doll[body_layer].draw_tinted_scaled(target, 0, place(body), tints.skin);
		doll[underwear_layer].draw_tinted_scaled(target, 0, place(underwear), tints.underwear);
		doll[hair_layer].draw_tinted_scaled(target, static_cast<std::size_t>(hair), place(hair_frame), tints.hair);
		// the cape last: its art bakes a body-shaped hole; lower-body pieces fall below the crop and clip away
		draw_slot(static_cast<int>(game::equip_position::under_armor)); // shirt / hauberk, under the armor
		draw_slot(static_cast<int>(game::equip_position::body)); // chest armor
		draw_slot(static_cast<int>(game::equip_position::full_body)); // body suit
		draw_slot(static_cast<int>(game::equip_position::head)); // helm / hat
		draw_slot(static_cast<int>(game::equip_position::back)); // cape - over the armor (its cutout shows the figure)
		target.pop_circle_clip();
	}

} // namespace hb::client
