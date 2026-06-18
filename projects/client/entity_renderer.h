#pragma once

#include "graphics_settings.h" // shadow_mode

#include "shared/game/entity.h"

namespace hb::client
{

class renderer;

// Abstract entity compositor: draws any shared-simulation entity (player, creature, ...) at its foot
// anchor, reading the entity's current action and animation frame. The player is NOT special here -
// it is one implementation (player_renderer) among others (creature_renderer for monsters/npcs). A
// screen holds an entity_renderer& and never needs to know which concrete kind it is drawing.
class entity_renderer
{
public:
	virtual ~entity_renderer() = default;

	// Draws the entity's current action sheet + animation frame at the foot anchor (x, y) - the same
	// anchor the projected shadow uses, so base-to-feet alignment is automatic.
	virtual void draw(const hb::shared::game::entity& subject, int x, int y) = 0;

	// Draws the entity with a uniform alpha in [0,255] for fade effects (e.g. a slain creature's corpse
	// fading out). The base routes to the opaque draw (alpha 255 = identical); creature_renderer overrides
	// to modulate. Players never fade today, so player_renderer can leave this as the opaque default.
	virtual void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha)
	{
		static_cast<void>(alpha);
		draw(subject, x, y);
	}

	// Draws a single ADDITIVELY-blended afterimage of this entity kind at an explicit captured pose (look,
	// action, frame) and screen position, faded by `alpha` - the dash motion trail. The base no-ops; only
	// player_renderer implements it for now (the player is the only thing that dashes).
	virtual void draw_ghost(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame,
	                        int x, int y, std::uint8_t alpha)
	{
		static_cast<void>(look);
		static_cast<void>(action);
		static_cast<void>(frame);
		static_cast<void>(x);
		static_cast<void>(y);
		static_cast<void>(alpha);
	}

	// Draws the entity's projected shadow at the same foot anchor, BEFORE the body. A no-op when the
	// mode is off.
	virtual void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode) = 0;

	// Feeds the entity its art's REAL per-action frame counts so its animation clock indexes the right
	// direction block (call once, right after constructing a streamed entity). The base no-ops: a
	// player_renderer needs nothing (the player's timing is baked to its own body pak). creature_renderer
	// reads the loaded entity pak and configures the creature. Safe to call on any entity_renderer.
	virtual void configure_entity(hb::shared::game::entity& subject)
	{
		static_cast<void>(subject);
	}
};

} // namespace hb::client
