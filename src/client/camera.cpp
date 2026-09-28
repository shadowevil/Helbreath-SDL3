#include "camera.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{
	namespace
	{

		// A dash lunge slides between two animation FRAMES of the attack swing, then holds at the destination for
		// the strike. It begins at frame 2 (index 1) and completes exactly as the down-strike frame (5, index 4)
		// appears, so the player lands on the tile the instant the weapon comes down (the original's attack-move).
		constexpr double lunge_slide_start_frame = 1.0;
		constexpr double lunge_slide_arrive_frame = 4.0;

		// How fast the eased follow closes the gap to the target, per second (exponential smoothing rate).
		// Tuned tight so the player stays within a couple of pixels of the anchor while walking, yet target
		// switches and free-cam pans still glide rather than teleport.
		constexpr double follow_responsiveness = 25.0;

		// A target that jumps farther than this (a warp / teleport / reject snap-back) is snapped to instead
		// of dragged across the map. One and a half tiles: bigger than any single walk/run step.
		constexpr double snap_threshold_tiles = 1.5;

	} // namespace

	world_point entity_render_center(const hb::shared::game::entity& subject, double extra_seconds,
	                                 int tile_pixels)
	{
		const double tile_center = tile_pixels / 2.0;
		// Only an entity with a render slide still in flight (or one mid dash-LUNGE, which is paced off the
		// swing's frames instead) is drawn between tiles; everything else sits exactly on its tile. The slide
		// is gated on its OWN clock rather than on the action, so it survives an action change: a step
		// interrupted by a flinch keeps gliding into its destination while the hit animation snaps. A slide
		// that has run out is already exactly on the tile, so a stop stays crisp.
		if (!subject.is_sliding() && !subject.is_lunging())
		{
			return world_point{static_cast<double>(subject.tile_x()) * tile_pixels + tile_center,
			                   static_cast<double>(subject.tile_y()) * tile_pixels + tile_center};
		}
		double progress = subject.move_progress(extra_seconds);
		if (subject.is_lunging())
		{
			// drive the slide off the swing's frame phase: slide from frame 2 to the down-strike frame, arriving
			// as the strike appears, then hold at the destination (easing out so it settles into the tile, like
			// the original's 26 -> 16 -> 0 px decelerating approach)
			const double phase = subject.animation_phase();
			const double t = std::clamp((phase - lunge_slide_start_frame) /
			                                (lunge_slide_arrive_frame - lunge_slide_start_frame),
			                            0.0, 1.0);
			progress = 1.0 - (1.0 - t) * (1.0 - t);
		}
		// the origin is FRACTIONAL: a slide that began while another was still on screen starts from that
		// sub-tile position, so consecutive steps read as one continuous glide instead of a pop per step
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
		// Only the viewport size and anchor change; the transform (origin/subpixel/to_screen/to_world)
		// derives purely from these plus the world-pixel center, so it stays 1:1 and untouched.
		m_view_width = view_w;
		m_view_height = view_h;
		m_anchor_x = anchor_x;
		m_anchor_y = anchor_y;
	}

	void camera::follow(const hb::shared::game::entity& target)
	{
		m_target = &target;
	}

	void camera::set_free_position(double world_x, double world_y)
	{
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
			// following an entity: hard-lock to it so the player stays dead-center (the authentic 1999
			// feel); the only motion is the sub-tile slide of the world beneath a fixed player.
			m_center_x = desired.x;
			m_center_y = desired.y;
			m_has_center = true;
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
			// teleport-sized jump: snap so the view does not drag across the map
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
		// the center world pixel lands on the anchor; world pixel 0 is that many pixels to its left. FLOOR
		// (not round) so the remainder subpixel_x() is one-signed in [0,1): the world draws on this integer
		// grid (crisp) and the whole layer is composited shifted by that remainder for smooth scrolling.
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
