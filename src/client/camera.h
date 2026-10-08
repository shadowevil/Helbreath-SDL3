#pragma once

#include "shared/game/entity.h"

namespace hb::client
{

	// A point in continuous world pixels (sub-tile precision).
	struct world_point
	{
		double x = 0.0;
		double y = 0.0;
	};

	// An entity's continuous render position (its tile centre) in world px, lerped along its slide.
	// extra_seconds samples a little past the last sim step. Shared by the camera and the screen so they agree.
	[[nodiscard]] world_point entity_render_center(const hb::shared::game::entity& subject,
	                                               double extra_seconds, int tile_pixels);

	// The one world<->screen transform: a world-pixel CENTRE on a fixed ANCHOR pixel. Following an entity
	// hard-locks to it (the 1999 feel); the free-cam eases, snapping on teleport-sized jumps.
	class camera
	{
	public:
		// anchor_x/y: the view pixel the centre maps onto (the player's foot anchor, as in 1999).
		camera(int view_w, int view_h, int anchor_x, int anchor_y, int tile_pixels);

		// --- follow target ---
		// Track an entity: update() keeps it on the anchor.
		void follow(const hb::shared::game::entity& target);
		// Detach and hold a fixed world position (free-cam / observer); update() eases to / holds it.
		void set_free_position(double world_x, double world_y);
		[[nodiscard]] bool is_following() const { return m_target != nullptr; }
		// A same-map teleport: instead of snapping, glide (eased) from the view as it stands to the live target. Only
		// while following; a jump too short to snap is left alone. The duration scales with the distance, capped.
		void begin_slide();
		// Drop a glide at once, snapping back to the hard lock (a cross-map warp, a revive).
		void end_slide()
		{
			m_slide_total_seconds = 0.0;
			m_slide_elapsed_seconds = 0.0;
		}
		[[nodiscard]] bool is_sliding() const { return m_slide_total_seconds > 0.0; }
		// How far through the glide the clock is, 0..1 (0 when none runs), and how long the glide was set to take.
		[[nodiscard]] double slide_progress() const;
		[[nodiscard]] double slide_total_seconds() const { return m_slide_total_seconds; }
		// Nudge the free position (free-cam pan); ignored while following an entity.
		void pan_free(double dx, double dy);

		// extra_seconds = interpolation_alpha * sim step; frame_seconds = real time since the last update().
		void update(double extra_seconds, double frame_seconds);

		// --- transform ---
		// Place the view centre directly (tests / one-off control); also seeds the eased follow.
		void set_center(double world_x, double world_y);
		[[nodiscard]] double center_x() const { return m_center_x; }
		[[nodiscard]] double center_y() const { return m_center_y; }

		// Screen pixel of world-pixel (0,0), FLOORED so the remainder is one-signed (see subpixel_x/y()).
		[[nodiscard]] int origin_x() const;
		[[nodiscard]] int origin_y() const;

		// The [0,1) remainder origin_x/y() floored away; the world layer composites shifted by it for smooth
		// scrolling. Exactly 0 at a standstill, so a still frame stays pixel-perfect.
		[[nodiscard]] double subpixel_x() const;
		[[nodiscard]] double subpixel_y() const;

		// Continuous world pixel -> rounded screen pixel (for entities and other sub-pixel sprites).
		[[nodiscard]] int to_screen_x(double world_x) const;
		[[nodiscard]] int to_screen_y(double world_y) const;

		// Screen pixel -> world pixel (for click-to-move tile picking).
		[[nodiscard]] double to_world_x(int screen_x) const;
		[[nodiscard]] double to_world_y(int screen_y) const;

		// Resize the viewport and re-seat the anchor (the camera-zoom toggle). The transform stays 1:1.
		void set_viewport(int view_w, int view_h, int anchor_x, int anchor_y);

		[[nodiscard]] int view_width() const { return m_view_width; }
		[[nodiscard]] int view_height() const { return m_view_height; }

	private:
		// Exponential smoothing rate of the free-cam ease, per second: tight, yet pans still glide.
		static constexpr double follow_responsiveness = 25.0;
		// A jump farther than this (warp / teleport / snap-back) is snapped to; bigger than any walk/run step.
		static constexpr double snap_threshold_tiles = 1.5;

		// The teleport glide: a deliberate-but-quick base, a little more per tile crossed, never past the cap.
		static constexpr double slide_base_seconds = 0.35;
		static constexpr double slide_seconds_per_tile = 0.01;
		static constexpr double slide_max_seconds = 0.6;

		[[nodiscard]] world_point desired_center(double extra_seconds) const;

		// The viewport.
		int m_view_width = 0;
		int m_view_height = 0;
		int m_anchor_x = 0;
		int m_anchor_y = 0;
		int m_tile_pixels = 0;

		// The centre and what it follows.
		double m_center_x = 0.0;
		double m_center_y = 0.0;
		bool m_has_center = false; // first update() snaps to the target instead of easing from (0,0)
		const hb::shared::game::entity* m_target = nullptr; // null = free position (m_free_x/y)
		double m_free_x = 0.0;
		double m_free_y = 0.0;

		// The teleport glide: the view it left, how long it takes (0 = none running) and how far it has run.
		double m_slide_from_x = 0.0;
		double m_slide_from_y = 0.0;
		double m_slide_total_seconds = 0.0;
		double m_slide_elapsed_seconds = 0.0;
	};

} // namespace hb::client
