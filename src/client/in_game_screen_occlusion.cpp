#include "in_game_screen.h"
#include "world_colors.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "frame_timing.h" // gated internally by DEF_CLAUDE_TESTING
#include "renderer.h"
#include "sprite.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The in-game screen's occlusion: art-rect culling (HB-0340), walk-behind depth (HB-0341), the see-through bubble (HB-0342).
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	//=============================================================================
	// HB-0340: objects cull by their art rect, measured once per display id; ground items by their tile.
	//=============================================================================

	in_game_screen::object_art_extent in_game_screen::object_art_extent_of(std::uint16_t display_id, bool stump)
	{
		// a stump has art of its own, so it takes the slot beside its tree's: (display id, stump flag)
		const std::size_t slot = (static_cast<std::size_t>(display_id) << extent_slot_stump_bits)
		                         | (stump ? extent_slot_stump_flag : 0);
		if (slot >= m_object_art_extents.size())
		{
			m_object_art_extents.resize(slot + 1);
		}
		object_art_extent& extent = m_object_art_extents[slot];
		if (extent.measured)
		{
			return extent;
		}
		const object_art_ref art_ref = object_art_of(display_id, stump);
		const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
		if (frame.width == 0 || frame.height == 0)
		{
			// a stump-less felled tree is measured empty for good (nothing to draw, never reaches the view); any other
			// art not loaded yet, or a blank cell: an empty rect never reaches the view, and is measured again
			extent.measured = stump;
			return extent;
		}
		// the rect the object is drawn at: anchor tile + the frame's own pivot, as draw_world_sprites places it
		extent.left = frame.pivot_x - object_anchor_offset;
		extent.top = frame.pivot_y - object_anchor_offset;
		extent.width = frame.width;
		extent.height = frame.height;
		// the furthest a shadow can fall: every light reins its stretch in at max_stretch per pixel of height, which
		// the authored length scales (a squash past 1 lengthens the vertical part) and the offset carries further
		const object_shadows::caster* knobs = object_shadows::find(display_id);
		if (knobs != nullptr && knobs->casts)
		{
			// squash scales only the vertical part: above 1 it lengthens the reach, below 1 the horizontal part
			// still reaches as far, so it never shrinks the bound
			const double stretch =
				light_source::max_stretch * knobs->length * std::max(knobs->squash, object_shadows::neutral_squash);
			extent.shadow_reach = static_cast<int>(std::ceil(stretch * frame.height))
			                    + std::max(std::abs(knobs->offset_x), std::abs(knobs->offset_y));
		}
		extent.measured = true;
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::art_rect_measures);
#endif
		return extent;
	}

	bool in_game_screen::reaches_view(const rect& area, int margin) const
	{
		if (area.width <= 0 || area.height <= 0)
		{
			return false;
		}
		// HB-0828: down through the world layer's bottom overscan, so the art there stamps the roots it covers
		const int layer_bottom = m_camera.view_height() + renderer::world_overscan_bottom_px;
		return area.x + area.width + margin > 0 && area.x - margin < m_camera.view_width()
		       && area.y + area.height + margin > 0 && area.y - margin < layer_bottom;
	}

	bool in_game_screen::rects_overlap(const rect& a, const rect& b)
	{
		return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
	}

	//=============================================================================
	// HB-0341 walk-behind depth: a large object's art stays whole; its rows vary per tile column, in a stamp.
	//=============================================================================

	const in_game_screen::object_depth_columns& in_game_screen::depth_columns_of(const map_object& object)
	{
		// the answer for a type not yet derivable (its art is not loaded): the single anchor row, not cached
		static const object_depth_columns single_row{};
		if (object.is_stump())
		{
			return single_row; // HB-0750: a stump is low and never a walk-behind occluder
		}
		std::uint64_t key =
			(static_cast<std::uint64_t>(object.gameobject_id) << depth_column_key_display_bits) | object.display_id;
#ifdef DEF_CLAUDE_TESTING
		if (object.dev_placed)
		{
			key |= depth_column_key_dev_flag; // HB-0802: its footprint may be the art's own, not its type's
		}
#endif
		if (const auto found = m_object_depth_columns.find(key); found != m_object_depth_columns.end())
		{
			return found->second;
		}
		const object_art_extent extent = object_art_extent_of(object.display_id, object.is_stump());
		if (!extent.measured)
		{
			return single_row;
		}
		object_depth_columns columns;
		// the tile columns the art spans, from the anchor tile; columns are world-tile aligned, not art aligned
		const auto tile_column_of = [](int pixel)
		{
			return static_cast<int>(std::floor(static_cast<double>(pixel) / tile_pixels));
		};
		columns.first_dx = tile_column_of(extent.left);
		const int column_count = tile_column_of(extent.left + extent.width - 1) - columns.first_dx + 1;
		const std::span<const game::footprint_offset> footprint = object_footprint(object);
		if (column_count > 1 && !footprint.empty())
		{
			if (static_cast<std::size_t>(column_count) > column_depth_max_columns)
			{
				hb::log::warning("walk-behind: gameobject {} art spans {} tile columns, past the shader's {} - it "
				                 "keeps the single anchor row",
				                 object.gameobject_id, column_count, column_depth_max_columns);
			}
			else
			{
				columns.front_dy.resize(static_cast<std::size_t>(column_count));
				for (int column = 0; column < column_count; ++column)
				{
					// the front-most (largest dy) footprint tile in this column; a column with none takes the
					// nearest column's, the nearer-front one on a tie, so an overhang hides rather than shows
					const int dx = columns.first_dx + column;
					int best_distance = std::numeric_limits<int>::max();
					int front = 0;
					for (const game::footprint_offset& tile : footprint)
					{
						const int distance = std::abs(tile.dx - dx);
						if (distance < best_distance || (distance == best_distance && tile.dy > front))
						{
							best_distance = distance;
							front = tile.dy;
						}
					}
					columns.front_dy[static_cast<std::size_t>(column)] = front;
				}
				columns.max_front_dy = *std::ranges::max_element(columns.front_dy);
				// all at the anchor row is exactly the single-row picture: no shader for nothing
				columns.large = std::ranges::any_of(columns.front_dy, [](int dy) { return dy != 0; });
				// SEAM (HB-0341 step 4): a per-type authored override from the client object registry would replace
				// front_dy here, before it is cached. None exists yet; the derived rows are the whole answer.
			}
		}
		const auto inserted = m_object_depth_columns.emplace(key, std::move(columns));
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::row_derivations);
		if (inserted.first->second.large)
		{
			journal_depth_columns(object, inserted.first->second);
		}
