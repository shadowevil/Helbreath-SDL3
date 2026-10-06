#pragma once

#include "angles.h" // two_pi - a root bolt's bearing
#include "bolt_geometry.h" // bolt_style, build_bolt_path, draw_bolt_path - the lightning this is made of
#include "camera.h"        // world_point
#include "renderer.h"      // color, renderer, texture

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <vector>

#ifdef DEF_CLAUDE_TESTING
#include <chrono>
#endif

namespace hb::client
{

	//=============================================================================
	// STATIC ELECTRICITY - stateless lightning webs (spells.md 4.47), in the Lightning spells' own geometry with
	// every length a fraction of one scale: over a body (its height) or along a critical strike's path (HB-0365).
	//=============================================================================

	// A hue pair for one arc: the thin bright core and the soft glow around it.
	struct static_palette
	{
		color core{255, 255, 255, 255};
		color glow{255, 255, 255, 255};
	};

	// ONE STATIC EFFECT'S AUTHORED LOOK - statuses.json's "static" block, and critical_static.json's "static" and
	// "specks" blocks (keys and ranges: tuning_json.cpp read_static_spec). `arcs` slots root where a static_roots
	// says and head outward; each strikes a new web every dwell.
	struct static_spec
	{
		// HOW MANY, AND HOW BIG. Every length is a fraction of the roots' scale (a body's height).
		int arcs = 5;
		double reach = 0.3;                 // an arc's length
		double reach_spread = 0.4;          // an arc is rolled between (1 - spread) and 1 of `reach`
		int splits = 3;                     // an arc's subdivision levels; each web tier below takes one fewer
		double wander = 0.3;                // sideways wander, as a fraction of the path's own length
		double roughness = 0.62;            // wander kept per finer level (0.5 smooth, higher = kinked)
		int branches = 2;                   // forks per arc
		int twigs = 1;                      // forks per branch - the web's second tier
		double branch_reach = 0.55;         // a fork's length against what its parent has left past the fork
		double branch_angle_radians = 0.87; // the widest a fork turns off its parent (authored in degrees)
		double branch_alpha = 0.75;         // each tier's brightness against the tier it grew from
		// WHERE THE ARCS ROOT OVER A BODY - an ellipse, as fractions of its height (unread along a segment).
		double root_center = 0.5; // the ellipse's centre, above the foot
		double root_width = 0.45; // its full width
		double root_height = 0.7; // its full height
		// HOW IT IS LIT.
		double core_width = 1.5; // px - thin: these are sparks, not strikes
		double glow_width = 5.0; // px
		static_palette primary{{255, 250, 205, 255}, {255, 200, 45, 255}}; // yellow
		static_palette accent{{215, 235, 255, 255}, {80, 150, 255, 255}};  // blue
		double accent_share = 0.2;    // the chance an arc burns in the accent pair instead
		color hot{255, 255, 255, 255};
		double hot_mix = 0.2;         // how far every segment is pushed toward `hot`
		std::uint8_t intensity = 235; // a freshly struck arc's peak brightness
		// THE CRACKLE.
		double flicker_seconds = 0.09;
		double flicker_spread = 0.35;
		double duty = 0.6;
		double skip_chance = 0.3;
		// 0 = a body's crackle: out of step, forever, each strike decaying across its dwell. N = a snap (HB-0365):
		// every arc strikes together from the effect's start, burns steady while lit, and its Nth strike holds until
		// the owner ends the effect
		int strikes = 0;
	};

	// Where the arcs root: over a body, heading outward from its centre, or scattered in a field around a segment,
	// each heading at the segment's `to` end (a critical strike's sparks, headed at the target).
	enum class static_root_shape
	{
		ellipse,
		segment
	};

	// A per-arc depth compare for a segment: each arc is cut by the sprites in front of its own root's row, so a
	// building standing in front of part of the path hides only that part. Rows are the depth stamp's (biased).
	struct static_depth
	{
		float row_from = 0.0f; // at the segment's `from` end
		float row_to = 0.0f;   // at its `to` end
		float softness = 0.0f; // tile rows the cut ramps over
	};

