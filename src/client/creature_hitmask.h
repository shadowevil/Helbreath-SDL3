#pragma once

#include "shared/game/entity.h"
#include "shared/game/entity_registry.h"

#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace hb::client
{

class asset_archives;

// Pixel-perfect hit-testing for creatures / npcs. The renderer path decodes a creature's art into GPU
// textures and discards the pixels; this keeps the CPU-side alpha instead - per frame a "solid?" bit per
// pixel - so a cursor can be tested against the creature's ACTUAL silhouette (not a bounding box), with a
// margin. Masks are decoded from the entity pak (same art the creature_renderer draws) and cached per
// display_id, built lazily on first use. Parallel to creature_renderer, kept separate so drawing and
// hit-testing do not entangle.
class creature_hitmask
{
public:
	creature_hitmask(const asset_archives& archives, const hb::shared::game::entity_registry& registry);

	// True when (rel_x, rel_y) - the cursor RELATIVE to the entity's foot anchor on screen - lands within
	// `margin` pixels (Chebyshev) of a solid pixel of the entity's current action + animation frame.
	[[nodiscard]] bool hit_test(const hb::shared::game::entity& subject, int rel_x, int rel_y, int margin);

	// Top of the entity's current silhouette relative to its foot anchor (negative = above the foot), for
	// anchoring a label just above the creature. A safe default when the art is unavailable.
	[[nodiscard]] int silhouette_top(const hb::shared::game::entity& subject);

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

	kind_masks& ensure_loaded(std::uint16_t display_id);
	[[nodiscard]] const frame_mask* frame_for(const hb::shared::game::entity& subject);

	const asset_archives& m_archives;
	const hb::shared::game::entity_registry& m_registry;
	std::unordered_map<std::uint16_t, kind_masks> m_masks;
};

} // namespace hb::client