#endif
		return inserted.first->second;
	}

	void in_game_screen::collect_walk_behind_occluders()
	{
		m_walk_behind_occluders.clear();
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		for (std::size_t index = 0; index < m_draw_items.size(); ++index)
		{
			draw_item& item = m_draw_items[index];
			if (item.depth_columns == nullptr)
			{
				continue;
			}
			const object_art_extent extent = object_art_extent_of(item.object->display_id, item.object->is_stump());
			item.occluder_index = static_cast<int>(m_walk_behind_occluders.size());
			m_walk_behind_occluders.push_back(walk_behind_occluder{
				index, item.object, item.depth_columns,
				rect{origin_x + item.object->tile_x * tile_pixels + extent.left,
			         origin_y + item.object->tile_y * tile_pixels + extent.top, extent.width, extent.height}});
		}
	}

	void in_game_screen::draw_world_occluders(renderer& target)
	{
		const int view_tile_y = depth_view_tile_y();
		for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
		{
			if (!target.begin_column_depth(object_column_rows(occluder, view_tile_y)))
			{
				return; // an incomplete stamp: m_walk_behind_live stays false, so nothing tests against it
			}
			// white: the shader writes the rows; the tint carries only the coverage
			stamp_caster_silhouette(target, m_draw_items[occluder.item_index], 0.0, {}, untinted_color);
			target.end_column_depth();
		}
		m_walk_behind_live = true;
	}

	column_depth_rows in_game_screen::object_column_rows(const walk_behind_occluder& occluder, int view_tile_y)
	{
		const std::vector<int>& front_dy = occluder.columns->front_dy;
		const std::size_t count = std::min(front_dy.size(), m_column_rows.size());
		for (std::size_t column = 0; column < count; ++column)
		{
			const double row = static_cast<double>(occluder.object->tile_y + front_dy[column]) + depth_tile_center_row;
			m_column_rows[column] = static_cast<float>(depth_row_biased(row, view_tile_y));
		}
		const int first_tile_x = occluder.object->tile_x + occluder.columns->first_dx;
		return column_depth_rows{static_cast<float>(m_camera.origin_x() + first_tile_x * tile_pixels),
		                         static_cast<float>(tile_pixels), std::span<const float>(m_column_rows.data(), count)};
	}

	object_front_rows in_game_screen::front_rows_of(const map_object& object, const object_depth_columns& columns)
	{
		return object_front_rows{object.tile_x + columns.first_dx, object.tile_y,
		                         std::span<const int>(columns.front_dy)};
	}

	void in_game_screen::raise_over_large_objects(std::vector<draw_item>& items)
	{
		for (const draw_item& large : items)
		{
			if (large.depth_columns == nullptr || large.depth_columns->front_dy.empty())
			{
				continue;
			}
			const object_front_rows front = front_rows_of(*large.object, *large.depth_columns);
			// the columns a renderable's art can reach this object from
			const int reach_first = front.first_tile_x - walk_behind_subject_reach_tiles;
			const int reach_last = front.first_tile_x + static_cast<int>(front.front_dy.size()) - 1
			                       + walk_behind_subject_reach_tiles;
			for (draw_item& item : items)
			{
				// only what would draw BEFORE the object (an earlier row, or the same row further west) is moved
				const bool sorts_before = item.tile_y < large.tile_y
				                          || (item.tile_y == large.tile_y && item.tile_x < large.tile_x);
				if (item.object != nullptr || item.draw_band != large.draw_band || !sorts_before
				    || item.tile_x < reach_first || item.tile_x > reach_last || !front.in_front(item.tile_x, item.tile_y))
				{
					continue;
				}
				item.tile_y = large.tile_y;
				item.tile_x = large.tile_x;
			}
		}
	}

	bool in_game_screen::begin_subject_walk_behind(renderer& target, const world_point& foot, int view_tile_y,
	                                               std::size_t item_index, bool bubble, bubble_reveal* reveal_out)
	{
		if (!m_walk_behind_live)
		{
			return false;
		}
		const double row = foot.y / tile_pixels;
		const rect reach{m_camera.to_screen_x(foot.x) - walk_behind_subject_half_width,
		                 m_camera.to_screen_y(foot.y) - walk_behind_subject_height, 2 * walk_behind_subject_half_width,
		                 walk_behind_subject_height + walk_behind_subject_depth};
		bool tested = false;
		// HB-0342: drawn before every art that can hide it, and the bubble fades each of them over it
		bool under_faded_art = true;
		for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
		{
			// only an object with a column nearer than this character can hide any of it
			const double nearest = static_cast<double>(occluder.object->tile_y + occluder.columns->max_front_dy)
			                       + depth_tile_center_row;
			if (nearest > row && rects_overlap(reach, occluder.art))
			{
				tested = true;
				if (occluder.item_index < item_index || !m_draw_items[occluder.item_index].bubble_fade)
				{
					under_faded_art = false;
				}
			}
		}
		if (!tested)
		{
			return false;
		}
		const bool in_bubble = bubble && m_bubble_amount > 0.0f && rects_overlap(reach, m_bubble_grown);
		const bubble_reveal reveal = !in_bubble        ? bubble_reveal::none
		                             : under_faded_art ? bubble_reveal::whole
		                                               : bubble_reveal::faint;
		if (reveal_out != nullptr)
		{
			*reveal_out = reveal;
		}
		const bool opened = target.begin_walk_behind(static_cast<float>(depth_row_biased(row, view_tile_y)), reveal);
		if (opened && in_bubble)
		{
			++m_bubble_revealed;
		}
		return opened;
	}

	double in_game_screen::occluder_column_row(const walk_behind_occluder& occluder, int view_x, int& column) const
	{
		const int first_left = m_camera.origin_x() + (occluder.object->tile_x + occluder.columns->first_dx) * tile_pixels;
		const int count = static_cast<int>(occluder.columns->front_dy.size());
		column = std::clamp(static_cast<int>(std::floor(static_cast<double>(view_x - first_left) / tile_pixels)), 0,
		                    count - 1);
		const int front_dy = occluder.columns->front_dy[static_cast<std::size_t>(column)];
		return static_cast<double>(occluder.object->tile_y + front_dy) + depth_tile_center_row;
	}

	//=============================================================================
	// HB-0342 see-through bubble: around the local player, nearer art fades and hidden characters show faintly.
	//=============================================================================

	bool in_game_screen::object_can_hide(const map_object& object)
	{
		// standing art casts a shadow (objects, trees) or blocks tiles (buildings); a decal or a walk-on does neither;
		// HB-0750: a stump is too low to hide anyone
		return !object.is_stump() && (object_shadows::casts(object.display_id) || !object.footprint.empty());
	}

	void in_game_screen::prepare_bubble(renderer& target, double extra_seconds)
	{
		m_bubble_hidden = false;
		m_bubble_covered = 0;
		m_bubble_samples = 0;
		m_bubble_faded = 0;
		m_bubble_faded_items.clear();
		m_bubble_revealed = 0;
		m_bubble_amount = 0.0f;
		m_bubble_shape = see_through_bubble{};
		m_bubble_body = rect{};
		m_bubble_grown = rect{};
		m_bubble_box_drawn = rect{};
		m_bubble_candidates.clear();
		// a corpse draws under everything, so a dead player gets no bubble
		const auto player = std::ranges::find_if(m_draw_items, [this](const draw_item& item)
		{
			return item.entity == &m_player && item.draw_band == live_draw_band;
		});
		if (!target.bubble_available() || !m_bubble_has_measure || player == m_draw_items.end())
		{
			m_bubble_faded_resources.clear(); // no stale pointers while the bubble is off
			m_bubble_weight = 0.0; // the fallback draws exactly as before, and a later bubble eases in from nothing
			target.set_bubble(m_bubble_shape);
			build_bubble_mask(target); // amount is 0: clears the mask
			return;
		}
		m_bubble_player_item = static_cast<std::size_t>(player - m_draw_items.begin());
		const world_point foot = entity_render_center(m_player, extra_seconds, tile_pixels);
		const int anchor_x = m_camera.to_screen_x(foot.x);
		const int anchor_y = m_camera.to_screen_y(foot.y);
		const auto box_at = [&](const bubble_extent& box)
		{
			const int left = static_cast<int>(std::floor(anchor_x + box.left));
			const int top = static_cast<int>(std::floor(anchor_y + box.top));
			return rect{left, top, static_cast<int>(std::ceil(anchor_x + box.right)) - left,
			            static_cast<int>(std::ceil(anchor_y + box.bottom)) - top};
		};
		// occlusion samples the body as last drawn; the shape follows the eased box
		m_bubble_body = box_at(m_bubble_measured);
		const bubble_extent& eased = m_bubble_has_box ? m_bubble_box : m_bubble_measured;
		m_bubble_amount = bubble_strength * static_cast<float>(m_bubble_weight);
		// centred on the drawn box, the core through its corners; whole to +margin, then eased out to +edge
		const double half_x = (eased.right - eased.left) / 2.0;
		const double half_y = (eased.bottom - eased.top) / 2.0;
		const double centre_x = anchor_x + eased.left + half_x;
		const double centre_y = anchor_y + eased.top + half_y;
		m_bubble_shape = see_through_bubble{static_cast<float>(centre_x),
		                                    static_cast<float>(centre_y),
		                                    static_cast<float>(half_x) * bubble_core_scale,
		                                    static_cast<float>(half_y) * bubble_core_scale,
		                                    bubble_margin_pixels,
		                                    bubble_feather_pixels,
		                                    m_bubble_amount};
		m_bubble_box_drawn = box_at(eased);
		const double reach_x = m_bubble_shape.core_x + bubble_edge_pixels;
		const double reach_y = m_bubble_shape.core_y + bubble_edge_pixels;
		const int grown_left = static_cast<int>(std::floor(centre_x - reach_x));
		const int grown_top = static_cast<int>(std::floor(centre_y - reach_y));
		m_bubble_grown = rect{grown_left, grown_top, static_cast<int>(std::ceil(centre_x + reach_x)) - grown_left,
		                      static_cast<int>(std::ceil(centre_y + reach_y)) - grown_top};
		const double player_row = foot.y / tile_pixels;
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		// swap keeps both vectors' capacity, so a frame allocates nothing
		m_bubble_faded_before.swap(m_bubble_faded_resources);
		m_bubble_faded_resources.clear();
		for (std::size_t index = 0; index < m_draw_items.size(); ++index)
		{
			draw_item& item = m_draw_items[index];
			if (item.object == nullptr || item.shadow_only || !object_can_hide(*item.object))
			{
				continue;
			}
			if (m_context.content.object_no_see_through(item.object->gameobject_id))
			{
				continue; // HB-0655: flagged types never fade and never join the bubble
			}
			const bool after = index > m_bubble_player_item;
			if (!after)
			{
				// drawn before the player: only a large object's nearer column can hide it, and only while the
				// walk-behind test is live this frame (without it the player simply draws over the object)
				if (item.occluder_index < 0 || !m_walk_behind_live)
				{
					continue;
				}
				const walk_behind_occluder& occluder =
					m_walk_behind_occluders[static_cast<std::size_t>(item.occluder_index)];
				const double nearest = static_cast<double>(occluder.object->tile_y + occluder.columns->max_front_dy)
				                       + depth_tile_center_row;
				if (nearest <= player_row)
				{
					continue;
				}
			}
			const object_art_extent extent = object_art_extent_of(item.object->display_id, item.object->is_stump());
			const rect art{origin_x + item.object->tile_x * tile_pixels + extent.left,
			               origin_y + item.object->tile_y * tile_pixels + extent.top, extent.width, extent.height};
			if (!rects_overlap(art, m_bubble_grown))
			{
				continue;
			}
			const bool overlaps_body = rects_overlap(art, m_bubble_body);
			const bool resource = object_is_resource(*item.object);
			if (resource && !overlaps_body)
			{
				continue; // HB-0648: a strike node fades only when it hides the body itself
			}
			if (overlaps_body)
			{
				// resolved once per candidate: the masks and the frame it draws now (a wind tree's wind frame)
				const object_art_ref art_ref = object_art_of(item.object->display_id, item.object->is_stump());
				const std::size_t frame =
					object_frame_now(*item.object, art_ref, m_ambient_life_seconds + extra_seconds);
				const bubble_candidate candidate{&item, art, after, art_ref.shadows, art_ref.sheet, frame};
				if (resource)
				{
					const bool was_faded = std::ranges::find(m_bubble_faded_before, item.object) != m_bubble_faded_before.end();
					const double share = was_faded ? resource_bubble_leave_share : resource_bubble_hidden_share;
					if (candidate.shadows == nullptr
					    || !resource_hides_body(candidate, anchor_x, anchor_y, player_row, share))
					{
						continue;
					}
					m_bubble_faded_resources.push_back(item.object);
				}
				m_bubble_candidates.push_back(candidate);
			}
			item.bubble_fade = true;
		}
		// the body's own solid pixels on a coarse grid, each tested against every art that overlaps the body
		if (!m_bubble_candidates.empty())
		{
			for (int y = m_bubble_body.y; y < m_bubble_body.y + m_bubble_body.height; y += bubble_sample_step)
			{
				for (int x = m_bubble_body.x; x < m_bubble_body.x + m_bubble_body.width; x += bubble_sample_step)
				{
					if (!m_hitmask.hit_test(m_player, true, x - anchor_x, y - anchor_y, 0))
					{
						continue;
					}
					++m_bubble_samples;
					if (std::ranges::any_of(m_bubble_candidates, [&](const bubble_candidate& candidate)
					    {
						    return bubble_point_hidden(candidate, x, y, player_row);
					    }))
					{
						++m_bubble_covered;
					}
				}
			}
		}
		m_bubble_hidden = m_bubble_covered >= bubble_min_covered_samples;
		target.set_bubble(m_bubble_shape);
		build_bubble_mask(target);
	}

	namespace
	{
		// One neighbour of a chamfer pass: its offset and the distance step to it.
		struct chamfer_step
		{
			int dx;
			int dy;
			int cost;
		};

		// The neighbours already visited by a forward raster scan; the backward pass uses them mirrored.
		constexpr std::array<chamfer_step, 8> chamfer_forward{{{-1, 0, 5}, {-1, -1, 7}, {0, -1, 5}, {1, -1, 7},
		                                                       {-2, -1, 11}, {-1, -2, 11}, {1, -2, 11}, {2, -1, 11}}};

		// Two-pass chamfer distance transform over a width x height grid: `distance` enters as 0 at sources and
		// "far" elsewhere, and leaves as the distance to the nearest source in 1/5-texel units.
		void chamfer_transform(std::span<std::uint16_t> distance, int width, int height)
		{
			const auto relax = [&](int x, int y, int sign)
			{
				std::uint16_t& here = distance[static_cast<std::size_t>(y * width + x)];
				for (const chamfer_step& step : chamfer_forward)
				{
					const int nx = x + sign * step.dx;
					const int ny = y + sign * step.dy;
					if (nx < 0 || nx >= width || ny < 0 || ny >= height)
					{
						continue;
					}
					const int through = distance[static_cast<std::size_t>(ny * width + nx)] + step.cost;
					if (through < here)
					{
						here = static_cast<std::uint16_t>(through);
					}
				}
			};
			for (int y = 0; y < height; ++y)
			{
				for (int x = 0; x < width; ++x)
				{
					relax(x, y, 1);
				}
			}
			for (int y = height - 1; y >= 0; --y)
			{
				for (int x = width - 1; x >= 0; --x)
				{
					relax(x, y, -1);
				}
			}
		}

		constexpr float smooth_span_floor = 0.0001f;  // keeps a zero-width feather from dividing by zero
		constexpr float half_texel = 0.5f;            // a covered texel's centre sits this far inside the tile edge
		constexpr float mask_channel_max = 255.0f;    // the mask's 8-bit full value
		constexpr int blur_radius = 1;                // texels either side of the box blur (3x3)

		// Smoothstep of `value` between `low` and `high`: 0 at or below low, 1 at or above high.
		float smooth_between(float low, float high, float value)
		{
			const float t = std::clamp((value - low) / std::max(high - low, smooth_span_floor), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}
	} // namespace

	void in_game_screen::build_bubble_mask(renderer& target)
	{
		m_bubble_mask_tiles = 0;
#ifdef DEF_CLAUDE_TESTING
		m_bubble_mask_build_micros = 0;
		m_bubble_mask_upload_micros = 0;
#endif
		m_bubble_mask_w = 0;
		m_bubble_mask_h = 0;
		target.set_bubble_mask(bubble_mask{});
		if (m_bubble_amount <= 0.0f || m_bubble_shape.core_x <= 0.0f)
		{
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		const auto started = std::chrono::steady_clock::now();
#endif
		// the mask covers the footprint tiles' bounds plus what the grown, feathered edge reaches (clipped to the
		// bubble's bounds), on a texel-aligned origin: a lone tree is a few hundred texels, not the whole bubble
		const int reach = static_cast<int>(std::ceil(bubble_footprint_reach_pixels));
		const rect limit{m_bubble_grown.x - reach, m_bubble_grown.y - reach, m_bubble_grown.width + 2 * reach,
		                 m_bubble_grown.height + 2 * reach};
		const int camera_x = m_camera.origin_x();
		const int camera_y = m_camera.origin_y();
		// calls visit(left, top) for each footprint tile of a faded object, in view px
		const auto for_each_tile = [&](const auto& visit)
		{
			for (const draw_item& item : m_draw_items)
			{
				if (!item.bubble_fade || item.object == nullptr || item.object->footprint.empty())
				{
					continue;
				}
				for (const game::footprint_offset& tile : item.object->footprint)
				{
					visit(camera_x + (item.object->tile_x + tile.dx) * tile_pixels,
					      camera_y + (item.object->tile_y + tile.dy) * tile_pixels);
				}
			}
		};
		int bounds_left = std::numeric_limits<int>::max();
		int bounds_top = std::numeric_limits<int>::max();
		int bounds_right = std::numeric_limits<int>::lowest();
		int bounds_bottom = std::numeric_limits<int>::lowest();
		for_each_tile([&](int left, int top)
		{
			if (!rects_overlap(rect{left, top, tile_pixels, tile_pixels}, limit))
			{
				return;
			}
			bounds_left = std::min(bounds_left, left);
			bounds_top = std::min(bounds_top, top);
			bounds_right = std::max(bounds_right, left + tile_pixels);
			bounds_bottom = std::max(bounds_bottom, top + tile_pixels);
		});
		if (bounds_left > bounds_right)
		{
			return; // no footprint under the bubble: the renderer keeps its empty mask and the shader skips it
		}
		const auto aligned_origin = [](int pixel)
		{
			return static_cast<int>(std::floor(static_cast<double>(pixel) / bubble_mask_texel_pixels))
			       * bubble_mask_texel_pixels;
		};
		const int origin_px_x = aligned_origin(std::max(bounds_left - reach, limit.x));
		const int origin_px_y = aligned_origin(std::max(bounds_top - reach, limit.y));
		// ASSUMPTION: a bubble fits bubble_mask_max_texels * bubble_mask_texel_pixels (1024) draw px a side. A wider
		// one is clipped at the right/bottom: footprints there simply fade like any art (no mask), never wrong.
		const auto texels_for = [](int span_pixels)
		{
			return std::min((span_pixels + bubble_mask_texel_pixels - 1) / bubble_mask_texel_pixels,
			                bubble_mask_side_texels);
		};
		const int width = texels_for(std::min(bounds_right + reach, limit.x + limit.width) - origin_px_x);
		const int height = texels_for(std::min(bounds_bottom + reach, limit.y + limit.height) - origin_px_y);
		const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
		if (m_bubble_mask_to_tiles.size() < count)
		{
			// first use or a bigger bubble: grows once to the cap, so no later frame allocates
			const std::size_t cap = static_cast<std::size_t>(bubble_mask_side_texels) * bubble_mask_side_texels;
			m_bubble_mask_to_tiles.resize(cap);
			m_bubble_mask_to_clear.resize(cap);
			m_bubble_mask_texels.resize(cap);
			m_bubble_mask_blurred.resize(cap);
		}
		const std::span<std::uint16_t> to_tiles{m_bubble_mask_to_tiles.data(), count};
		const std::span<std::uint16_t> to_clear{m_bubble_mask_to_clear.data(), count};
		std::ranges::fill(to_tiles, chamfer_far);
		std::ranges::fill(to_clear, std::uint16_t{0});

		// rasterize every faded object's unwalkable tiles as texel rectangles
		const auto texel_of = [](int pixel_offset)
		{
			return static_cast<int>(std::lround(static_cast<double>(pixel_offset) / bubble_mask_texel_pixels));
		};
		for_each_tile([&](int view_left, int view_top)
		{
			const int left = view_left - origin_px_x;
			const int top = view_top - origin_px_y;
			const int x0 = std::max(texel_of(left), 0);
			const int x1 = std::min(texel_of(left + tile_pixels), width);
			const int y0 = std::max(texel_of(top), 0);
			const int y1 = std::min(texel_of(top + tile_pixels), height);
			if (x0 >= x1 || y0 >= y1)
			{
				return;
			}
			++m_bubble_mask_tiles;
			for (int y = y0; y < y1; ++y)
			{
				for (int x = x0; x < x1; ++x)
				{
					const std::size_t at = static_cast<std::size_t>(y * width + x);
					to_tiles[at] = 0;
					to_clear[at] = chamfer_far;
				}
			}
		});
		if (m_bubble_mask_tiles == 0)
		{
			return; // no footprint under the bubble: the renderer keeps its empty mask and the shader skips it
		}

		// erode the tile union (distance to a clear texel), keep the core, then grow it by the corner radius
		chamfer_transform(to_clear, width, height);
		constexpr float texel = static_cast<float>(bubble_mask_texel_pixels);
		constexpr float units_per_texel = static_cast<float>(chamfer_axial);
		// a covered texel's centre sits half a texel inside the tile edge
		const auto pixels_of = [](std::uint16_t units)
		{
			return (static_cast<float>(units) / units_per_texel - half_texel) * texel;
		};
		for (std::size_t at = 0; at < count; ++at)
		{
			const bool covered = to_tiles[at] == 0;
			const bool core = covered && pixels_of(to_clear[at]) >= bubble_footprint_erode_pixels;
			to_tiles[at] = core ? std::uint16_t{0} : chamfer_far;
		}
		chamfer_transform(to_tiles, width, height);
		const float solid = bubble_footprint_corner_radius_pixels;
		for (std::size_t at = 0; at < count; ++at)
		{
			const float outside = std::max(pixels_of(to_tiles[at]), 0.0f);
			const float keep = 1.0f - smooth_between(solid, solid + bubble_footprint_feather_pixels, outside);
			m_bubble_mask_texels[at] = static_cast<std::uint8_t>(std::lround(keep * mask_channel_max));
		}
		// one 3x3 box blur: softens the concave corners the distance grow leaves sharp
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				int sum = 0;
				int taken = 0;
				for (int dy = -blur_radius; dy <= blur_radius; ++dy)
				{
					for (int dx = -blur_radius; dx <= blur_radius; ++dx)
					{
						const int nx = x + dx;
						const int ny = y + dy;
						if (nx >= 0 && nx < width && ny >= 0 && ny < height)
						{
							sum += m_bubble_mask_texels[static_cast<std::size_t>(ny * width + nx)];
							++taken;
						}
					}
				}
				m_bubble_mask_blurred[static_cast<std::size_t>(y * width + x)] = static_cast<std::uint8_t>(sum / taken);
			}
		}
		m_bubble_mask_texels.swap(m_bubble_mask_blurred);
		m_bubble_mask_w = width;
		m_bubble_mask_h = height;
#ifdef DEF_CLAUDE_TESTING
		const auto built = std::chrono::steady_clock::now();
#endif
		target.set_bubble_mask(bubble_mask{static_cast<float>(origin_px_x), static_cast<float>(origin_px_y),
		                                   static_cast<float>(bubble_mask_texel_pixels), width, height,
		                                   std::span<const std::uint8_t>{m_bubble_mask_texels.data(), count}});
#ifdef DEF_CLAUDE_TESTING
		const auto uploaded = std::chrono::steady_clock::now();
		m_bubble_mask_build_micros = std::chrono::duration_cast<std::chrono::microseconds>(built - started).count();
		m_bubble_mask_upload_micros = std::chrono::duration_cast<std::chrono::microseconds>(uploaded - built).count();
#endif
	}

	bool in_game_screen::bubble_point_hidden(const bubble_candidate& candidate, int view_x, int view_y,
	                                         double player_row) const
	{
		if (!candidate.art.contains(view_x, view_y))
		{
			return false;
		}
		const std::uint8_t alpha = candidate.shadows->alpha_at(candidate.sheet, candidate.frame,
		                                                       view_x - candidate.art.x, view_y - candidate.art.y);
		if (alpha < bubble_cover_alpha)
		{
			return false;
		}
		if (candidate.after)
		{
			return true; // it draws over the player wherever it is opaque
		}
		// drawn before the player: hidden only under a column nearer than it, as the walk-behind test decides
		int column = 0;
		const walk_behind_occluder& occluder =
			m_walk_behind_occluders[static_cast<std::size_t>(candidate.item->occluder_index)];
		return occluder_column_row(occluder, view_x, column) > player_row;
	}

	bool in_game_screen::resource_hides_body(const bubble_candidate& candidate, int anchor_x, int anchor_y,
	                                         double player_row, double share)
	{
		// the bubble's own body grid, limited to where the rock's art overlaps it
		int body_samples = 0;
		int hidden_samples = 0;
		for (int y = m_bubble_body.y; y < m_bubble_body.y + m_bubble_body.height; y += bubble_sample_step)
		{
			for (int x = m_bubble_body.x; x < m_bubble_body.x + m_bubble_body.width; x += bubble_sample_step)
			{
				if (!m_hitmask.hit_test(m_player, true, x - anchor_x, y - anchor_y, 0))
				{
					continue;
				}
				++body_samples;
				if (bubble_point_hidden(candidate, x, y, player_row))
				{
					++hidden_samples;
				}
			}
		}
		return body_samples > 0
		       && static_cast<double>(hidden_samples) > share * static_cast<double>(body_samples);
	}

	void in_game_screen::advance_bubble(double step_seconds)
	{
		if (m_bubble_has_measure)
		{
			if (!m_bubble_has_box)
			{
				m_bubble_box = m_bubble_measured;
				m_bubble_has_box = true;
			}
			else
			{
				// exponential follow: the same pace whatever the frame rate
				const double follow = 1.0 - std::exp(-step_seconds / bubble_box_smoothing_seconds);
				m_bubble_box.left += (m_bubble_measured.left - m_bubble_box.left) * follow;
				m_bubble_box.top += (m_bubble_measured.top - m_bubble_box.top) * follow;
				m_bubble_box.right += (m_bubble_measured.right - m_bubble_box.right) * follow;
				m_bubble_box.bottom += (m_bubble_measured.bottom - m_bubble_box.bottom) * follow;
			}
		}
		// linear in and out over the ease time
		const double goal = m_bubble_hidden ? 1.0 : 0.0;
		const double step = step_seconds / bubble_ease_seconds;
		m_bubble_weight = goal > m_bubble_weight ? std::min(goal, m_bubble_weight + step)
		                                         : std::max(goal, m_bubble_weight - step);
	}

