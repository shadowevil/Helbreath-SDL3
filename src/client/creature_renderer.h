#pragma once

#include "entity_hitmask.h"
#include "entity_renderer.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/game/entity.h"
#include "shared/game/entity_registry.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>

namespace hb::client
{

	class renderer;

	// The archive group every entity pak lives under - also the art entity_hitmask tests a creature against.
	inline constexpr std::string_view entity_art_group_prefix = "sprites/entities/";

	// Draws a creature / npc from its action-sheet pak, cached per display_id. The sheet index IS the action
	// id and the frame is the shared animation_frame() clock the player runs on too.
	class creature_renderer final : public entity_renderer
	{
	public:
		creature_renderer(renderer& target, const asset_archives& archives,
		                  const hb::shared::game::entity_registry& registry, entity_hitmask& hitmask);

		void draw(const hb::shared::game::entity& subject, int x, int y) override;
		void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha) override;
		void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
		                 const shadow_projection& projection, int sink_px) override;
		// `worn` is ignored: a creature's gear is drawn into its one sheet.
		void draw_silhouette(const hb::shared::game::entity& subject, std::span<const equipped_visual> worn,
		                     int x, int y, const color& tint, tint_blend blend) override;
		[[nodiscard]] const shadow_caster::contact_shape* ground_contact(const hb::shared::game::entity& subject,
		                                                              bool lying) override;
		// the one sheet at the current pose (its gear is drawn into it)
		void leg_layers(const hb::shared::game::entity& subject, std::span<const equipped_visual> worn,
		                std::vector<leg_layer>& out) override;
		// One sheet, so two blits are the whole of it; the base's gear no-ops are right for a creature.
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
		entity_hitmask& m_hitmask; // gets each kind's masks from the same decode
		std::unordered_map<std::uint16_t, entity_art> m_art;
	};

} // namespace hb::client
