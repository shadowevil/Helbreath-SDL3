#include "portrait.h"

#include "appearance_colors.h"
#include "screen.h"
#include "sprite.h"

#include <cmath>
#include <format>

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
} // namespace

portrait_compositor::portrait_compositor()
	: m_doll_male("portrait_doll_male"), m_doll_female("portrait_doll_female")
{
}

sprite_collection& portrait_compositor::doll_for(screen_context& ctx, int sex)
{
	const std::filesystem::path sprites = ctx.asset_root / "sprites";
	if (sex == 1)
	{
		if (!m_female_loaded)
		{
			static_cast<void>(m_doll_female.load_pak(ctx.target, sprites / "equip_doll_female.pak"));
			m_female_loaded = true;
		}
		return m_doll_female;
	}
	if (!m_male_loaded)
	{
		static_cast<void>(m_doll_male.load_pak(ctx.target, sprites / "equip_doll_male.pak"));
		m_male_loaded = true;
	}
	return m_doll_male;
}

void portrait_compositor::draw(renderer& target, screen_context& ctx, const rect& dest,
                               const hb::shared::game::appearance& look)
{
	if (dest.width <= 0 || dest.height <= 0)
	{
		return;
	}
	const int sex = look.sex % game::appearance_sex_count;
	sprite_collection& doll = doll_for(ctx, sex);
	const appearance::appearance_tints tints = appearance::tints_for(look);
	const hb::shared::pak::sprite_frame body = doll[0].get_frame(0);
	if (body.logical_width() == 0 || body.logical_height() == 0)
	{
		return;
	}
	const int hair = look.hair_style % game::appearance_hair_style_count;
	const hb::shared::pak::sprite_frame underwear = doll[1].get_frame(0);
	const hb::shared::pak::sprite_frame hair_frame = doll[2].get_frame(static_cast<std::size_t>(hair));

	// the head reference in doll-local space (a layer drawn at base 0 lands at its own pivot, so the body's
	// top-left is body.pivot): the head centre sits at head_center_x across (right of the frame centre) and a
	// little below the top, so the whole figure is anchored on the HEAD rather than the frame midpoint.
	const float head_ref_x = static_cast<float>(body.pivot_x) + head_center_x;
	const float head_ref_y = static_cast<float>(body.pivot_y) + head_center_y;
	const float scale = static_cast<float>(dest.height) / portrait_head_px;
	const float anchor_x = static_cast<float>(dest.x) + static_cast<float>(dest.width) / 2.0f;
	const float anchor_y = static_cast<float>(dest.y) + static_cast<float>(dest.height) * head_anchor_frac;

	// each layer's screen rect: scale its frame about the head reference (preserving the pivots that align
	// the small underwear / hair overlays onto the body), then clip the lot to the disc.
	const auto place = [&](const hb::shared::pak::sprite_frame& f)
	{
		const int lx = static_cast<int>(std::lround(anchor_x + (static_cast<float>(f.pivot_x) - head_ref_x) * scale));
		const int ly = static_cast<int>(std::lround(anchor_y + (static_cast<float>(f.pivot_y) - head_ref_y) * scale));
		return rect{lx, ly, static_cast<int>(std::lround(static_cast<float>(f.logical_width()) * scale)),
		            static_cast<int>(std::lround(static_cast<float>(f.logical_height()) * scale))};
	};

	// clip to the disc (not the rect) so the figure's shoulders never spill into the metal ring or square off
	// at the bottom - the portrait reads as a proper round avatar.
	target.push_circle_clip(dest);
	doll[0].draw_tinted_scaled(target, 0, place(body), tints.skin);
	doll[1].draw_tinted_scaled(target, 0, place(underwear), tints.underwear);
	doll[2].draw_tinted_scaled(target, static_cast<std::size_t>(hair), place(hair_frame), tints.hair);
	target.pop_circle_clip();
}

} // namespace hb::client
