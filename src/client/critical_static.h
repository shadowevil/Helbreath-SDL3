#pragma once

#include "camera.h"             // camera, world_point
#include "renderer.h"           // color, renderer
#include "static_electricity.h" // static_electricity, static_spec, static_depth - what a strike is drawn with

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;
	class light_controller;

	// THE TUNING (general.hba data/critical_static.json; every key optional, a bad one logged and its default kept).
	// Every length below and in the two static blocks is in TILES (32 world px), so the look holds on any body. The
	// field of sparks lies between the two BODY POINTS: each foot raised by the sparks' root_center share of that
	// body's measured height, the point the lightning-hit static centres on.
	struct critical_static_tuning
	{
		bool enabled = true;          // "enabled": false draws nothing and lights nothing
		// THREE PHASES from the impact: GO (a front lights the field from the attacker's end and reaches the target),
		// FLASH (the whole field at full), FADE (a front puts it out from the attacker's end, the target last)
		double travel_seconds = 0.14; // "travel_ms" 0..1000: GO - the front's way from the attacker to the target
		double hold_seconds = 0.12;   // "hold_ms" 0..2000: FLASH - the whole field burning at full
		double fade_seconds = 0.14;   // "fade_ms" 10..1000: FADE - the way out (sparks and light)
		// each front's soft edge in TILES, so it reads as the same narrow band travelling on any length of line
		double front_width_tiles = 0.15; // "front_width" 0.05..4: GO's leading edge
		double fade_width_tiles = 0.35;  // "fade_width" 0.05..4: FADE's trailing edge
		double fade_curve = 1.5;      // "fade_curve" 0.25..8: the LIGHT left at fade fraction t is 1 - t^curve
		// THE FIELD ("path" block), from the attacker's body point to the target's
		double clear_tiles = 0.3;        // "clear" 0..2: how far past the attacker's body point the field begins
		double arc_spread_tiles = 0.45;    // "spread" 0..2: how far a spark's root strays off the line, either side
		double speck_spread_tiles = 0.675; // "speck_spread" 0..2: the same for a speck - a looser cloud of sparks
		double impact_bias = 0.0;        // "impact_bias" 0..8: 0 spreads roots evenly, each 1 more crowds the impact
		double taper_tiles = 0.6;        // "taper" 0..4: the length before the target over which the field's width
		                                 // narrows to nothing, so it closes on the target
		double drift_tiles = 0.8;        // "drift" 0..4: how far every spark slides toward the target over the
		                                 // whole life; the field is fed from behind its start, so it stays full
		double spark_density = 7.5;      // "spark_density" 0..32: sparks per tile of field, up to the static
		                                 // block's "arcs" (the cap), so a long strike is as dense as a short one
		double speck_density = 9.0;      // "speck_density" 0..32: the same for specks, capped by the specks' "arcs"
		// THE SPARKS ("static" block) - the same keys as statuses.json's "static" (tuning_json.cpp), "arcs" being the
		// cap: short thin micro-arcs aimed at the target, each striking `strikes` times from the impact, the last held
		static_spec arcs{.arcs = 60,
		                 .reach = 0.45,
		                 .reach_spread = 0.5,
		                 .splits = 2,
		                 .wander = 0.45,
		                 .roughness = 0.62,
		                 .branches = 1,
		                 .twigs = 0,
		                 .branch_reach = 0.5,
		                 .branch_angle_radians = 0.87,
		                 .branch_alpha = 0.7,
		                 .core_width = 1.2,
		                 .glow_width = 4.0,
		                 .primary = {{225, 240, 255, 255}, {90, 150, 255, 255}}, // blue-white: static, not fire
		                 .accent = {{255, 250, 215, 255}, {255, 205, 80, 255}},  // the odd warm spark
		                 .accent_share = 0.15,
		                 .hot_mix = 0.31,
		                 .intensity = 255,
		                 .flicker_seconds = 0.16,
		                 .flicker_spread = 0.4,
		                 .duty = 0.85,
		                 .skip_chance = 0.2,
		                 .strikes = 2};
		// THE SPECKS ("specks" block) - the same keys again: one-split micro-arcs a few px long, so a speck is a
		// spark's dash rather than a drawn dot
		static_spec specks{.arcs = 72,
		                   .reach = 0.12,
		                   .reach_spread = 0.6,
		                   .splits = 1,
		                   .wander = 0.5,
		                   .roughness = 0.62,
		                   .branches = 0,
		                   .twigs = 0,
		                   .core_width = 1.5,
		                   .glow_width = 3.5,
		                   .primary = {{240, 248, 255, 255}, {120, 170, 255, 255}},
		                   .accent = {{255, 250, 215, 255}, {255, 205, 80, 255}},
		                   .accent_share = 0.25,
		                   .hot_mix = 0.63,
		                   .intensity = 255,
		                   .flicker_seconds = 0.12,
		                   .flicker_spread = 0.5,
		                   .duty = 0.6,
		                   .skip_chance = 0.35,
		                   .strikes = 2};
		// THE LIGHT ("light" block), through the frame's light list, so it shows only where the scene is darkened
		bool light_enabled = true;               // "enabled": false keeps the strike unlit at night
		color light_color{150, 190, 255, 255};   // "color" [r,g,b] 0..255
		double light_strength = 0.6;             // "strength" 0..4: the lit strip's peak; above 1 spends extra passes
		// "half_width" 4..480 world px: how far the light reaches either side of the line, a round pool's radius
		// (foreshortened 2:1 on the ground like every pool), grown by the line's height as any lifted pool is
		double light_half_width = 28.0;
		double light_flicker = 0.35;             // "flicker" 0..1: how far it dips at each crackle dwell
	};

	// CRITICAL-STRIKE STATIC (HB-0365): one brief snap of static sparks - short micro-arcs and specks scattered in a
	// field between a critical swing's attacker and its target, each aimed at the target and drifting in to it,
	// none past it - from the blow's impact, hit or miss, for every observer. It is static_electricity rooted in a
	// field around a segment (static_roots::along) instead of over a body.
	class critical_static
	{
	public:
		// the .hba data entry (general.hba) the tuning is read from
		static constexpr std::string_view data_entry = "data/critical_static.json";

		// Where one body stands: its foot in WORLD px and its measured height (px), so the field can meet it at the
		// lightning-hit static's own body point.
		struct body
		{
			world_point foot{};
			double height = 0.0;
		};

		// One strike in flight. The bodies are refreshed each frame while they are streamed (the owner writes them
		// through strikes()); a body that leaves keeps where it last stood.
		struct strike
		{
			std::uint32_t attacker_id = 0;
			std::uint32_t target_id = 0;
			body attacker{};
			body target{};
			double delay_seconds = 0.0; // until the blow lands; nothing draws or lights before
			double age_seconds = 0.0;   // since it landed
			// RIDE-ALONG (HB-0375, arrows only): GO takes this long instead of the tuning's travel (< 0 = the
			// tuning's), the line runs between these fixed points rather than the body points, and the bodies are
			// not re-tracked - the field flies with the arrow, from its release point to its hit point
			double travel_override_seconds = -1.0;
			bool rides_arrow = false;
			world_point line_from{};
			world_point line_to{};
			std::uint32_t seed = 0;
			// the sparks' and the specks' random words, rolled on the first frame that needs them and replayed after
			static_cache sparks_words;
			static_cache specks_words;
		};

		// Reads the tuning. A missing or broken file keeps the defaults and logs why; it never fails the caller.
		void load(const asset_archives& archives);

		// A critical swing was announced: from `delay_seconds` on (its impact) it runs GO, FLASH and FADE.
		void start(std::uint32_t attacker_id, std::uint32_t target_id, const body& attacker, const body& target,
		           double delay_seconds);

		// A critical ARROW was loosed: from `delay_seconds` on, the front travels `from_point` -> `to_point` (the
		// arrow's own line) over `flight_seconds`, then FLASH and FADE as any strike. The bodies keep the feet.
		void start_riding(std::uint32_t attacker_id, std::uint32_t target_id, const body& attacker,
		                  const body& target, const world_point& from_point, const world_point& to_point,
		                  double delay_seconds, double flight_seconds);

		// Ages every strike by real seconds and retires the spent ones.
		void advance(double seconds);

		// A map change: every strike belonged to the map being left.
		void clear()
		{
			m_strikes.clear();
		}

		// HB-0637: a swing the server cancelled draws nothing; its melee strikes (never an arrow's) are dropped.
		void cancel(std::uint32_t attacker_id, std::uint32_t target_id)
		{
			std::erase_if(m_strikes, [attacker_id, target_id](const strike& subject)
			{
				return !subject.rides_arrow && subject.attacker_id == attacker_id && subject.target_id == target_id;
			});
		}

		[[nodiscard]] std::span<strike> strikes()
		{
			return m_strikes;
		}

		// Each landed strike's light, declared to the frame's light list: a row of soft pools along the ground under
		// the lit stretch of its line (HB-0397), from the fading front to the travelling one, evenly bright.
		void gather_lights(light_controller& lights);

		// One strike's sparks and specks, additively over the lit world. `depth` holds the stamp's rows at the two
		// FEET (null = drawn untested); each spark is then cut at its own root's row.
		void draw(renderer& target, const camera& view, strike& subject, const static_depth* depth);

		// --- read-outs for the agent probe ---
		[[nodiscard]] bool enabled() const
		{
			return m_tuning.enabled;
		}

		[[nodiscard]] std::size_t strike_count() const
		{
			return m_strikes.size();
		}

		// arcs and specks drawn, and lights declared, since the last begin_frame_counts
		[[nodiscard]] std::size_t arcs_drawn() const
		{
			return m_arcs_drawn;
		}

		[[nodiscard]] std::size_t specks_drawn() const
		{
			return m_specks_drawn;
		}

		[[nodiscard]] std::size_t lights_declared() const
		{
			return m_lights_declared;
		}

#ifdef DEF_CLAUDE_TESTING
		// where the strikes' draws spent their time since the client started (the cost split, HB-0365)
		[[nodiscard]] const static_electricity::cost_split& cost() const
		{
			return m_arcs.cost();
		}
#endif

		void begin_frame_counts()
		{
			m_arcs_drawn = 0;
			m_specks_drawn = 0;
			m_lights_declared = 0;
		}

	private:
		// past this many in flight the oldest is dropped: a crowd of duellists never grows the list without bound
		static constexpr std::size_t max_strikes = 32;
		// the spread of the per-strike seeds and the specks' own stream (Knuth's multiplicative hash, the golden salt)
		static constexpr std::uint32_t seed_mix = 2654435761u;
		static constexpr std::uint32_t speck_salt = 0x9e3779b9u;
		// the light's flicker never steps faster than one frame at 60 fps, whatever the arcs' dwell
		static constexpr double min_light_dwell_seconds = 1.0 / 60.0;
		// the sparks burn at their authored peak; the sweeping front, not a uniform strength, is what fades them
		static constexpr double full_strength = 1.0;
		// the light's lit stretch ends at the MIDDLE of each front's soft edge, where the sparks are half lit
		static constexpr double front_centre_share = 0.5;
		// a cost bound on one strike's pools: past it the spacing widens, and the even-brightness share follows
		static constexpr int max_light_pools = 64;

		// The line the field burns along: its two ends in the air, the share of it before the field begins (clear
		// of the attacker) and the field's length in tiles.
		struct field_line
		{
			world_point from_point{};
			world_point to_point{};
			double start = 0.0;
			double field_tiles = 0.0;
		};
		// The two fronts in FIELD units (0 = the field's start, 1 = the target): GO's leading edge and FADE's.
		struct field_fronts
		{
			double grow_front = 0.0;
			double grow_width = 0.0;
			double sweep_front = 0.0;
			double sweep_width = 0.0;
		};

		// GO's length for this strike: its ride-along override, else the tuning's.
		[[nodiscard]] double travel_seconds_of(const strike& subject) const
		{
			return subject.travel_override_seconds >= 0.0 ? subject.travel_override_seconds : m_tuning.travel_seconds;
		}
		// The whole life, from the impact: the travel, the hold, then the fade.
		[[nodiscard]] double lifetime_seconds(const strike& subject) const
		{
			return travel_seconds_of(subject) + m_tuning.hold_seconds + m_tuning.fade_seconds;
		}
		// How far through GO, and through FADE, the strike is: each 0 before its phase, 1 once past it.
		[[nodiscard]] double travel_progress(const strike& subject) const;
		[[nodiscard]] double fade_progress(const strike& subject) const;
		// The strike's line now; false when it has no length to burn along.
		[[nodiscard]] bool field_line_of(const strike& subject, field_line& out) const;
		// Where the fronts stand now on a field `field_tiles` long.
		[[nodiscard]] field_fronts fronts_of(const strike& subject, double field_tiles) const;
		// How many of a block's arcs a field `field_tiles` long burns: its density, up to the block's cap.
		[[nodiscard]] static int arcs_for(double density, double field_tiles, int cap);
		// The ground point a fraction `along` of the way from the attacker's foot to the target's.
		[[nodiscard]] static world_point foot_at(const strike& subject, double along);
		// A body's point the field meets: its foot raised by the sparks' root_center share of its height.
		[[nodiscard]] world_point body_point(const body& subject) const;

		critical_static_tuning m_tuning;
		std::vector<strike> m_strikes;
		static_electricity m_arcs;
		std::uint32_t m_next_seed = 1;
		std::size_t m_arcs_drawn = 0;
		std::size_t m_specks_drawn = 0;
		std::size_t m_lights_declared = 0;
	};

} // namespace hb::client
