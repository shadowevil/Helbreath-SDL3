#pragma once

#include "shared/game/entity.h"
#include "shared/game/entity_registry.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class asset_archives;
	struct loaded_sprite;

	// Alpha above this is a solid, hittable pixel; fainter anti-aliased edges are not. Item and entity
	// hit-testing share it so they agree. The >= 5 px hit margin is the caller's, not baked in here.
	inline constexpr int hitmask_alpha_solid_threshold = 16;
	// Decoded archive sheets are RGBA8 (renderer.h's rgba_bytes_per_pixel), alpha last.
	inline constexpr std::size_t hitmask_rgba_alpha_offset = 3;

	// Pixel-perfect hit-testing against an entity's BODY silhouette. A player keys off its SEX, never its
	// display_id (0 for every player, and a real creature id).
	class entity_hitmask
	{
	public:
		entity_hitmask(const asset_archives& archives, const hb::shared::game::entity_registry& registry);

		// True when (rel_x, rel_y) - the cursor RELATIVE to the entity's foot anchor on screen - lands within
		// `margin` pixels (Chebyshev) of a solid pixel of the entity's current action + animation frame.
		[[nodiscard]] bool hit_test(const hb::shared::game::entity& subject, bool is_player, int rel_x, int rel_y,
		                            int margin);

		// Builds a creature kind's masks (keyed by its display_id) from sheets the caller already decoded, so the
		// kind is not decoded a second time (HB-0173). A no-op when the kind is already built.
		void build_from_decoded(std::uint32_t key, std::string_view prefix,
		                        const std::vector<loaded_sprite>& sprites);

		// Top of the current silhouette relative to the foot anchor (negative = above), for a label over the head.
		// A safe default when the art is unavailable.
		[[nodiscard]] int silhouette_top(const hb::shared::game::entity& subject, bool is_player);

		// The current frame's solid-pixel box relative to the foot anchor (right / bottom exclusive). `valid` is
		// false when the art is unavailable, and the caller picks its own default.
		struct silhouette_box
		{
			int left = 0;
			int top = 0;
			int right = 0;
			int bottom = 0;
			bool valid = false;
		};
		[[nodiscard]] silhouette_box silhouette_bounds(const hb::shared::game::entity& subject, bool is_player);
		// One box per body: the union of every frame's silhouette box, measured once when the masks load. It moves
		// only with the entity, never with the animation (the gm_tag centres on it, HB-0479).
		[[nodiscard]] silhouette_box body_bounds(const hb::shared::game::entity& subject, bool is_player);

#ifdef DEF_CLAUDE_TESTING
		// One solid pixel of the current frame, relative to the foot anchor (hit_test's rel_x / rel_y).
		struct solid_point
		{
			int rel_x = 0;
			int rel_y = 0;
		};

		// Up to `max_count` solid pixels of the current frame, nearest the silhouette's centroid first: the
		// bridge's aim points for an entity. Empty when the art is unavailable.
		[[nodiscard]] std::vector<solid_point> aim_points(const hb::shared::game::entity& subject, bool is_player,
		                                                  std::size_t max_count);
#endif

	private:
		// one animation frame's solid-pixel mask plus the pivot the renderer draws it with
		struct frame_mask
		{
			int width = 0;
			int height = 0;
			int pivot_x = 0;
			int pivot_y = 0;
			int top_row = 0;                 // first solid row within the frame (for label anchoring)
			int bottom_row = 0;              // last solid row, and the first / last solid column
			int left_col = 0;
			int right_col = 0;
			std::vector<std::uint8_t> solid; // width*height, 1 = solid (alpha over threshold)
		};
		struct kind_masks
		{
			std::vector<std::vector<frame_mask>> sheets; // [action sheet index][frame index]
			bool usable = false;                         // false when the pak is missing / failed to decode
			silhouette_box body_box;                     // the union of every frame's box (body_bounds)
		};

		// Creatures occupy the whole u16 display_id range (0 included), so player keys start above it.
		static constexpr std::uint32_t player_mask_key_base = 0x10000u;
		// silhouette_top's "above the foot" fallback when no art is available.
		static constexpr int default_top_offset = -32;
		// body_bounds unions sheets 0..this: stand_peace, stand_combat, walk_peace, walk_combat (entity_action order)
		static constexpr std::size_t body_box_last_sheet = 3;

		// Fills `kind` from decoded sheets (the one mask-building loop).
		void fill_masks(kind_masks& kind, std::string_view prefix, const std::vector<loaded_sprite>& sprites);

		// Resolving an entity's masks.
		[[nodiscard]] static std::uint32_t mask_key(const hb::shared::game::entity& subject, bool is_player);
		// The group this entity's masks decode from; empty (cached unusable, never retried) when unresolvable.
		[[nodiscard]] std::string group_prefix(const hb::shared::game::entity& subject, bool is_player) const;
		kind_masks& ensure_loaded(std::uint32_t key, const std::string& prefix);
		[[nodiscard]] const frame_mask* frame_for(const hb::shared::game::entity& subject, bool is_player);

		const asset_archives& m_archives;
		const hb::shared::game::entity_registry& m_registry;
		std::unordered_map<std::uint32_t, kind_masks> m_masks;
	};

} // namespace hb::client
