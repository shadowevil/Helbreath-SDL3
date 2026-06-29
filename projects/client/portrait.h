#pragma once

#include "sprite_collection.h"

#include "shared/game/appearance.h"

namespace hb::client
{

struct screen_context;

// Reusable character head portrait: draws a character's head (the equipment paper-doll's head + hair,
// appearance-tinted) into `dest`, clipped to it, so it reads as a framed portrait. Built for the HUD
// portrait ring (the local player) and future party frames - it takes any character's appearance, so the
// same compositor serves local and remote characters. The equip_doll paks are cached per sex (both kept,
// so a party of mixed sexes never thrashes the load). The figure is scaled so its head band fills `dest`
// and the body below is clipped away.
class portrait_compositor
{
public:
	portrait_compositor();

	void draw(renderer& target, screen_context& ctx, const rect& dest,
	          const hb::shared::game::appearance& look);

private:
	sprite_collection& doll_for(screen_context& ctx, int sex);

	sprite_collection m_doll_male;
	sprite_collection m_doll_female;
	bool m_male_loaded = false;
	bool m_female_loaded = false;
};

} // namespace hb::client
