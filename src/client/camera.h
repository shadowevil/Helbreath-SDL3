#pragma once

#include "shared/game/entity.h"

namespace hb::client
{

	// A point in continuous world pixels (sub-tile precision).
	struct world_point
	{
		double x;
		double y;
	};

	// Continuous render position of an entity in world pixels (its tile center): lerps from the slide
	// origin to the destination tile by the action clock. extra_seconds samples a little past the last
	// sim step (interpolation_alpha * step) so motion is smooth between sim ticks. Shared by the camera
	// (to follow a target) and the screen (to place each entity), so they can never disagree.
	[[nodiscard]] world_point entity_render_center(const hb::shared::game::entity& subject,
	                                               double extra_seconds, int tile_pixels);

	// The single client-side viewer. It owns the world<->screen transform: a continuous CENTER position
	// in WORLD PIXELS mapped onto a fixed ANCHOR pixel of the view. This centralizes the origin math the
	// tile draw / grid previously inlined, so every world draw (ground, entities, debug overlays) shares
	// one transform and can never disagree.
	//
	// Follow model: the camera tracks a follow target - normally the local player, but it can attach to
	// ANY entity or detach to a free world position (free-cam / future admin observer). While following an
	// entity it HARD-LOCKS to it (the player stays dead-center, the authentic 1999 feel; the world's
	// sub-tile slide is the only motion). The free-cam instead EASES toward its panned position so it
	// glides, with a snap guard for teleport-sized jumps so it never drags across the whole map.
	//
	// Sub-tile precision: the center is a double so the view scrolls smoothly. Tile draws use origin_x/y()
	// - a single integer shift - so adjacent tiles stay seamless; entities draw through to_screen().
	class camera
	{
	public:
		// anchor_x/y: the view pixel the center maps onto (the player's foot anchor, not the geometric
		// center, matching the 1999 layout). view_w/h: render target size. tile_pixels: world tile size.
		camera(int view_w, int view_h, int anchor_x, int anchor_y, int tile_pixels);

		// --- follow target ---
		// Track an entity: update() keeps it on the anchor (eased, snapping on teleport-sized jumps).
		void follow(const hb::shared::game::entity& target);
		// Detach and hold a fixed world position (free-cam / observer); update() eases to / holds it.
		void set_free_position(double world_x, double world_y);
		[[nodiscard]] bool is_following() const { return m_target != nullptr; }
		// Nudge the free position (free-cam pan); ignored while following an entity.
		void pan_free(double dx, double dy);

		// Advance the eased follow. extra_seconds = interpolation_alpha * sim step (sub-frame smoothing of
		// the followed entity); frame_seconds = real time since the last update() (the ease rate basis).
		void update(double extra_seconds, double frame_seconds);

		// --- transform ---
		// Place the view center directly (tests / one-off control); also seeds the eased follow.
		void set_center(double world_x, double world_y);
		[[nodiscard]] double center_x() const { return m_center_x; }
		[[nodiscard]] double center_y() const { return m_center_y; }

		// Screen pixel of world-pixel (0,0): the single integer shift every tile blit adds its whole-tile
		// offset to, so the ground draws seamlessly however the center is sub-tile placed. FLOORED (not
		// rounded) so the discarded remainder is one-signed in [0,1) - see subpixel_x/y().
		[[nodiscard]] int origin_x() const;
		[[nodiscard]] int origin_y() const;

		// The sub-pixel remainder origin_x/y() floored away, in [0,1). The world layer is drawn on the
		// integer origin (crisp) and then composited shifted by this fraction, so scrolling is smooth
		// between whole pixels at ANY refresh rate (not paced to one). Exactly 0 at a standstill, because a
		// followed, non-moving entity's center sits on an integer tile center - so the still frame stays
		// pixel-perfect with no special-casing.
		[[nodiscard]] double subpixel_x() const;
		[[nodiscard]] double subpixel_y() const;

		// Continuous world pixel -> rounded screen pixel (for entities and other sub-pixel sprites).
		[[nodiscard]] int to_screen_x(double world_x) const;
		[[nodiscard]] int to_screen_y(double world_y) const;

		// Screen pixel -> world pixel (for click-to-move tile picking).
		[[nodiscard]] double to_world_x(int screen_x) const;
		[[nodiscard]] double to_world_y(int screen_y) const;

		// Resize the viewport and re-seat the anchor (the camera-zoom toggle). The world target becomes
		// view_w x view_h and the player foot anchor moves to (anchor_x, anchor_y). The transform stays
		// strictly 1:1 (world px == target px), so tiles always render at their native size; only the
		// world-view size - and thus the composite's magnify-to-window - differs between zoom levels.
		void set_viewport(int view_w, int view_h, int anchor_x, int anchor_y);

		[[nodiscard]] int view_width() const { return m_view_width; }
		[[nodiscard]] int view_height() const { return m_view_height; }

	private:
		[[nodiscard]] world_point desired_center(double extra_seconds) const;

		int m_view_width;
		int m_view_height;
		int m_anchor_x;
		int m_anchor_y;
		int m_tile_pixels;
		double m_center_x = 0.0;
		double m_center_y = 0.0;
		bool m_has_center = false; // first update() snaps to the target instead of easing from (0,0)
		const hb::shared::game::entity* m_target = nullptr; // null = free position (m_free_x/y)
		double m_free_x = 0.0;
		double m_free_y = 0.0;
	};

} // namespace hb::client