#ifdef DEF_CLAUDE_TESTING
	const in_game_screen::walk_behind_occluder* in_game_screen::occluder_in_front(int view_x, int view_y, double row,
	                                                                              int& column) const
	{
		// back to front in reverse: the last drawn holds the pixel
		for (auto it = m_walk_behind_occluders.rbegin(); it != m_walk_behind_occluders.rend(); ++it)
		{
			if (!it->art.contains(view_x, view_y))
			{
				continue;
			}
			int at = 0;
			if (occluder_column_row(*it, view_x, at) > row)
			{
				column = at;
				return &*it;
			}
		}
		return nullptr;
	}

	void in_game_screen::journal_depth_columns(const map_object& object, const object_depth_columns& columns)
	{
		journal_record(journal_channel::state_map, "walk_behind_columns", [&](journal_fields& fields)
		{
			std::string rows;
			for (const int dy : columns.front_dy)
			{
				rows += rows.empty() ? std::to_string(dy) : "," + std::to_string(dy);
			}
			fields.add("gameobject", object.gameobject_id)
				.add("display", object.display_id)
				.add("first_dx", columns.first_dx)
				.add("columns", columns.front_dy.size())
				.add("front_dy", rows);
		});
	}

	void in_game_screen::journal_walk_behind(double extra_seconds)
	{
		const world_point foot = entity_render_center(m_player, extra_seconds, tile_pixels);
		const double row = foot.y / tile_pixels;
		// a point inside the body, half a tile above the feet, is what a wall in front would cover first
		const int view_x = m_camera.to_screen_x(foot.x);
		const int view_y = m_camera.to_screen_y(foot.y) - tile_pixels / 2;
		int column = 0;
		const walk_behind_occluder* front =
			m_walk_behind_live ? occluder_in_front(view_x, view_y, row, column) : nullptr;
		const std::uint64_t key = front != nullptr ? pack_tile(front->object->tile_x, front->object->tile_y)
		                                           : no_walk_behind_object;
		if (key == m_walk_behind_journaled)
		{
			return;
		}
		m_walk_behind_journaled = key;
		journal_record(journal_channel::state_player, "walk_behind_changed", [&](journal_fields& fields)
		{
			fields.add("behind", front != nullptr).add("player_row", row).add("live", m_walk_behind_live);
			if (front != nullptr)
			{
				fields.add("anchor_x", front->object->tile_x)
					.add("anchor_y", front->object->tile_y)
					.add("gameobject", front->object->gameobject_id)
					.add("display", front->object->display_id)
					.add("column", column)
					.add("column_row", static_cast<double>(front->object->tile_y
					                                       + front->columns->front_dy[static_cast<std::size_t>(column)])
					                       + depth_tile_center_row);
			}
		});
	}

	std::string in_game_screen::walk_behind_probe(int logical_x, int logical_y) const
	{
		// the world-view pixel under the point, by the same mapping the click-to-move picker uses
		int view_x = logical_x;
		int view_y = logical_y;
		m_context.target.map_ui_to_world(view_x, view_y, view_x, view_y);
		view_x = static_cast<int>(std::lround(view_x * m_camera_zoom));
		view_y = static_cast<int>(std::lround(view_y * m_camera_zoom));
		const double player_row = entity_render_center(m_player, 0.0, tile_pixels).y / tile_pixels;
		const int view_tile_y = depth_view_tile_y();
		nlohmann::json walk = {{"available", m_context.target.walk_behind_available()},
		                       {"live", m_walk_behind_live},
		                       {"occluders", m_walk_behind_occluders.size()},
		                       {"pixel", {view_x, view_y}},
		                       {"player_row", player_row}};
		// THE GPU's answer: the occluder stamp read back at this pixel, decoded as the test shader decodes it
		color stamped = world_colors::no_tint;
		// only a stamp drawn this frame: an older one describes a view long gone, and the readback stalls the GPU for
		// ~20 ms in Debug on every probe (HB-0349)
		if (m_walk_behind_live && m_context.target.debug_read_occluder(view_x, view_y, stamped) && stamped.a > 0)
		{
			const double coverage = stamped.a / static_cast<double>(depth_channel_max);
			const double red = stamped.r / static_cast<double>(depth_channel_max);
			const double green = stamped.g / static_cast<double>(depth_channel_max);
			const double biased = red / coverage * depth_channel_max + green / coverage;
			const double stamped_row = biased + view_tile_y - depth_tile_bias;
			walk["stamp"] = {{"coverage", coverage},
			                 {"row", stamped_row},
			                 {"hides_player", coverage >= walk_behind_coverage_cut && stamped_row > player_row}};
		}
		else
		{
			walk["stamp"] = nullptr; // nothing large here, or no stamp this frame
		}
		// HB-0355: where the local player sorts - its draw key, and every large object drawn after it (whose art covers
		// it whole, untested)
		const auto player_item = std::ranges::find_if(m_draw_items, [this](const draw_item& item)
		                                              { return item.entity == &m_player; });
		if (player_item != m_draw_items.end())
		{
			const auto player_index = static_cast<std::size_t>(player_item - m_draw_items.begin());
			nlohmann::json covering = nlohmann::json::array();
			for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
			{
				if (occluder.item_index > player_index)
				{
					covering.push_back({occluder.object->tile_x, occluder.object->tile_y});
				}
			}
			walk["player_sort"] = {{"tile", {m_player.tile_x(), m_player.tile_y()}},
			                       {"key", {player_item->tile_y, player_item->tile_x}},
			                       {"index", player_index},
			                       {"large_drawn_after", covering}};
		}
		// The CPU's account of the same pixel: which large object's column, by art rect (not coverage).
		int column = 0;
		if (const walk_behind_occluder* front =
		        occluder_in_front(view_x, view_y, std::numeric_limits<double>::lowest(), column);
		    front != nullptr)
		{
			const int front_dy = front->columns->front_dy[static_cast<std::size_t>(column)];
			walk["column"] = {{"anchor", {front->object->tile_x, front->object->tile_y}},
			                  {"gameobject", front->object->gameobject_id},
			                  {"display", front->object->display_id},
			                  {"first_dx", front->columns->first_dx},
			                  {"index", column},
			                  {"front_dy", front_dy},
			                  {"row", static_cast<double>(front->object->tile_y + front_dy) + depth_tile_center_row}};
		}
		return walk.dump();
	}

	std::string in_game_screen::bubble_probe() const
	{
		nlohmann::json bubble = {{"available", m_context.target.bubble_available()},
		                         {"active", m_bubble_amount > 0.0f},
		                         {"hidden", m_bubble_hidden},
		                         {"weight", m_bubble_weight},
		                         {"strength", bubble_strength},
		                         {"amount", m_bubble_amount},
		                         {"margin", bubble_margin_pixels},
		                         {"feather", bubble_feather_pixels},
		                         {"edge", bubble_edge_pixels},
		                         {"samples", m_bubble_samples},
		                         {"covered", m_bubble_covered},
		                         {"faded", m_bubble_faded},
		                         {"revealed", m_bubble_revealed},
		                         {"mask_tiles", m_bubble_mask_tiles},
		                         {"mask_size", {m_bubble_mask_w, m_bubble_mask_h}},
		                         {"mask_build_micros", m_bubble_mask_build_micros},
		                         {"mask_upload_micros", m_bubble_mask_upload_micros}};
		// view pixels: the eased drawn box, the ellipse centred on it (the core's semi-axes, where the whole fade ends,
		// where the feather ends), the grown bounds, and the body box occlusion sampled
		bubble["box"] = {m_bubble_box_drawn.x, m_bubble_box_drawn.y, m_bubble_box_drawn.x + m_bubble_box_drawn.width,
		                 m_bubble_box_drawn.y + m_bubble_box_drawn.height};
		bubble["centre"] = {m_bubble_shape.centre_x, m_bubble_shape.centre_y};
		bubble["core"] = {m_bubble_shape.core_x, m_bubble_shape.core_y};
		bubble["whole"] = {m_bubble_shape.core_x + bubble_margin_pixels, m_bubble_shape.core_y + bubble_margin_pixels};
		bubble["outer"] = {m_bubble_shape.core_x + bubble_edge_pixels, m_bubble_shape.core_y + bubble_edge_pixels};
		bubble["grown"] = {m_bubble_grown.x, m_bubble_grown.y, m_bubble_grown.x + m_bubble_grown.width,
		                   m_bubble_grown.y + m_bubble_grown.height};
		bubble["body"] = {m_bubble_body.x, m_bubble_body.y, m_bubble_body.x + m_bubble_body.width,
		                  m_bubble_body.y + m_bubble_body.height};
		return bubble.dump();
	}

	void in_game_screen::journal_bubble()
	{
		const bubble_journal_key key{m_bubble_amount > 0.0f, m_bubble_hidden, m_bubble_faded};
		if (key == m_bubble_journaled)
		{
			return;
		}
		m_bubble_journaled = key;
		journal_record(journal_channel::render_bubble, "bubble_changed", [&](journal_fields& fields)
		{
			fields.add("active", key.active)
				.add("hidden", key.hidden)
				.add("faded", key.faded)
				.add("weight", m_bubble_weight)
				.add("amount", static_cast<double>(m_bubble_amount))
				.add("covered", m_bubble_covered)
				.add("samples", m_bubble_samples)
				.add("revealed", m_bubble_revealed)
				.add("centre_x", static_cast<double>(m_bubble_shape.centre_x))
				.add("centre_y", static_cast<double>(m_bubble_shape.centre_y))
				.add("core_x", static_cast<double>(m_bubble_shape.core_x))
				.add("core_y", static_cast<double>(m_bubble_shape.core_y));
		});
	}

	void in_game_screen::adopt_object_shadow_edits()
	{
		const std::uint64_t revision = object_shadows::revision();
		if (revision == m_object_shadows_revision)
		{
			return;
		}
		m_object_shadows_revision = revision;
		// the reaches were measured from the old knobs; the bands under the old knobs are never asked for again
		m_object_art_extents.clear();
		m_context.object_shadows.drop_bakes();
		m_context.dynamic_shadows.drop_bakes();
	}

	void in_game_screen::agent_pivots_reloaded()
	{
		// the archive's pivots are back; the Object Editor's overrides (HB-0802) go over them again, then everything
		// measured from the old pivots re-measures on sight
		apply_pivot_overrides();
	}
#endif
} // namespace hb::client