	// WHERE ONE STATIC EFFECT'S ARCS ROOT, in WORLD px, and the scale every fractional length multiplies.
	struct static_roots
	{
		static_root_shape shape = static_root_shape::ellipse;
		double scale = 0.0; // px: a body's height, or the strike's unit
		// ellipse: rooted uniformly over its area
		world_point centre{};
		double radius_x = 0.0;
		double radius_y = 0.0;
		// segment: a field of sparks along it, strayed sideways by up to `spread` px, crowded toward `to` by
		// `impact_bias`, each aimed at `to`; no spark or fork runs past `to` or behind `from`
		world_point from{};
		world_point to{};
		double spread = 0.0;
		double impact_bias = 0.0; // 0 = even along it; each 1 adds a power of t to the root density
		double taper = 0.0;       // the share of the segment before `to` over which `spread` narrows to 0
		// the field heading in as a conveyor: roots are seeded over `lead` (a share of the segment) behind `from` to
		// `to`, then every one slides `pull` (a share) toward `to`; one still behind `from` or past `to` is not drawn,
		// so the field stays evenly full while it moves into the target
		double lead = 0.0;
		double pull = 0.0;
		// a fade that SWEEPS from `from` to `to`: a spark behind the front is out, one a `sweep_width` ahead of it is
		// whole, so the last sparks to die are at `to` (the static absorbed into the target)
		bool sweeping = false;
		double sweep_front = 0.0; // 0..1 along the segment, past which sparks still burn
		double sweep_width = 0.0; // the share of the segment the dying edge is soft over
		// a front that GROWS the field from `from` to `to`: a spark ahead of it is not lit yet, one a `grow_width`
		// behind it is whole, so the static reaches the target as the front does
		bool growing = false;
		double grow_front = 0.0; // 0..1 along the segment, up to which sparks are lit
		double grow_width = 0.0; // the share of the segment the leading edge is soft over
		const static_depth* depth = nullptr; // null = the caller brackets the whole draw (or draws untested)

		// The body crackle's ellipse, from the record's root_* keys: exactly the placement the body always had.
		[[nodiscard]] static static_roots over_body(const static_spec& spec, world_point foot, double body_height);
		// A field along `from` -> `to`; the caller sets spread, impact_bias, taper, lead and pull.
		[[nodiscard]] static static_roots along(world_point from, world_point to, double scale,
		                                        const static_depth* depth);
	};

	// ONE EFFECT'S RANDOM WORDS, kept across frames so a frame replays them instead of seeding a generator per
	// arc (HB-0365: the seeding was most of a strike's cost). Every number an arc rolls comes from the same
	// mt19937 words as before, so a cached effect draws exactly what an uncached one would. Only a snap (strikes >
	// 0) keeps one: its steps are bounded, a body's crackle is not.
	struct static_cache
	{
		struct slot_words
		{
			std::vector<std::uint32_t> slot;               // the slot's dwell and start
			std::vector<std::vector<std::uint32_t>> steps; // each strike's shape, by step
		};

		std::vector<slot_words> slots;
	};

	// A 32-bit engine with mt19937's range and words: it replays `cache` (when given) and draws the rest from a live
	// mt19937(seed), appending them to `cache`, so the first frame fills what later frames replay.
	class static_words
	{
	public:
		using result_type = std::mt19937::result_type;

		static_words(std::uint32_t seed, std::vector<result_type>* cache) : m_seed(seed), m_cache(cache)
		{
		}

		[[nodiscard]] static constexpr result_type min()
		{
			return std::mt19937::min();
		}

		[[nodiscard]] static constexpr result_type max()
		{
			return std::mt19937::max();
		}

		result_type operator()();

	private:
		std::uint32_t m_seed = 0;
		std::vector<result_type>* m_cache = nullptr; // null: every word is drawn live, nothing kept
		std::size_t m_next = 0;                      // the next word's place in the stream
		std::optional<std::mt19937> m_live;          // seeded only once the cache runs out
	};

	// Draws static. It owns only what a draw needs not to allocate (the strip texture, one scratch path per web
	// tier and one arc's quads), so one instance serves every body or strike on screen.
	class static_electricity
	{
	public:
		// One effect's crackle: `seed` keeps effects out of step (an entity id, a strike's own seed), `seconds` its
		// clock. ADDITIVE, so in_game_screen draws it after the light layer's multiply. Returns the arcs drawn.
		// `cache` (a snap's, one per seed and spec; null for none) keeps its random words from frame to frame.
		std::size_t draw(renderer& target, const camera& view, const static_spec& spec, const static_roots& roots,
		                 std::uint32_t seed, double seconds, double strength, static_cache* cache = nullptr);

#ifdef DEF_CLAUDE_TESTING
		// Where this instance's draws spent their time, summed since the client started (the agent probe reads it).
		struct cost_split
		{
			std::uint64_t rolls_ns = 0; // seeding the slot and step generators, and the slot's rolls
			std::uint64_t build_ns = 0; // placing the roots, clipping, building the paths
			std::uint64_t depth_ns = 0; // the per-arc depth-test binds
			std::uint64_t quads_ns = 0; // the glow and core quads
			std::uint64_t draws = 0;    // draw calls (one per effect per frame)
			std::uint64_t arcs = 0;     // arcs drawn
		};

