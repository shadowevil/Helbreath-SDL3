#pragma once

#include "ground_ring.h"
#include "renderer.h"
#include "sprite.h"

#include "shared/net/protocol.h" // fishing_bobber_state
#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING: the bridge snapshot

#include <cstdint>
#include <memory>
#include <random>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	class asset_archives;

	// HB-0715: the bobbers on the water - the local player's own, driven by fishing_state, and other players', driven
	// by fishing_bobbers with their nibble dips faked here. Purely a view: the server alone decides every catch.
	// Ported from the 2026-10-21 browser sim (make_fishing_sim.py drawBobber), its numbers kept: a gentle float, a dip
	// per nibble, the full pull-under, and two ripple rings at the waterline. Drawn into the world layer after the
	// water pass and before the depth-sorted sprites, so it is lit like the ground and every sprite in front covers it.
	class fishing_bobber
	{
	public:
		// tiles.hba: the user's bobber at its one baked size (15x22 world px), its waterline at 72% of its height
		static constexpr std::string_view sprite_path = "sprites/fishing/bobber";

		// One attempt: a missing sprite logs once and only the ripples draw.
		void load(renderer& target, const asset_archives& archives);

		// --- the own line (fishing_state) ---
		void own_cast(float world_x, float world_y); // accepted: floating at the cast point
		void own_nibble();                           // a dip
		void own_pull(double window_seconds);        // under for the window
		void own_reel_in();                          // caught, lost or cancelled: gone
		[[nodiscard]] bool own_out() const { return m_own.live; }
		[[nodiscard]] bool own_under() const { return m_own.live && m_own.state == motion::under; }
		[[nodiscard]] float own_x() const { return m_own.x; }
		[[nodiscard]] float own_y() const { return m_own.y; }
		// the pull window's time left (s), 0 when not under
		[[nodiscard]] double own_window_left() const { return own_under() ? m_own.motion_left : 0.0; }
		// whether a world pixel is on the own bobber (the strike click)
		[[nodiscard]] bool own_hit(float world_x, float world_y) const;
		// the world pixel just above the own bobber's art: where its hint label sits
		[[nodiscard]] float own_top_y() const;

		// --- other players' bobbers (fishing_bobbers) ---
		// true when this row is a NEW cast (a bobber that just landed): the caller's splash cue
		[[nodiscard]] bool set_viewer(std::uint32_t owner_id, float world_x, float world_y,
		                              hb::shared::net::fishing_bobber_state state);
		template <typename Keep>
		void keep_viewers_if(Keep keep)
		{
			std::erase_if(m_viewers, [&keep](const auto& entry) { return !keep(entry.first); });
		}
		[[nodiscard]] std::size_t viewer_count() const { return m_viewers.size(); }
#ifdef DEF_CLAUDE_TESTING
		// the bridge's view of another player's bobber (HB-0715): where it floats and whether it is drawn under
		struct viewer_snapshot
		{
			std::uint32_t owner_id = 0;
			float x = 0.0f;
			float y = 0.0f;
			bool under = false;
		};
		[[nodiscard]] std::vector<viewer_snapshot> viewer_snapshots() const;
#endif

		// Every bobber gone: a map change, a fresh entry.
		void clear();
		// Eases the depths and moves the rings on real frame time; fakes the viewers' dips.
		void update(double frame_seconds);
		// Draws every bobber reaching into `view_world`; origin_x/y is where world (0,0) lands.
		void draw(renderer& target, int origin_x, int origin_y, const rect& view_world);
		// The armed rod's aim: one ripple ring where the cast would land, tinted as it would be answered.
		void draw_spot(renderer& target, float world_x, float world_y, int origin_x, int origin_y, bool valid);

	private:
		// THE LOOK, from the sim (map px = world px; the sim drew at 2x only for detail)
		static constexpr float waterline_share = 0.72f; // the art's waterline row, a share of its height
		static constexpr float waterline_drop = 2.0f;   // the water's line sits this far below the cast point
		static constexpr float float_amplitude = 0.9f;  // the idle bob
		static constexpr double float_period_seconds = 1.4;
		static constexpr float nibble_depth = 2.5f;
		static constexpr float pull_depth = 9.0f;
		static constexpr double nibble_seconds = 0.28;
		static constexpr float pull_ease_rate = 18.0f; // per second, toward the wanted depth
		static constexpr float dip_ease_rate = 12.0f;
		// below the waterline the art shows only as a faint shape (user, 2026-10-22: "The example version we drew
		// looked amazing")
		static constexpr std::uint8_t submerged_alpha = 56; // 0.22 of 255
		static constexpr float hit_radius = 14.0f; // the sim's HIT_RADIUS around the cast point
		// viewers' faked nibbles: one every 0.5-1.4 s, as the server's own
		static constexpr double fake_gap_min_seconds = 0.5;
		static constexpr double fake_gap_max_seconds = 1.4;
		// the first faked dip waits as long as the server's first real bite: first_bite_min/max_seconds in
		// server/fishing_rules.h (10-12 s); keep in step
		static constexpr double first_fake_min_seconds = 10.0;
		static constexpr double first_fake_max_seconds = 12.0;
		// The ripples: two rings half a cycle apart, growing from 4 to 14 px (x1.8 on the pull), fading as they grow
		static constexpr int ring_count = 2;
		static constexpr float ring_start_radius = 4.0f;
		static constexpr float ring_growth = 10.0f;
		static constexpr float ring_pull_scale = 1.8f;
		static constexpr float ring_rate_floating = 0.7f; // cycles per second
		static constexpr float ring_rate_nibble = 2.0f;
		static constexpr float ring_rate_pull = 3.5f;
		static constexpr float ring_alpha_floating = 0.45f;
		static constexpr float ring_alpha_moving = 0.8f;
		static constexpr double ring_radius_step = 0.5; // one baked frame per half pixel of radius
		// a 1 px line: a thin rim, barely any glow
		static constexpr ground_ring_profile ring_profile{
			.glow_depth_share = 0.15,
			.rim_shoulder_inset = 0.6,
			.rim_shoulder_level = 0.35,
			.rim_peak_inset = 0.25,
			.rim_peak_level = 1.0,
			.rim_outer_reach = 0.6,
		};
		// The ring bake reports only past these (user, 2026-10-07: "report only when costly"), as the tap marker's.
		static constexpr double costly_bake_ms = 16.0;
		static constexpr std::size_t bytes_per_kibibyte = 1024;
		static constexpr std::size_t costly_bake_bytes = 256 * bytes_per_kibibyte;
		// the aim ring's radius: about a bobber's width, so it reads as "here", not as a ripple
		static constexpr double spot_radius = 8.0;
		// how far past the art a bobber still counts as in view (the pulled ring's reach)
		static constexpr int view_margin = 32;

		enum class motion : std::uint8_t
		{
			floating,
			nibble,
			under,
		};

		struct line
		{
			bool live = false;
			float x = 0.0f; // the cast point, world px
			float y = 0.0f;
			motion state = motion::floating;
			double motion_left = 0.0; // seconds left of a dip or of the pull window
			double clock = 0.0;       // the float's phase clock
			float depth = 0.0f;       // eased toward the motion's depth
			float ring_phase = 0.0f;
			double next_fake = 0.0;   // a viewer's: seconds to its next faked nibble
		};

		void start(line& target_line, float world_x, float world_y);
		void step(line& stepped, double seconds, bool fakes_nibbles);
		void draw_line(renderer& target, const line& drawn, int origin_x, int origin_y);
		void draw_rings(renderer& target, const line& drawn, int origin_x, int origin_y);
		// one baked ring of `radius` centred on a world-layer point, in `ink`
		void draw_ring(renderer& target, double radius, float centre_x, float centre_y, const color& ink);
		void bake_rings(renderer& target);
		[[nodiscard]] double fake_gap();
		[[nodiscard]] double first_fake_gap();

		std::unique_ptr<sprite> m_art;
		int m_art_width = 0;
		int m_art_height = 0;
		bool m_tried = false;
		ground_ring_frames m_rings; // empty until the first draw
		line m_own{};
		std::unordered_map<std::uint32_t, line> m_viewers;
		std::mt19937 m_random{std::random_device{}()};
	};
}
