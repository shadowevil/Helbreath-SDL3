#pragma once

#include "graphics_settings.h" // shadow_mode
#include "shadow.h"            // shadow_projection

#include "shared/game/entity.h"

#include <cstdint>
#include <span>
#include <string>

namespace hb::client
{

class renderer;

// One worn item to overlay on the world character: the on-character model pak name (items/<model>.pak) and
// the slot it occupies (which drives the layer order). The caller resolves these from the equipped items.
struct equipped_visual
{
	std::string model;
	int equip_position = 0;
};

// Fully opaque - what every draw that is not fading a corpse passes for `alpha`.
constexpr std::uint8_t entity_opaque_alpha = 255;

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

	// Draws the entity with a uniform alpha in [0,255] for fade effects (a slain creature's or a slain
	// PLAYER's corpse fading out). The base routes to the opaque draw (alpha 255 = identical); both
	// concrete renderers override it to modulate - a player corpse fades out exactly like a creature's.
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

	// Overlays the character's worn equipment ON TOP of the body, each piece drawn from its model pak
	// (items/<model>.pak) at the SAME (action, frame) as the body so it stays glued to the pose, in slot
	// layer order. `facing` (0-7) selects a cape's depth: when facing the camera the cape hides BEHIND the
	// body (drawn in draw_equipment_under_body instead) and is skipped here. `alpha` fades the whole set
	// uniformly (255 = opaque), so a fading corpse keeps its gear on instead of stripping naked. The base
	// no-ops (creatures wear nothing); player_renderer composites the pieces.
	virtual void draw_equipment(const hb::shared::game::appearance& look, std::span<const equipped_visual> worn,
	                            std::uint8_t action, std::size_t frame, int x, int y, std::uint8_t facing,
	                            std::uint8_t alpha)
	{
		static_cast<void>(look);
		static_cast<void>(worn);
		static_cast<void>(action);
		static_cast<void>(frame);
		static_cast<void>(x);
		static_cast<void>(y);
		static_cast<void>(facing);
		static_cast<void>(alpha);
	}

	// Draws only the equipment that layers BEHIND the body for this facing (a cape when the character faces
	// the camera), so the body then draws over it. Called between the shadow and the body; the rest of the
	// gear follows in draw_equipment. `alpha` matches the body's (see draw_equipment). The base no-ops;
	// player_renderer composites the behind-body cape.
	virtual void draw_equipment_under_body(const hb::shared::game::appearance& look,
	                                       std::span<const equipped_visual> worn, std::uint8_t action,
	                                       std::size_t frame, int x, int y, std::uint8_t facing,
	                                       std::uint8_t alpha)
	{
		static_cast<void>(look);
		static_cast<void>(worn);
		static_cast<void>(action);
		static_cast<void>(frame);
		static_cast<void>(x);
		static_cast<void>(y);
		static_cast<void>(facing);
		static_cast<void>(alpha);
	}

	// Draws the entity's projected shadow at the same foot anchor, BEFORE the body, laid along the
	// caller-computed per-caster projection (the caller owns the world light; the renderer only draws).
	// A no-op when the mode is off or the projection strength is zero.
	virtual void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
	                         const shadow_projection& projection) = 0;

	// Stamps the entity's UPRIGHT footprint at the same foot anchor, in `tint` - the "a sprite stands
	// here" mark that both the shadow mask (renderer::begin_shadow_mask) and the depth stamp are built
	// from.
	//
	// `worn` DECIDES WHETHER EQUIPMENT COUNTS, and the two callers want different answers - which is why
	// it is a parameter with no default rather than a property of the entity. Pass nothing and this is the
	// body alone; pass the resolved worn list and the held and hung gear stamps too.
	//
	// The SHADOW MASK passes nothing, deliberately: the projected shadow is cast from the body sprite
	// alone for 1999 fidelity (see player_renderer::draw_shadow), and a mask that did not match it would
	// punch a hole the shadow never filled. It is also the case that a mask a few pixels short at a
	// shoulder is invisible.
	//
	// The DEPTH STAMP passes the worn list, because there the same few pixels are the whole point: the
	// stamp is what tells a light "a sprite is in front of you here", so anything missing from it is
	// something light passes straight through. A shield or a drawn weapon reaches well outside the body's
	// outline, and without this a lamp lit the far side of them.
	virtual void draw_silhouette(const hb::shared::game::entity& subject,
	                             std::span<const equipped_visual> worn, int x, int y,
	                             const color& tint) = 0;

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
