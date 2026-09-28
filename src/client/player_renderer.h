#pragma once

#include "entity_renderer.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/game/entity.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class renderer;

	// Composites a PLAYER character from its shared simulation state: body (x skin tint), underwear
	// (x color), hair (x color), per sex. Layer order follows the verified original draw code; the
	// remaining equipment layers (weapon, pants, arms, boots, armor, helm, shield, cape) slot in here
	// when items join the appearance data. (This is the former concrete entity_renderer, now one
	// implementation of the abstract entity_renderer interface.)
	class player_renderer final : public entity_renderer
	{
	public:
		player_renderer(renderer& target, const asset_archives& archives);

		void draw(const hb::shared::game::entity& subject, int x, int y) override;

		// The layered character faded uniformly - a slain player's corpse fading out, the same treatment a
		// creature's body gets. Without this override the base discarded the alpha and drew the body at full
		// opacity, so a dead player held solid for the whole fade and then popped.
		void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha) override;

		void draw_equipment(const hb::shared::game::appearance& look, std::span<const equipped_visual> worn,
		                    std::uint8_t action, std::size_t frame, int x, int y, std::uint8_t facing,
		                    std::uint8_t alpha) override;

		void draw_equipment_under_body(const hb::shared::game::appearance& look,
		                               std::span<const equipped_visual> worn, std::uint8_t action,
		                               std::size_t frame, int x, int y, std::uint8_t facing,
		                               std::uint8_t alpha) override;

		// Faithful to the original, the shadow is cast from the BODY sprite alone (the dominant
		// silhouette); hair and equipment do not cast their own. A no-op when the mode is off.
		void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
		                 const shadow_projection& projection) override;

		// The player's upright footprint. The body always; the worn gear too when `worn` is non-empty - see
		// entity_renderer::draw_silhouette for why the two callers pass different things.
		void draw_silhouette(const hb::shared::game::entity& subject, std::span<const equipped_visual> worn,
		                     int x, int y, const color& tint, tint_blend blend) override;

		// Additive afterimage of the player at a captured pose (the dash trail): the layered body/underwear/
		// hair drawn additively in their appearance colors at `alpha` intensity.
		void draw_ghost(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame, int x,
		                int y, std::uint8_t alpha) override;

		// THE SELF-COMPOSITE TRIO (entity_renderer for the model and why they interleave). Each is its
		// ordinary counterpart with one addition: every layer, and every worn piece, is re-drawn ADDITIVELY in
		// its own art immediately after it is drawn - so the next layer's opaque blit covers both the pixels
		// and the sheen of the one below, and nothing shows through what hides it. HAIR IS INCLUDED here,
		// unlike the flat silhouette these replace, because this walks the real layer list rather than a
		// coverage bake that hair never had.
		void draw_self_composite(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha,
		                         const color& modulate) override;

		void draw_equipment_self_composite(const hb::shared::game::appearance& look,
		                                   std::span<const equipped_visual> worn, std::uint8_t action,
		                                   std::size_t frame, int x, int y, std::uint8_t facing,
		                                   std::uint8_t alpha, const color& modulate) override;

		void draw_equipment_under_body_self_composite(const hb::shared::game::appearance& look,
		                                              std::span<const equipped_visual> worn,
		                                              std::uint8_t action, std::size_t frame, int x, int y,
		                                              std::uint8_t facing, std::uint8_t alpha,
		                                              const color& modulate) override;

	private:
		struct sex_set
		{
			sprite_collection body{"body"};
			sprite_collection underwear{"underwear"};
			sprite_collection hair{"hair"};
			shadow_caster body_shadow; // projected shadows of the body sprites (same action/frame indexing)
			bool loaded = false;
		};

		void ensure_loaded(std::uint8_t sex);

		// loads + caches an on-character equipment pak (items/<model>.pak) by model name; returns nullptr (cached)
		// when the model has no pak, so a missing piece is skipped without retrying every frame.
		sprite_collection* equipment_pak(const std::string& model);

		// the (action, sex) sheet slot shared by every worn piece for this pose.
		std::size_t worn_item_sprite(const hb::shared::game::appearance& look, std::uint8_t action) const;

		// draws one worn piece's model sheet at the shared body pose (no-op when it has no pak / no art here).
		// `alpha` 255 is the plain opaque blit; anything less fades the piece with the body it belongs to.
		//
		// `modulate` non-null adds the SELF-COMPOSITE second blit of the same art immediately after the first
		// (entity_renderer, the self-composite draws): the piece's own texels added back over themselves, per
		// channel by modulate's rgb at modulate's alpha. A pointer rather than a zero-alpha colour because it
		// is a private helper with three call sites and "there is no second pass" is the common one.
		void draw_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x,
		                     int y, std::uint8_t alpha, const color* modulate = nullptr);

		// The visibility filter + rank order draw_equipment and draw_equipment_self_composite share: the
		// pieces that draw OVER the body at this facing, sorted into layer order. Both must apply exactly the
		// same rules or a sheen would land on a piece that is not there, so there is one copy of them.
		[[nodiscard]] std::vector<const equipped_visual*> over_body_order(std::span<const equipped_visual> worn,
		                                                                  std::uint8_t facing) const;

		// The equipment counterpart of sex_set::body_shadow: the white footprint bakes for one model's sheets,
		// loaded from the SAME archive group its sprite_collection came from and keyed the same way, so a piece
		// is stamped by the (sheet, frame) it is drawn by. Cached per model exactly like equipment_pak,
		// nullptr included, so a model without art is not retried every frame.
		shadow_caster* equipment_silhouette(const std::string& model);

		// Stamps one worn piece's footprint at the shared body pose, in `tint`. The mirror of draw_worn_piece
		// and it must stay one: same pak lookup, same placeholder-slot rejection, same (item_sprite, frame),
		// same anchor. A footprint that disagrees with the art it stands for is worse than none, because it
		// tells a light a sprite is somewhere there is nothing.
		void stamp_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x,
		                      int y, const color& tint, tint_blend blend);

		// The body->underwear->hair character composite shared by draw() and draw_ghost(). `blit(sprite&,
		// const color&)` paints one layer's sheet at the shared pose in that layer's appearance tint - draw()
		// blends it normally, the ghost trail draws it additively at its fade alpha. Defined in the .cpp (only
		// those two draws instantiate it).
		template <typename blit_fn>
		void draw_character_layers(sex_set& set, std::size_t action,
		                           const hb::shared::game::appearance& look, const blit_fn& blit);

		renderer& m_target;
		const asset_archives& m_archives;
		std::array<sex_set, 2> m_sets;
		std::unordered_map<std::string, std::unique_ptr<sprite_collection>> m_equipment_paks;
		// parallel to m_equipment_paks and populated on the same miss - see equipment_silhouette
		std::unordered_map<std::string, std::unique_ptr<shadow_caster>> m_equipment_silhouettes;
	};

} // namespace hb::client
