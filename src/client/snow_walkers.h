#pragma once

#include "entity_renderer.h" // leg_layer
#include "renderer.h"
#include "snow_marks.h"

#include "shared/game/entity.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	class snow_field;
	struct snow_look;

	// HB-0905: every walker's marks in the snow (snow.md sect. 5, a port of the snow painter's app.js moveBody, legShape,
	// footfall, trail, trailPoint and sinkOf, approved 2026-12-08). Each frame every body that casts a shadow (players,
	// NPCs and creatures, the grass presses' set) is handed in with the art layers of its pose: in light snow a footprint
	// on each footfall frame, in deep snow its leg band pressed along the path it walked, a turn's bend pressed through
	// the corner; and how far it sinks, which the body draw clips its feet by.
	class snow_walkers
	{
	public:
		// app.js: the sprites reach a few px below the feet line (the toes and the pivot slack)
		static constexpr int sprite_bottom_px = 6;
		// snow_layer.js FOOTPRINT_THIN_BELOW: under this Snow intensity every second footprint only
		static constexpr double footprint_thin_below = 0.5;

		// Starts a frame: `now` in seconds on the snow's own clock; `on` false (no snow, the flat tier) leaves no mark
		// and sinks nobody. `night` picks the fringe's colour.
		void begin_frame(snow_field& field, const snow_look& look, double now, bool on, bool thin_prints, bool night);
		// One body this frame, keyed by its object id, its feet at world px (x, y), `layers` its pose's art.
		void walk(std::uint32_t id, const hb::shared::game::entity& subject, bool creature, double x, double y,
		          std::span<const leg_layer> layers);
		// Ends the frame: a walker not seen this frame is forgotten (its marks refill on their own).
		void end_frame();
		// A map change: nothing carries over.
		void clear();

		// How many px of a body's feet the snow covers this frame (0: none), and the fringe's half width.
		[[nodiscard]] int sink_of(std::uint32_t id, int& fringe_half) const;
		// The soft lip of snow where a sunk body meets the snow, centred on (x, y) in world-layer px.
		void draw_fringe(renderer& target, int x, int y, int fringe_half);

	private:
		// ---- app.js constants ----
		static constexpr double foot_max_half_px = 3.0;   // FOOT_MAX_HALF_PX: a print's half width, from the contact
		static constexpr double foot_length_per_half = 1.7; // FOOT_LEN_PER_HALF
		static constexpr double stamp_step_px = 1.5;      // STAMP_STEP_PX: the leg shape is pressed every 1.5 px
		static constexpr double deep_print_share = 1.8;   // DEEP_PRINT_SHARE: prints show in a trail under 1.8 x threshold
		static constexpr double turn_radius_px = 22.0;    // TURN_RADIUS_PX: a bend starts up to 22 px before the corner
		static constexpr double reversal_dot = -0.5;      // REVERSAL_DOT: a turn sharper than 120 deg is not rounded
		static constexpr double straight_tolerance = 1e-6; // a dot this close to 1 is a straight line, not a bend
		static constexpr double straight_dot = 1.0 - straight_tolerance;
		static constexpr double bend_span_radii = 2.0;    // a bend runs from one radius before the corner to one after
		static constexpr double bezier_middle_weight = 2.0; // the quadratic Bezier's 2 u t on its control point
		static constexpr int thin_print_every = 2;        // thin prints: every second footfall leaves one
		static constexpr double leg_share = 0.3;          // LEG_SHARE: the bottom 30 % of the sprite above its feet
		static constexpr int min_leg_band_px = 3;         // MIN_LEG_BAND_PX
		static constexpr double ground_squash = 0.5;      // GROUND_SQUASH: a leg row lands at half its screen height
		static constexpr std::uint8_t leg_alpha = 128;    // LEG_ALPHA: an opaque leg px
		static constexpr int press_soft_px = 2;           // ceil(PRESS_SOFT_PX 1.5)
		static constexpr int ridge_reach_px = 4;          // RIDGE_REACH_PX
		static constexpr double ridge_gain = 1.4;         // app.js RIDGE_GAIN
		static constexpr double ridge_press_share = 0.6;  // the ridge is the wide blur less 60 % of the press
		static constexpr double press_gain = 2.0;         // the press is the eased double of its blur
		static constexpr int shape_pad_px = 6;            // SHAPE_PAD
		static constexpr int contact_rows = 2;            // CONTACT_ROWS: the feet are the band's bottom 2 rows
		static constexpr double player_leg_band_px = 16.0; // PLAYER_LEG_BAND_PX: a player's band, the sink's scale
		static constexpr int default_fringe_half_px = 7;  // a body with no measured shape
		static constexpr int min_fringe_half_px = 2;
		static constexpr int fringe_height_px = 3;        // FRINGE_H
		static constexpr int max_fringe_half_px = 48;     // fringe art is made up to this half width
		static constexpr int fringe_samples = 4;          // the fringe's edge, 4 x 4 samples a px
		static constexpr double fringe_alpha = 0.9;
		// the contact shade: a soft shadow where the body meets the snow, darkest at the sink line, so the legs read
		// as going INTO the snow rather than cut off (user, 2026-12-08: "a slight shadow fading upward")
		static constexpr double contact_shade_alpha = 0.7; // at the line (0.3 blended did not read, 2026-12-08)
		static constexpr int contact_shade_rise_px = 8;    // fades out this far up the body
		static constexpr int contact_shade_fall_px = 3;    // and this far down into the snow
		static constexpr int contact_shade_margin_px = 2;  // reaches past the lip's ends
		// footfalls (app.js): a player's walk and run frames 0 and 4; a creature's first and middle frames
		static constexpr std::size_t player_footfall_a = 0;
		static constexpr std::size_t player_footfall_b = 4;
		static constexpr int creature_footfall_divisor = 2;
		// a walker further than this from where it was last frame warped, snapped back or was first seen: no furrow
		static constexpr double jump_px = 48.0;
		// a step that starts within this of the last one's end continues the walk, so its turn is rounded
		static constexpr double turn_continuity_seconds = 0.25;
		static constexpr std::size_t shape_cache_limit = 4096;
		static constexpr int tile_px = 32;
		static constexpr double tile_centre_px = 16.0;

		struct walker
		{
			double trail_x = 0.0; // where its feet were last frame
			double trail_y = 0.0;
			bool placed = false;
			std::size_t last_step = 0;
			bool stepped = false;
			int prints = 0;
			// the step under way: its start (world px) and end tile
			double segment_from_x = 0.0;
			double segment_from_y = 0.0;
			int segment_to_x = 0;
			int segment_to_y = 0;
			bool in_segment = false;
			double direction_x = 0.0; // the last step's unit direction
			double direction_y = 0.0;
			double segment_length = 0.0;
			bool has_direction = false;
			double moved_at = -1.0; // the last time it was seen moving
			int sink = 0;
			int fringe_half = 0;
			bool seen = false;
		};

		struct layers_hash
		{
			[[nodiscard]] std::size_t operator()(const std::vector<leg_layer>& layers) const;
		};

		// the leg shape of a pose, built the first time it is asked for; nullptr for a pose with no opaque px
		[[nodiscard]] const snow_leg_shape* shape_of(std::span<const leg_layer> layers);
		[[nodiscard]] static snow_leg_shape build_shape(std::span<const leg_layer> layers);
		// the snow here in depth units (0..1 of depth_px), from the field's held chunks
		[[nodiscard]] double units_at(double x, double y) const;
		void track_segment(walker& state, const hb::shared::game::entity& subject, const snow_leg_shape* shape);
		void press_bend(double corner_x, double corner_y, double d1_x, double d1_y, double d2_x, double d2_y,
		                double radius, const snow_leg_shape& shape);
		void footfall(walker& state, const hb::shared::game::entity& subject, double x, double y,
		              const snow_leg_shape& shape);
		void press_path(double from_x, double from_y, double to_x, double to_y, const snow_leg_shape& shape);
		[[nodiscard]] const texture* fringe_art(renderer& target, int fringe_half);
		[[nodiscard]] const texture* shade_art(renderer& target, int fringe_half);
		[[nodiscard]] static std::unique_ptr<texture> make_art(renderer& target, const std::vector<std::uint8_t>& pixels,
		                                                      int w, int h);

		snow_field* m_field = nullptr;
		const snow_look* m_look = nullptr;
		double m_now = 0.0;
		bool m_on = false;
		bool m_thin_prints = false;
		color m_fringe_tint{};
		color m_shade_tint{};
		std::unordered_map<std::uint32_t, walker> m_walkers;
		std::unordered_map<std::vector<leg_layer>, std::unique_ptr<snow_leg_shape>, layers_hash> m_shapes;
		std::uint64_t m_contact_generation = 0; // the casters' shapes the cache was built from
		std::vector<leg_layer> m_key; // shape_of's lookup key, kept so a lookup allocates nothing
		std::unordered_map<int, std::unique_ptr<texture>> m_fringes; // per half width; nullptr = made and failed
		std::unordered_map<int, std::unique_ptr<texture>> m_shades;  // the contact shade, the same way
	};
}
