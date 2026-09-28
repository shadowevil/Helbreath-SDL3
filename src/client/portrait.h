#pragma once

#include "inventory_panel.h" // panel_item (the worn set the portrait composites)
#include "sprite_collection.h"

#include "shared/game/appearance.h"

#include <span>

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

		// Draws the head portrait. `worn` is the character's equipped items (empty for none); head/upper-body pieces
		// (helm, chest armor) composite over the head so equipping updates the portrait. The same signature serves
		// the local player (its live equipped set) and, later, a remote party member (its cached worn set).
		void draw(renderer& target, screen_context& ctx, const rect& dest,
		          const hb::shared::game::appearance& look, std::span<const panel_item> worn = {});

	private:
		sprite_collection& doll_for(screen_context& ctx, int sex);

		sprite_collection m_doll_male;
		sprite_collection m_doll_female;
		bool m_male_loaded = false;
		bool m_female_loaded = false;
	};

} // namespace hb::client
