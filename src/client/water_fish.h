#pragma once

#include "renderer.h"
#include "sprite.h"

#include "shared/game/tile_geometry.h" // tile_pixels
#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <string_view>
#include <vector>

namespace hb::client
{
	class asset_archives;
	class water_surface;

	// The ambient fish (HB-0721, plans/completed/water_and_fish.md sect. 1 and 3): purely cosmetic schools and loners under the
	// animated water, ported from the locked browser preview (template.tpl stepSchools / drawSchools). They live
	// out to the world's render distance, steer by the water bake's signed shore distance, and draw additively into
	// the fish layer the water pass adds under its surface, so they ripple with it and never cover a front object.
	class water_fish
	{
	public:
		// HB-0721: the five baked sizes, <prefix>/00 (smallest) .. /04, in tiles.hba. One place, so a move is one line.
		static constexpr std::string_view sheet_prefix = "sprites/ambient/fish";

		// Where fish may live this frame, in world px: the render distance's circle and the view.
		struct living_area
		{
			float centre_x = 0.0f;
			float centre_y = 0.0f;
			float radius = 0.0f;
			rect view{}; // world px
		};

		// One attempt: a missing sheet logs once and no fish ever appear.
		void load(renderer& target, const asset_archives& archives);
		// Every group gone: a map change, or the fish (or the water) turned off.
		void clear();
		[[nodiscard]] bool has_fish() const { return m_live_groups > 0; }
		// whether any size's sheet loaded: without one, nothing steps and the layer is never opened
		[[nodiscard]] bool ready() const { return m_any_size; }
		// a cheap test before the fish layer is opened: does any fish reach into the view (world px)?
		[[nodiscard]] bool any_in_view(const rect& view_world) const;

		// Spawns, steers and drops groups: fixed steps of step_seconds, the frame's remainder kept for the draw.
		void update(const water_surface& water, const living_area& area, double frame_seconds);
		// Draws every fish in the view into the open fish layer (renderer::begin_water_fish), between the last two
		// steps. `origin` is where world (0,0) lands. True when anything drew.
		[[nodiscard]] bool draw(renderer& target, int origin_x, int origin_y, const rect& view_world);

		// HB-0715, the cosmetic lure (plans/completed/fishing_profession.md sect. 1): the nearest visible fish within `radius`
		// of a bobber swims over and hovers at it. False when none is near (an unseen fish takes the bait instead).
		bool lure_to(float world_x, float world_y, float radius);
		// a nibble or the pull: the lured fish is still interested
		void lure_bite();
		// the line came in empty: the lured fish swims off
		void lure_release();
		// the catch: the lured fish is gone from the water
		void lure_caught();
		[[nodiscard]] bool lured() const { return m_hook.active; }

#ifdef DEF_CLAUDE_TESTING
		// One visible fish as the bridge's `entities` lists it (HB-0718): world px, the baked size 0..4, its fade.
		struct agent_fish
		{
			float x = 0.0f;
			float y = 0.0f;
			std::uint8_t size = 0;
			float glow = 0.0f;
		};
		[[nodiscard]] std::vector<agent_fish> agent_visible() const;
#endif

	private:
		static constexpr std::size_t size_count = 5;      // baked sizes: 7, 11, 15, 20, 27 px bodies
		static constexpr std::size_t max_members = 5;     // the group roll's top: 1 = a loner, 2-5 = a school
		// a safety cap only: the spacing sets the count (a 1920x1080 zoomed-out lake: 53 groups mean, simulated)
		static constexpr std::size_t max_groups = 64;
		static constexpr std::size_t directions = 8;      // N, NE, E, SE, S, SW, W, NW: the sheet's rows
		static constexpr std::size_t source_frames = 8;   // the sheet's columns

		struct point
		{
			float x = 0.0f;
			float y = 0.0f;
		};

		enum class group_kind : std::uint8_t
		{
			school,
			shore_loner, // follows the bank
			roam_loner,  // open water
		};

		enum class group_state : std::uint8_t
		{
			swimming,
			leaving, // at its deepest: fading out before it moves
		};

