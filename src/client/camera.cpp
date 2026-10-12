#include "camera.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{
	world_point entity_render_center(const hb::shared::game::entity& subject, double extra_seconds,
	                                 int tile_pixels)
	{
		// A dash lunge slides from swing frame 2 (index 1) and lands as the down-strike frame 5 (index 4)
		// appears - the weapon comes down on the tile (the original's attack-move).
		constexpr double lunge_slide_start_frame = 1.0;
		constexpr double lunge_slide_arrive_frame = 4.0;
		const double tile_center = tile_pixels / 2.0;
		// only a live slide (its own clock, so it survives an action change) or a lunge draws between tiles
		if (!subject.is_sliding() && !subject.is_lunging())
		{
			return world_point{static_cast<double>(subject.tile_x()) * tile_pixels + tile_center,
			                   static_cast<double>(subject.tile_y()) * tile_pixels + tile_center};
		}
		double progress = subject.move_progress(extra_seconds);
		if (subject.is_lunging())
		{
			// paced off the swing's frames, easing out like the original's 26 -> 16 -> 0 px approach
			const double phase = subject.animation_phase();
			const double t = std::clamp((phase - lunge_slide_start_frame) /
			                                (lunge_slide_arrive_frame - lunge_slide_start_frame),
			                            0.0, 1.0);
			progress = 1.0 - (1.0 - t) * (1.0 - t);
		}
		// the origin is fractional, so consecutive steps read as one continuous glide
		const double from_x = subject.slide_from_x();
		const double from_y = subject.slide_from_y();
		const double to_x = static_cast<double>(subject.tile_x());
		const double to_y = static_cast<double>(subject.tile_y());
		const double render_tile_x = from_x + (to_x - from_x) * progress;
		const double render_tile_y = from_y + (to_y - from_y) * progress;
		return world_point{render_tile_x * tile_pixels + tile_center, render_tile_y * tile_pixels + tile_center};
	}

	camera::camera(int view_w, int view_h, int anchor_x, int anchor_y, int tile_pixels)
		: m_view_width(view_w), m_view_height(view_h), m_anchor_x(anchor_x), m_anchor_y(anchor_y),
		  m_tile_pixels(tile_pixels)
	{
	}

	void camera::set_viewport(int view_w, int view_h, int anchor_x, int anchor_y)
	{
		m_view_width = view_w;
		m_view_height = view_h;
		m_anchor_x = anchor_x;
		m_anchor_y = anchor_y;
	}

	void camera::follow(const hb::shared::game::entity& target)
	{
		m_target = &target;
	}

	void camera::begin_slide()
	{
		if (m_target == nullptr || !m_has_center)
		{
			return;
		}
		const world_point desired = desired_center(0.0);
		const double dx = desired.x - m_center_x;
		const double dy = desired.y - m_center_y;
		const double snap_threshold = snap_threshold_tiles * m_tile_pixels;
		if (dx * dx + dy * dy <= snap_threshold * snap_threshold)
		{
			return; // a step-sized hop needs no glide
		}
		const double distance_tiles = std::sqrt(dx * dx + dy * dy) / m_tile_pixels;
		m_slide_from_x = m_center_x;
		m_slide_from_y = m_center_y;
		m_slide_total_seconds = std::min(slide_max_seconds, slide_base_seconds + slide_seconds_per_tile * distance_tiles);
		m_slide_elapsed_seconds = 0.0;
	}

	double camera::slide_progress() const
	{
		return is_sliding() ? std::min(1.0, m_slide_elapsed_seconds / m_slide_total_seconds) : 0.0;
	}

	void camera::set_free_position(double world_x, double world_y)
	{
		m_slide_total_seconds = 0.0; // the glide belongs to following
		m_target = nullptr;
		m_free_x = world_x;
		m_free_y = world_y;
	}

	void camera::pan_free(double dx, double dy)
	{
		if (m_target != nullptr)
		{
			return; // panning only applies to the free-cam
		}
		m_free_x += dx;
		m_free_y += dy;
	}

	world_point camera::desired_center(double extra_seconds) const
	{
		if (m_target != nullptr)
		{
			return entity_render_center(*m_target, extra_seconds, m_tile_pixels);
		}
		return world_point{m_free_x, m_free_y};
	}

	void camera::update(double extra_seconds, double frame_seconds)
	{
		const world_point desired = desired_center(extra_seconds);
		if (m_target != nullptr)
		{
			m_has_center = true;
			if (is_sliding())
			{
				// a teleport's glide: ease-out from the view left behind toward the live target (it may keep moving)
				m_slide_elapsed_seconds += frame_seconds;
				const double progress = slide_progress();
				const double inverse = 1.0 - progress;
				const double left_behind = inverse * inverse * inverse; // cubic ease-out: fast start, soft landing
				m_center_x = desired.x + (m_slide_from_x - desired.x) * left_behind;
				m_center_y = desired.y + (m_slide_from_y - desired.y) * left_behind;
				if (progress >= 1.0)
				{
					m_slide_total_seconds = 0.0;
					m_slide_elapsed_seconds = 0.0;
				}
				return;
			}
			// hard-locked: the player stays dead-centre and only the world slides beneath (the 1999 feel)
			m_center_x = desired.x;
			m_center_y = desired.y;
			return;
		}

		// free-cam (detached): ease toward the free position so panning glides rather than snapping.
		if (!m_has_center)
		{
			m_center_x = desired.x;
			m_center_y = desired.y;
			m_has_center = true;
			return;
		}
		const double dx = desired.x - m_center_x;
		const double dy = desired.y - m_center_y;
		const double snap_threshold = snap_threshold_tiles * m_tile_pixels;
		if (dx * dx + dy * dy > snap_threshold * snap_threshold)
		{
			// teleport-sized: snap rather than drag across the map
			m_center_x = desired.x;
			m_center_y = desired.y;
			return;
		}
		// exponential smoothing toward the target, framerate-independent via the real frame time
		const double blend = 1.0 - std::exp(-follow_responsiveness * frame_seconds);
		m_center_x += dx * blend;
		m_center_y += dy * blend;
	}

	void camera::set_center(double world_x, double world_y)
	{
		m_center_x = world_x;
		m_center_y = world_y;
		m_has_center = true;
	}

	int camera::origin_x() const
	{
		// floored, not rounded, so subpixel_x() stays one-signed in [0,1)
		return m_anchor_x - static_cast<int>(std::floor(m_center_x));
	}

	int camera::origin_y() const
	{
		return m_anchor_y - static_cast<int>(std::floor(m_center_y));
	}

	double camera::subpixel_x() const
	{
		return m_center_x - std::floor(m_center_x); // [0,1): the fraction origin_x() floored away
	}

	double camera::subpixel_y() const
	{
		return m_center_y - std::floor(m_center_y);
	}

	int camera::to_screen_x(double world_x) const
	{
		return origin_x() + static_cast<int>(std::lround(world_x));
	}

	int camera::to_screen_y(double world_y) const
	{
		return origin_y() + static_cast<int>(std::lround(world_y));
	}

	double camera::to_world_x(int screen_x) const
	{
		return static_cast<double>(screen_x - origin_x());
	}

	double camera::to_world_y(int screen_y) const
	{
		return static_cast<double>(screen_y - origin_y());
	}

} // namespace hb::client
