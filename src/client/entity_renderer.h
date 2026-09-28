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
		//
		// `blend` says how the colour meets what is already drawn, and is EXPLICIT AT EVERY CALL SITE rather
		// than defaulted: a default argument on a virtual is bound to the STATIC type, so an override that
		// disagreed with the base would silently do one thing through entity_renderer& and another through
		// player_renderer&. There are three callers; naming the blend at each costs one word.
		virtual void draw_silhouette(const hb::shared::game::entity& subject,
		                             std::span<const equipped_visual> worn, int x, int y, const color& tint,
		                             tint_blend blend) = 0;

		//=========================================================================================
		//=========================================================================================
		// THE SELF-COMPOSITE DRAWS - the status body treatment that can SEE the art it is treating
		// (status_overlays.h, status_tint_model::self_composite; 1999's CSprite::PutTransSpriteRGB,
		// working/reference/original/Client/Sprite.cpp:2520).
		//
		// Each of the three below is its ordinary counterpart above - draw_with_alpha, draw_equipment,
		// draw_equipment_under_body - REPLACED, not followed, with one addition: every layer and every worn
		// piece is re-drawn ADDITIVELY in its own art, modulated by `modulate` (rgb as a per-channel ratio
		// over 255, alpha as the intensity of the added pass), immediately after that layer or piece is
		// drawn. What lands is the sprite's own pixels added back over themselves: bright texels bloom, dark
		// texels stay dark, and the art's internal contrast is AMPLIFIED rather than painted over. That is
		// the difference between a sheen and a paint layer, and it is why a flat colour - alpha or additive -
		// cannot produce it: a flat colour has no way to know what is underneath.
		//
		// THEY REPLACE RATHER THAN FOLLOW BECAUSE ADDITIVE BLENDING DOES NOT OCCLUDE. Run as one pass over a
		// finished entity, a behind-the-body cape or weapon would add its own texels straight THROUGH the
		// body that hides it - a ghost of the blade across the character's chest at three facings of eight -
		// and the pants would ghost through the armour. Interleaved, the ordinary draw order does the
		// occluding for us: each opaque blit covers both the pixels and the sheen of everything under it,
		// and only the topmost art at a pixel contributes. That is exactly 1999's semantics, where the add
		// was against the finished back buffer, reached without an offscreen render target.
		//
		// WHAT IT COVERS, against the flat silhouette it replaces: the body's THREE layers INCLUDING HAIR,
		// which the white coverage bake never had (there is no bake for the hair layer), plus every worn
		// piece. What a behind-the-body piece keeps is only the sliver the body does not cover - which is
		// the correct answer rather than a compromise, because those are the only pixels of it on screen.
		//
		// `alpha` is the ordinary body/gear alpha (corpse fade x the status's own translucency) and is
		// applied to the opaque half exactly as its counterpart applies it. It does NOT scale the added
		// pass: the body goes faint, the sheen does not (spells.md 4.50 item 20).
		//
		// The base draws nothing for the two gear passes (creatures wear nothing separable). The body pass is
		// pure: a renderer that could not re-draw its own art would silently drop every status tint.
		virtual void draw_self_composite(const hb::shared::game::entity& subject, int x, int y,
		                                 std::uint8_t alpha, const color& modulate) = 0;

		virtual void draw_equipment_self_composite(const hb::shared::game::appearance& look,
		                                           std::span<const equipped_visual> worn, std::uint8_t action,
		                                           std::size_t frame, int x, int y, std::uint8_t facing,
		                                           std::uint8_t alpha, const color& modulate)
		{
			static_cast<void>(modulate);
			draw_equipment(look, worn, action, frame, x, y, facing, alpha);
		}

		virtual void draw_equipment_under_body_self_composite(const hb::shared::game::appearance& look,
		                                                      std::span<const equipped_visual> worn,
		                                                      std::uint8_t action, std::size_t frame, int x,
		                                                      int y, std::uint8_t facing, std::uint8_t alpha,
		                                                      const color& modulate)
		{
			static_cast<void>(modulate);
			draw_equipment_under_body(look, worn, action, frame, x, y, facing, alpha);
		}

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