		struct member
		{
			float x = 0.0f;
			float y = 0.0f;
			float last_x = 0.0f; // the previous step's, for the draw's interpolation
			float last_y = 0.0f;
			float vx = 0.0f;
			float vy = 0.0f;
			float glow = 0.0f; // the draw alpha (0..1) at this step and the last
			float last_glow = 0.0f;
			float anim_ms = 0.0f;
			float pace = 0.0f;     // the swim loop's rate: speed over the species' speed, smoothed
			float facing_x = 0.0f; // the heading the row is chosen from: the velocity, smoothed
			float facing_y = 0.0f;
			float depth_offset = 0.0f;
			float stray_left = 0.0f; // seconds; > 0 = straying to (stray_x, stray_y)
			float stray_x = 0.0f;
			float stray_y = 0.0f;
			std::uint8_t direction = 0;
			std::uint8_t size = 0;
		};

		struct group
		{
			bool live = false;
			group_kind kind = group_kind::school;
			group_state state = group_state::swimming;
			std::uint8_t species = 0;
			std::uint8_t count = 0;
			float phase = 0.0f;    // depth cycle, kept in [0, 2 pi): 0.5 + 0.5 sin(phase), 1 = deepest
			float rate = 0.0f;     // its radians per second
			float presence = 0.0f; // 0..1: fades in after a spawn, out before a move
			float target_x = 0.0f;
			float target_y = 0.0f;
			float retarget = 0.0f; // seconds to a new goal
			float spawn_x = 0.0f;  // where it spawned: the spacing rule's point
			float spawn_y = 0.0f;
			float spacing = 0.0f;  // px it keeps every other group's spawn from its own
			float side = 1.0f;     // a shore loner's way along the bank
			std::array<member, max_members> members{};
		};

		// the lured fish: which member, the bobber it hovers at, and how long its interest lasts without a bite
		struct hook
		{
			bool active = false;
			std::size_t group = 0;
			std::uint8_t member = 0;
			float x = 0.0f;
			float y = 0.0f;
			float interest_left = 0.0f;
		};
		// a lured fish with no bite for this long loses interest and leaves (the sim's 7 s)
		static constexpr float lure_interest_seconds = 7.0f;
		// a released fish swims off to a far goal for this long before it rejoins
		static constexpr float lure_leave_seconds = 4.0f;
		static constexpr float lure_leave_px = 3.0f * static_cast<float>(hb::shared::game::tile_pixels); // past the lure reach
		// the hook holds the fish's stray for longer than any wait: refreshed every step while hooked
		static constexpr float lure_hold_seconds = 1.0f;

		[[nodiscard]] bool is_hooked(const group& g, std::uint8_t member_index) const;

		struct spot
		{
			float x = 0.0f;
			float y = 0.0f;
			float spacing = 0.0f;
			bool found = false;
		};

		// every step reads the area from m_area, set once per update
		void step(const water_surface& water, float dt);
		// the swim frame clock, on real frame time
		void advance_swim(float seconds);
		// picks the member's row from its smoothed facing; at_once skips the hold (a spawn)
		static void face(member& m, bool at_once = false);
		void step_group(const water_surface& water, group& g, float dt);
		void try_spawn(const water_surface& water);
		// a spawn point by the spacing rule, out of the view when one is there; `self` is skipped (a move)
		[[nodiscard]] spot find_spot(const water_surface& water, const group* self, bool allow_in_view);
		// a goal with open water around it (then the fallback depth); `fallback` if none
		void pick_goal(const water_surface& water, float& x, float& y, float fallback_x, float fallback_y);
		void place(const water_surface& water, group& g, const spot& at);
		void drop_far();
		[[nodiscard]] float uniform(float low, float high);
		[[nodiscard]] static point centroid(const group& g);

		std::array<std::unique_ptr<sprite>, size_count> m_sizes{};
		bool m_tried = false;
		bool m_any_size = false; // at least one sheet loaded
		std::array<group, max_groups> m_groups{};
		std::size_t m_live_groups = 0;
		living_area m_area{};      // this update's: the one source every step reads
		double m_carry_seconds = 0.0; // frame time not stepped yet
		int m_misses = 0;          // spawn tries failed in a row; the fill rests past the limit
		int m_rest_tile_x = 0;     // where the fill came to rest: it wakes when the view moves a tile
		int m_rest_tile_y = 0;
		bool m_reported = false;   // a costly update was logged: once per map
		hook m_hook{};             // HB-0715: the fish lured to the own bobber, if any
		std::mt19937 m_random{std::random_device{}()};
	};
}
