#pragma once

#include "shared/game/entity.h"
#include "shared/game/entity_registry.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Pixel-perfect hit-testing for any drawn entity - creatures / npcs AND player characters. The renderer
	// path decodes the art into GPU textures and discards the pixels; this keeps the CPU-side alpha instead -
	// per frame a "solid?" bit per pixel - so a cursor can be tested against the entity's ACTUAL silhouette
	// (not a bounding box), with a margin. Parallel to the entity_renderer implementations, kept separate so
	// drawing and hit-testing do not entangle.
	//
	// TWO ART SOURCES, and the caller says which by passing `is_player`. A creature's art is the entity pak
	// keyed by its registry display_id; a PLAYER has no registry entry at all - display_id() is 0 for every
	// player (shared/game/entity.h) and 0 is a REAL creature id rather than a "none" sentinel, so keying a
	// player off it silently resolved some other creature's art and indexed player action ids into a
	// creature's sheet list. Players therefore key off their SEX and load the same sprites/body_<sex> group
	// player_renderer draws, which is what makes a player pickable at all.
	//
	// The mask is the BODY alone (no hair, no worn gear) - the same choice the projected shadow makes. A few
	// pixels of hair at the crown fall inside the caller's hit margin.
	class entity_hitmask
	{
	public:
		entity_hitmask(const asset_archives& archives, const hb::shared::game::entity_registry& registry);

		// True when (rel_x, rel_y) - the cursor RELATIVE to the entity's foot anchor on screen - lands within
		// `margin` pixels (Chebyshev) of a solid pixel of the entity's current action + animation frame.
		[[nodiscard]] bool hit_test(const hb::shared::game::entity& subject, bool is_player, int rel_x, int rel_y,
		                            int margin);

		// Top of the entity's current silhouette relative to its foot anchor (negative = above the foot), for
		// anchoring a label just above the head. A safe default when the art is unavailable.
		[[nodiscard]] int silhouette_top(const hb::shared::game::entity& subject, bool is_player);

	private:
		// one animation frame's solid-pixel mask plus the pivot the renderer draws it with
		struct frame_mask
		{
			int width = 0;
			int height = 0;
			int pivot_x = 0;
			int pivot_y = 0;
			int top_row = 0;                 // first solid row within the frame (for label anchoring)
			std::vector<std::uint8_t> solid; // width*height, 1 = solid (alpha over threshold)
		};
		struct kind_masks
		{
			std::vector<std::vector<frame_mask>> sheets; // [action sheet index][frame index]
			bool usable = false;                         // false when the pak is missing / failed to decode
		};

		// The cache key. Creatures occupy the whole u16 display_id range (0 included), so player keys start
		// above it and can never collide with a creature's.
		static constexpr std::uint32_t player_mask_key_base = 0x10000u;

		[[nodiscard]] static std::uint32_t mask_key(const hb::shared::game::entity& subject, bool is_player);
		// The archive sprite group this entity's masks are decoded from; empty when it cannot be resolved
		// (an unregistered creature), which caches as unusable rather than retrying every frame.
		[[nodiscard]] std::string group_prefix(const hb::shared::game::entity& subject, bool is_player) const;

		kind_masks& ensure_loaded(std::uint32_t key, const std::string& prefix);
		[[nodiscard]] const frame_mask* frame_for(const hb::shared::game::entity& subject, bool is_player);

		const asset_archives& m_archives;
		const hb::shared::game::entity_registry& m_registry;
		std::unordered_map<std::uint32_t, kind_masks> m_masks;
	};

} // namespace hb::client
