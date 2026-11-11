#pragma once

#include "appearance_colors.h" // item_color
#include "graphics_settings.h" // shadow_mode
#include "model_gpu.h"         // max_model_lights
#include "shadow.h"            // shadow_projection

#include "shared/game/entity.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace hb::client
{

	class renderer;

	// One worn item to overlay on the world character: its model pak name (items/<model>.pak) and the slot it
	// occupies (which drives the layer order). The caller resolves these from the equipped items.
	struct equipped_visual
	{
		std::string model;
		int equip_position = 0;
		int display_id = 0;          // the piece's item display (the tint override keys on it)
		appearance::item_color color; // HB-0475/0569: the worn layer's tint and its palette usage; id 0 = untinted
		std::uint8_t glow = 0;        // HB-0858: game::item_glow, the pulse of a special item (0 = none); world sprite only
	};

	// Fully opaque - what every draw that is not fading a corpse passes for `alpha`.
	inline constexpr std::uint8_t entity_opaque_alpha = 255;
	// A white tint leaves the art's own colours alone.
	inline constexpr std::uint8_t entity_untinted_channel = 255;

	// The unmodified art faded uniformly: a white tint carrying only `alpha`.
	[[nodiscard]] constexpr color untinted_fade(std::uint8_t alpha)
	{
		return color{entity_untinted_channel, entity_untinted_channel, entity_untinted_channel, alpha};
	}

	// Abstract entity compositor: any entity at its foot anchor from its action and frame. A screen holds an
	// entity_renderer& and never knows which kind it draws.
	class entity_renderer
	{
	public:
		virtual ~entity_renderer() = default;

		// --- the body ---
		// The current action sheet + frame at the foot anchor (x, y) - the anchor the projected shadow uses.
		virtual void draw(const hb::shared::game::entity& subject, int x, int y) = 0;

		// The body faded uniformly by `alpha` (a slain creature's or player's corpse). The base draws opaque.
		virtual void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha)
		{
			static_cast<void>(alpha);
			draw(subject, x, y);
		}

		// One ADDITIVE afterimage at a captured pose, faded by `alpha` - the dash trail. The base no-ops.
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

		// The flat-tinted body + `worn` silhouette at a captured pose - the set shadow trail. The base no-ops.
		virtual void draw_pose_silhouette(const hb::shared::game::appearance& look, std::uint8_t action,
		                                  std::size_t frame, std::span<const equipped_visual> worn, int x, int y,
		                                  const color& tint, tint_blend blend)
		{
			static_cast<void>(look);
			static_cast<void>(action);
			static_cast<void>(frame);
			static_cast<void>(worn);
			static_cast<void>(x);
			static_cast<void>(y);
			static_cast<void>(tint);
			static_cast<void>(blend);
		}

		// --- worn equipment: the gear OVER the body at its (action, frame), in slot layer order ---
		// `facing` (0-7) decides what hides behind the body instead; `alpha` fades a corpse's set. Base no-ops.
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

		// Only the gear that layers BEHIND the body at this facing, drawn between the shadow and the body.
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

		// --- shadow and footprint ---
		// The projected shadow at the foot anchor, BEFORE the body (no-op when off or at zero strength).
		virtual void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
		                         const shadow_projection& projection) = 0;

		// The UPRIGHT footprint in `tint`: body only for the shadow mask, plus `worn` for the depth stamp.
		// `blend` has no default because a default on a virtual binds to the static type.
		virtual void draw_silhouette(const hb::shared::game::entity& subject,
		                             std::span<const equipped_visual> worn, int x, int y, const color& tint,
		                             tint_blend blend) = 0;

		// HB-0742: where the body touches the ground, in anchor space (the grass bends away from it). Standing, moving or
		// fighting it is the feet of its at-rest pose, so a stride never widens it; `lying` (a corpse) is the whole
		// current silhouette. The base has no art to measure: nullptr.
		[[nodiscard]] virtual const shadow_caster::contact_shape* ground_contact(const hb::shared::game::entity& subject,
		                                                                      bool lying)
		{
			static_cast<void>(subject);
			static_cast<void>(lying);
			return nullptr;
		}

		// --- the self-composite draws (status_tint_model::self_composite; spells.md 4.50 item 20) ---
		// Each REPLACES its counterpart, re-drawing each layer ADDITIVELY right after it; `alpha` fades the opaque half.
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

		// --- worn glow light (HB-0870) ---
		// The lit worn pieces drawn since the last clear: their own silhouettes, drawn into the light layer one by one
		// (the screen brackets each with its depth test). The base has none.
		virtual void clear_worn_glow_lights() {}
		// Whether the pieces drawn from now on queue their light (on only inside a world body pass), and the x shift
		// that takes a rippled band's draw position back to the unoffset body.
		virtual void set_worn_glow_light_queued(bool queued, int x_shift)
		{
			static_cast<void>(queued);
			static_cast<void>(x_shift);
		}
		[[nodiscard]] virtual std::size_t worn_glow_light_count() const { return 0; }
		// the piece's foot anchor, in output-space pixels
		virtual void worn_glow_light_foot(std::size_t index, int& x, int& y) const
		{
			static_cast<void>(index);
			static_cast<void>(x);
			static_cast<void>(y);
		}
		virtual void draw_worn_glow_light(std::size_t index) { static_cast<void>(index); }

		// --- the frame ---
		// One body about to be drawn, at its continuous render position (world px): a compositor that animates by the
		// distance a body moves reads it.
		// A light near it (wave 7b): where the source sits from the body's ground point (world px: x east, y south,
		// height up), and the share of the light reaching the body it brings, per channel (all zero = unused).
		struct body_light
		{
			float offset_x = 0.0f;
			float offset_y = 0.0f;
			float height = 0.0f;
			std::array<float, 3> share{};
		};
		struct prepared_body
		{
			const hb::shared::game::entity* subject = nullptr;
			double world_x = 0.0;
			double world_y = 0.0;
			std::array<body_light, max_model_lights> lights{}; // the strongest nearby, in no order
			// the gear it wears (the list the sprite draws take): a compositor with 3D item meshes draws what it can
			// as meshes and hands back the rest through sprite_worn; borrowed for the frame
			std::span<const equipped_visual> worn;
		};
		// The part of `worn` the SPRITE draws must still cover for this subject: a compositor that drew some pieces as
		// 3D meshes this frame leaves out those; any other body, and the base, returns `worn` whole. Borrowed until the
		// next call or frame.
		[[nodiscard]] virtual std::span<const equipped_visual> sprite_worn(const hb::shared::game::entity& subject,
		                                                                   std::span<const equipped_visual> worn)
		{
			static_cast<void>(subject);
			return worn;
		}
		// Once per frame, before the world's draws: the bodies about to be drawn, so a compositor that renders them
		// ahead (the 3D player models' atlas pre-pass) can; `output_composite` says whether the screen composites
		// them in output space this frame. The base no-ops.
		virtual void prepare_frame(std::span<const prepared_body> bodies, bool output_composite)
		{
			static_cast<void>(bodies);
			static_cast<void>(output_composite);
		}
		// Whether this compositor draws bodies the world layer composites at the output resolution (renderer
		// begin_output_capture): the screen then sends its effects and grass after them. The base never does.
		[[nodiscard]] virtual bool wants_output_composite() const
		{
			return false;
		}
		// Whether THIS body draws from such a cell this frame, so its body and the layers over it are held for the
		// output-space composite. The base never does.
		[[nodiscard]] virtual bool composites_in_output(const hb::shared::game::entity& subject)
		{
			static_cast<void>(subject);
			return false;
		}

		// --- footfalls: a 3D body's feet, not the sprite's animation steps, time the footstep sound and dust ---
		// Whether this body was drawn from a model at the last prepare_frame, so its footfalls come from
		// take_footfall and the sprite step trigger stays silent. True only while the body's clip has foot contacts
		// (else the sprite steps time it). The base (sprites) never does.
		[[nodiscard]] virtual bool drives_footfalls(const hb::shared::game::entity& subject)
		{
			static_cast<void>(subject);
			return false;
		}
		// Whether a foot of the body's model touched down since the last call (false for a body the sprites draw).
		[[nodiscard]] virtual bool take_footfall(const hb::shared::game::entity& subject)
		{
			static_cast<void>(subject);
			return false;
		}

		// --- the character sheet's paper doll ---
		// What draw_doll_body drew: nothing (the doll sprites draw it all), the body and underwear (the sprite hair
		// still goes on top), or the body with its own hair.
		enum class doll_body : std::uint8_t
		{
			sprites,
			body,
			body_and_hair,
		};
		// The doll's body for `look`, with the doll art's top-left at (left, top) UI logical px, under the worn
		// pieces the caller draws after it. The base draws nothing.
		[[nodiscard]] virtual doll_body draw_doll_body(const hb::shared::game::appearance& look, int left, int top)
		{
			static_cast<void>(look);
			static_cast<void>(left);
			static_cast<void>(top);
			return doll_body::sprites;
		}

		// --- setup ---
		// Feeds a new streamed entity its art's per-action frame counts (creature_renderer reads the pak).
		virtual void configure_entity(hb::shared::game::entity& subject)
		{
			static_cast<void>(subject);
		}
	};

} // namespace hb::client
