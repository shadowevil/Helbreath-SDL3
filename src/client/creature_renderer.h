#pragma once

#include "entity_renderer.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/game/entity.h"
#include "shared/game/entity_registry.h"

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace hb::client
{

	class renderer;

	// Draws a creature / monster / npc entity from its single restructured action-sheet pak
	// (stage/client/sprites/entities/<internal_name>.pak). The entity carries a display_id (its
	// entity_registry handle); this renderer resolves it to the pak, lazily loads + caches the
	// sprite_collection + shadow_caster per display_id, and draws sheet[action()] at the foot anchor.
	// The action sheet index IS the canonical action id, and the frame is the entity's direction-major
	// animation_frame(), so the same shared clock that drives the player drives creatures too.
	class creature_renderer final : public entity_renderer
	{
	public:
		creature_renderer(renderer& target, const asset_archives& archives,
		                  const hb::shared::game::entity_registry& registry);

		void draw(const hb::shared::game::entity& subject, int x, int y) override;
		void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha) override;
		void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
		                 const shadow_projection& projection) override;
		// The body's upright footprint - same sprite the shadow casts from. `worn` is ignored: a creature's
		// art is one sheet with everything it carries already drawn into it, so there is no separate gear to
		// stamp. The parameter exists for the players (see entity_renderer::draw_silhouette).
		void draw_silhouette(const hb::shared::game::entity& subject, std::span<const equipped_visual> worn,
		                     int x, int y, const color& tint, tint_blend blend) override;
		// The body drawn at `alpha`, with its own art added straight back over it (entity_renderer, the
		// self-composite draws). One sheet, so the two blits are the whole of it - there are no gear passes to
		// override, and the base's no-ops for them are the right answer for a creature.
		void draw_self_composite(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha,
		                         const color& modulate) override;
		void configure_entity(hb::shared::game::entity& subject) override;

	private:
		// one entity kind's resident art: its action sheets + their projected-shadow caster
		struct entity_art
		{
			std::unique_ptr<sprite_collection> sheets;
			shadow_caster shadow;
			bool usable = false; // false when the pak is missing (draw becomes a safe no-op)
		};

		// Resolves + lazily loads the art for a display_id (returns nullptr for an unknown id).
		entity_art* ensure_loaded(std::uint16_t display_id);

		renderer& m_target;
		const asset_archives& m_archives;
		const hb::shared::game::entity_registry& m_registry;
		std::unordered_map<std::uint16_t, entity_art> m_art;
	};

} // namespace hb::client