		[[nodiscard]] const cost_split& cost() const
		{
			return m_cost;
		}
#endif

	private:
		// the cost split's buckets (filled in testing builds only)
		enum class cost_bucket
		{
			rolls,
			build,
			depth,
			quads
		};

		// arc, branch, twig
		static constexpr std::size_t tier_count = 3;

		static constexpr double half = 0.5;
		static constexpr double channel_max = 255.0;
		// Knuth's multiplicative hash, spreading consecutive slots and dwell steps across the seed range.
		static constexpr std::uint32_t seed_mix = 2654435761u;
		static constexpr std::uint32_t slot_salt = 0x9e3779b9u;
		// the shortest dwell a slot keeps - one frame at 60 fps
		static constexpr double min_dwell_seconds = 1.0 / 60.0;
		// a fork near its parent's tip still gets this share of the parent's length, so it never reads as a pip
		static constexpr double min_parent_share = 0.35;
		// the main arc strays off straight-outward by up to this share of the fork angle
		static constexpr double arc_angle_share = 0.5;
		// a fork turns off its parent by at least this share of the fork angle - never straight on
		static constexpr double min_fork_turn = 0.5;
		// lit along its whole length at once, with no swell: static has no leader groping for the ground
		static constexpr double fully_lit = 1.0;
		static constexpr double no_width_gain = 1.0;
		// a path needs an interior point to hang a fork on, besides its two ends
		static constexpr std::size_t min_forkable_points = 3;
		// smoothstep's coefficients, 3t^2 - 2t^3: the narrowing eases in and out with no kink
		static constexpr double smoothstep_square = 3.0;
		static constexpr double smoothstep_cube = 2.0;

		[[nodiscard]] static double unit(static_words& rng);
		[[nodiscard]] static double signed_unit(static_words& rng); // [-1, 1)
		// The bolt style for one palette: no leader and no swell, everything else the record's.
		[[nodiscard]] static bolt_style style_of(const static_spec& spec, const static_palette& palette);
		// One arc's root and outward heading, drawn from `rng`; `along` is the root's place on a segment (0..1).
		// False when a segment's conveyor has the root off the segment (not yet in, or absorbed): skip the arc.
		[[nodiscard]] static bool place_root(const static_spec& spec, const static_roots& roots, static_words& rng,
		                                     world_point& root, double& heading, double& along);

		// Grows the forks of the path held in m_tiers[tier], one tier deeper per fork, adding their quads to the
		// arc's own (m_quads), after their parent's.
		void grow(const camera& view, const static_spec& spec, const static_roots& roots, const bolt_style& style,
		          static_words& rng, std::size_t tier, double heading, double length, double alpha);
		// One path's quads, in draw order, added to the arc's own (m_quads).
		void add_quads(const camera& view, const std::vector<world_point>& path, const bolt_style& style,
		               double alpha);
		// The share of an arc's brightness the growing and sweeping fronts leave it at `along`; 1 when neither runs.
		[[nodiscard]] static double swept_share(const static_roots& roots, double along);
		// How lit a spark `past_front` beyond a front's dark side is, across an edge `width` soft (a hard one if 0).
		[[nodiscard]] static double front_share(double past_front, double width);
		// A segment's arc shortened so its tip never passes `to` (neither its distance to it nor its place along
		// the segment) nor falls behind `from`; an ellipse's is returned as it came.
		[[nodiscard]] static double clipped_length(const static_roots& roots, world_point root, double heading,
		                                           double length);

		// The time since the last lap, charged to `bucket` (testing builds only; nothing otherwise).
		void lap(cost_bucket bucket);

		std::unique_ptr<texture> m_strip;
		std::array<std::vector<world_point>, tier_count> m_tiers;
		// one arc's quads - its path, then its forks, each glow then core, all additive with the one strip - drawn
		// as one batch: the same quads in the same order one draw each would have made
		std::vector<tinted_quad> m_quads;
#ifdef DEF_CLAUDE_TESTING
		cost_split m_cost;
		std::chrono::steady_clock::time_point m_lap_start{};
#endif
	};

} // namespace hb::client
