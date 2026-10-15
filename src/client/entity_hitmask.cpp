#include "entity_hitmask.h"

#include "asset_archives.h"
#include "creature_renderer.h" // entity_art_group_prefix
#include "player_renderer.h"   // player_body_group_male / _female, player_female_sex
#include "renderer.h"          // rgba_bytes_per_pixel

#include "shared/game/appearance.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace hb::client
{
	entity_hitmask::entity_hitmask(const asset_archives& archives,
	                               const hb::shared::game::entity_registry& registry)
		: m_archives(archives), m_registry(registry)
	{
	}

	std::uint32_t entity_hitmask::mask_key(const hb::shared::game::entity& subject, bool is_player)
	{
		namespace game = hb::shared::game;
		if (is_player)
		{
			return player_mask_key_base +
			       static_cast<std::uint32_t>(subject.look().sex % game::appearance_sex_count);
		}
		return subject.display_id();
	}

	std::string entity_hitmask::group_prefix(const hb::shared::game::entity& subject, bool is_player) const
	{
		namespace game = hb::shared::game;
		if (is_player)
		{
			// the group player_renderer draws, so mask and body share (sheet, frame) with no second mapping
			const bool female = (subject.look().sex % game::appearance_sex_count) == player_female_sex;
			return std::string(female ? player_body_group_female : player_body_group_male);
		}
		const game::entity_entry* entry = m_registry.entry_of(subject.display_id());
		if (entry == nullptr)
		{
			return {};
		}
		return std::string(entity_art_group_prefix) + entry->internal_name;
	}

	entity_hitmask::kind_masks& entity_hitmask::ensure_loaded(std::uint32_t key, const std::string& prefix)
	{
		const auto found = m_masks.find(key);
		if (found != m_masks.end())
		{
			return found->second;
		}
		kind_masks& kind = m_masks[key]; // inserted unusable; filled in below on success

		if (prefix.empty())
		{
			return kind; // no art group could be resolved for this entity
		}

		const std::vector<loaded_sprite> sprites = m_archives.load_group(prefix);
		if (sprites.empty())
		{
			log::warning("entity_hitmask: sprite group {} is empty or absent", prefix);
			return kind;
		}
		fill_masks(kind, prefix, sprites);
		return kind;
	}

	void entity_hitmask::build_from_decoded(std::uint32_t key, std::string_view prefix,
	                                        const std::vector<loaded_sprite>& sprites)
	{
		if (m_masks.contains(key) || sprites.empty())
		{
			return; // already built (the lazy path got there first), or nothing to build from
		}
		fill_masks(m_masks[key], prefix, sprites);
	}

	void entity_hitmask::fill_masks(kind_masks& kind, std::string_view prefix,
	                                const std::vector<loaded_sprite>& sprites)
	{
		kind.sheets.reserve(sprites.size());
		for (const loaded_sprite& sheet : sprites)
		{
			// the archive hands back an already-decoded RGBA8 sheet (a gap slot is empty -> no solid pixels)
			const std::uint8_t* pixels = sheet.rgba.empty() ? nullptr : sheet.rgba.data();
			const int sheet_w = sheet.width;
			const int sheet_h = sheet.height;

			std::vector<frame_mask> frames;
			frames.reserve(sheet.frames.size());
			for (const hb::shared::sprite_sheet::sprite_frame& frame : sheet.frames)
			{
				frame_mask mask;
				mask.width = frame.width;
				mask.height = frame.height;
				mask.pivot_x = frame.pivot_x;
				mask.pivot_y = frame.pivot_y;
				mask.solid.assign(static_cast<std::size_t>(frame.width) * frame.height, 0);

				int first_solid_row = frame.height; // sentinel: no solid pixel yet
				int last_solid_row = -1;
				int first_solid_col = frame.width;
				int last_solid_col = -1;
				if (pixels != nullptr)
				{
					for (int row = 0; row < frame.height; ++row)
					{
						const int src_y = frame.y + row;
						for (int col = 0; col < frame.width; ++col)
						{
							const int src_x = frame.x + col;
							if (src_x < 0 || src_y < 0 || src_x >= sheet_w || src_y >= sheet_h)
							{
								continue;
							}
							const std::size_t src =
								(static_cast<std::size_t>(src_y) * sheet_w + src_x) * rgba_bytes_per_pixel;
							if (pixels[src + hitmask_rgba_alpha_offset] > hitmask_alpha_solid_threshold)
							{
								mask.solid[static_cast<std::size_t>(row) * frame.width + col] = 1;
								if (row < first_solid_row)
								{
									first_solid_row = row;
								}
								last_solid_row = std::max(last_solid_row, row);
								first_solid_col = std::min(first_solid_col, col);
								last_solid_col = std::max(last_solid_col, col);
							}
						}
					}
				}
				mask.top_row = first_solid_row < frame.height ? first_solid_row : 0;
				mask.bottom_row = last_solid_row >= 0 ? last_solid_row : 0;
				mask.left_col = first_solid_col < frame.width ? first_solid_col : 0;
				mask.right_col = last_solid_col >= 0 ? last_solid_col : 0;
				// standing and walking only: the swings, the hit recoil and the lying corpse reach low and wide
				if (last_solid_row >= 0 && kind.sheets.size() <= body_box_last_sheet)
				{
					// the stable body box (HB-0479): every solid frame's box, relative to the foot anchor
					silhouette_box& body = kind.body_box;
					const int left = mask.pivot_x + mask.left_col;
					const int top = mask.pivot_y + mask.top_row;
					const int right = mask.pivot_x + mask.right_col + 1;
					const int bottom = mask.pivot_y + mask.bottom_row + 1;
					body.left = body.valid ? std::min(body.left, left) : left;
					body.top = body.valid ? std::min(body.top, top) : top;
					body.right = body.valid ? std::max(body.right, right) : right;
					body.bottom = body.valid ? std::max(body.bottom, bottom) : bottom;
					body.valid = true;
				}
				frames.push_back(std::move(mask));
			}
			kind.sheets.push_back(std::move(frames));
		}
		kind.usable = true;
#ifdef DEF_CLAUDE_TESTING
		log::debug("entity_hitmask: {} body box l{} t{} r{} b{} (foot-anchor relative)", std::string(prefix), kind.body_box.left,
		           kind.body_box.top, kind.body_box.right, kind.body_box.bottom);
#endif
	}

	entity_hitmask::silhouette_box entity_hitmask::body_bounds(const hb::shared::game::entity& subject,
	                                                           bool is_player)
	{
		const kind_masks& kind = ensure_loaded(mask_key(subject, is_player), group_prefix(subject, is_player));
		return kind.usable ? kind.body_box : silhouette_box{};
	}

	const entity_hitmask::frame_mask* entity_hitmask::frame_for(const hb::shared::game::entity& subject,
	                                                            bool is_player)
	{
		kind_masks& kind = ensure_loaded(mask_key(subject, is_player), group_prefix(subject, is_player));
		if (!kind.usable)
		{
			return nullptr;
		}
		const std::size_t action = subject.action();
		if (action >= kind.sheets.size())
		{
			return nullptr;
		}
		const std::size_t frame = subject.animation_frame();
		if (frame >= kind.sheets[action].size())
		{
			return nullptr;
		}
		return &kind.sheets[action][frame];
	}

	bool entity_hitmask::hit_test(const hb::shared::game::entity& subject, bool is_player, int rel_x, int rel_y,
	                              int margin)
	{
		const frame_mask* mask = frame_for(subject, is_player);
		if (mask == nullptr)
		{
			return false;
		}
		// the renderer draws the frame at foot + pivot, so the cursor's pixel in the frame is rel - pivot
		const int mask_x = rel_x - mask->pivot_x;
		const int mask_y = rel_y - mask->pivot_y;
		for (int dy = -margin; dy <= margin; ++dy)
		{
			const int y = mask_y + dy;
			if (y < 0 || y >= mask->height)
			{
				continue;
			}
			for (int dx = -margin; dx <= margin; ++dx)
			{
				const int x = mask_x + dx;
				if (x < 0 || x >= mask->width)
				{
					continue;
				}
				if (mask->solid[static_cast<std::size_t>(y) * mask->width + x] != 0)
				{
					return true;
				}
			}
		}
		return false;
	}

	int entity_hitmask::silhouette_top(const hb::shared::game::entity& subject, bool is_player)
	{
		const frame_mask* mask = frame_for(subject, is_player);
		if (mask == nullptr)
		{
			return default_top_offset;
		}
		return mask->pivot_y + mask->top_row;
	}

	entity_hitmask::silhouette_box entity_hitmask::silhouette_bounds(const hb::shared::game::entity& subject,
	                                                                  bool is_player)
	{
		silhouette_box box;
		const frame_mask* mask = frame_for(subject, is_player);
		if (mask == nullptr)
		{
			return box;
		}
		box.left = mask->pivot_x + mask->left_col;
		box.top = mask->pivot_y + mask->top_row;
		box.right = mask->pivot_x + mask->right_col + 1;
		box.bottom = mask->pivot_y + mask->bottom_row + 1;
		box.valid = true;
		return box;
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<entity_hitmask::solid_point> entity_hitmask::aim_points(const hb::shared::game::entity& subject,
	                                                                    bool is_player, std::size_t max_count)
	{
		std::vector<solid_point> points;
		const frame_mask* mask = frame_for(subject, is_player);
		if (mask == nullptr || max_count == 0)
		{
			return points;
		}
		// the centroid of the solid pixels: the body's middle, which an idle frame change rarely leaves
		std::int64_t sum_x = 0;
		std::int64_t sum_y = 0;
		for (int y = 0; y < mask->height; ++y)
		{
			for (int x = 0; x < mask->width; ++x)
			{
				if (mask->solid[static_cast<std::size_t>(y) * mask->width + x] != 0)
				{
					points.push_back(solid_point{x + mask->pivot_x, y + mask->pivot_y});
					sum_x += x + mask->pivot_x;
					sum_y += y + mask->pivot_y;
				}
			}
		}
		if (points.empty())
		{
			return points;
		}
		const auto count = static_cast<std::int64_t>(points.size());
		const std::int64_t centre_x = sum_x / count;
		const std::int64_t centre_y = sum_y / count;
		const auto distance = [centre_x, centre_y](const solid_point& point)
		{
			const std::int64_t dx = point.rel_x - centre_x;
			const std::int64_t dy = point.rel_y - centre_y;
			return dx * dx + dy * dy;
		};
		const std::size_t kept = std::min(max_count, points.size());
		std::partial_sort(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(kept), points.end(),
		                  [&distance](const solid_point& a, const solid_point& b) { return distance(a) < distance(b); });
		points.resize(kept);
		return points;
	}
#endif

} // namespace hb::client
