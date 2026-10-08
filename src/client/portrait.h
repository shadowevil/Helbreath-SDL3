#pragma once

#include "inventory_panel.h" // panel_item (the worn set the portrait composites)
#include "sprite_collection.h"

#include "shared/game/appearance.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::client
{

	struct screen_context;

	// A character's head portrait from the equip paper-doll (appearance-tinted, head band scaled to fill `dest`,
	// clipped round) for the HUD ring and future party frames. Both sexes' paks stay cached.
	class portrait_compositor
	{
	public:
		portrait_compositor();

		// Draws the head portrait; `worn` (empty for none) composites the head and upper-body pieces over it.
		void draw(renderer& target, screen_context& ctx, const rect& dest,
		          const hb::shared::game::appearance& look, std::span<const panel_item> worn = {});

	private:
		// The head anchor, in doll-local px of the 47x139 body frame: right of centre (not 23.5 - the wide
		// shoulders only make the FULL frame look symmetric) and near the top.
		static constexpr float head_center_x = 28.0f;
		static constexpr float head_center_y = 16.0f;
		static constexpr float portrait_head_px = 40.0f; // the doll-local height that fills the disc (head + neck)
		static constexpr float head_anchor_frac = 0.46f; // the head centre sits this far down the disc

		// The doll layers: body, underwear, hair (one frame per hair style).
		static constexpr std::size_t body_layer = 0;
		static constexpr std::size_t underwear_layer = 1;
		static constexpr std::size_t hair_layer = 2;

		static constexpr std::size_t doll_first_slot = 0; // the layers fill the collection from its first slot
		static constexpr std::string_view doll_group_male = "sprites/equip_doll_male";
		static constexpr std::string_view doll_group_female = "sprites/equip_doll_female";

		sprite_collection& doll_for(screen_context& ctx, int sex);

		sprite_collection m_doll_male;
		sprite_collection m_doll_female;
		bool m_male_loaded = false;
		bool m_female_loaded = false;
	};

} // namespace hb::client
