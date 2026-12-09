#include "world_runtime.h"

#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// God's Hand's ray: the ray_band footprint, the ray_impact zone as one beat, and the 1/1 hit caps. Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		constexpr int ray_origin_tile = 100;  // a caster far from 0, so no coordinate goes negative
		constexpr int ray_sweep_reach = 8;    // every aim in the square this far round the caster
		constexpr int ray_max_zone_radius = 2;
		constexpr int ray_max_side_radius = 2;
		constexpr int ray_uncapped_length = 2 * ray_sweep_reach; // a line_length_tiles no sweep aim reaches
		constexpr int gods_hand_length = 13;    // 0232's line_length_tiles: "up to 13 tiles"
		constexpr int ray_hit_cap = 1;          // the contract's per-strike and total caps
		constexpr std::size_t zone_row_index = 1; // the synthetic spell's rows: the band, then the zone
	} // namespace

	bool world_runtime::self_test_ray(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace units = hb::shared::units;
		hb::shared::util::self_test_checks check;

		// --- 1. THE BAND, PURE: every aim round the caster, every zone and side radius up to 2 ---
		const game::tile_coord origin{ray_origin_tile, ray_origin_tile};
		// The ray_band's step tiles as the contract states them: the walk from tile 1, stopping at the zone.
		const auto expected_ray_steps = [origin](game::tile_coord aim, int zone_radius)
		{
			std::vector<game::tile_coord> steps;
			const int reach = game::chebyshev_distance(origin.x, origin.y, aim.x, aim.y);
			// Step s is s tiles out, so the aim's own reach is never a band step: it lands with the zone.
			for (int step = 1; step < reach; ++step)
			{
				const game::tile_coord walked = line_step_tile(origin.x, origin.y, aim.x, aim.y, step);
				if (game::chebyshev_distance(walked.x, walked.y, aim.x, aim.y) <= zone_radius)
				{
					break;
				}
				steps.push_back(walked);
			}
			return steps;
		};
		bool distinct_ok = true;
		bool caster_ok = true;
		bool zone_ok = true;
		bool steps_ok = true;
		bool sides_ok = true;
		bool stops_ok = true;
		bool before_zone_ok = true;
		int sweeps = 0;
		for (int zone_radius = 0; zone_radius <= ray_max_zone_radius; ++zone_radius)
		{
			for (int side_radius = 0; side_radius <= ray_max_side_radius; ++side_radius)
			{
				for (int offset_y = -ray_sweep_reach; offset_y <= ray_sweep_reach; ++offset_y)
				{
					for (int offset_x = -ray_sweep_reach; offset_x <= ray_sweep_reach; ++offset_x)
					{
						const game::tile_coord aim{origin.x + offset_x, origin.y + offset_y};
						std::vector<game::tile_coord> tiles;
						std::vector<tile_source> sources;
						collect_ray_band_tiles(origin, aim.x, aim.y, side_radius, zone_radius, ray_uncapped_length, tiles,
						                       sources);
						++sweeps;
						const int aim_reach_tiles = game::chebyshev_distance(origin.x, origin.y, aim.x, aim.y);
						std::set<std::pair<int, int>> seen;
						const bool x_major = std::abs(offset_x) > std::abs(offset_y);
						std::vector<game::tile_coord> direct;
						std::optional<game::tile_coord> current_step;
						for (std::size_t index = 0; index < tiles.size() && index < sources.size(); ++index)
						{
							const game::tile_coord tile = tiles[index];
							distinct_ok = distinct_ok && seen.insert({tile.x, tile.y}).second;
							caster_ok = caster_ok && !(tile == origin);
							zone_ok = zone_ok && game::chebyshev_distance(tile.x, tile.y, aim.x, aim.y) > zone_radius;
							sides_ok = sides_ok && sources[index].strike_index == 0;
							// Offsets ramp by reach from the caster and the zone lands at the aim's, so a band tile
							// nearer than the aim lands before the zone, diagonals and the lagging walk included.
							before_zone_ok = before_zone_ok &&
							                 game::chebyshev_distance(origin.x, origin.y, tile.x, tile.y) < aim_reach_tiles;
							if (sources[index].direct)
							{
								direct.push_back(tile);
								current_step = tile;
								continue;
							}
							// A side follows its own step: same major coordinate, 1..side_radius across it.
							const bool placed = current_step.has_value();
							const int major_gap =
								placed ? (x_major ? tile.x - current_step->x : tile.y - current_step->y) : 1;
							const int across =
								placed ? std::abs(x_major ? tile.y - current_step->y : tile.x - current_step->x) : 0;
							sides_ok = sides_ok && placed && major_gap == 0 && across >= 1 && across <= side_radius;
						}
						const std::vector<game::tile_coord> expected = expected_ray_steps(aim, zone_radius);
						steps_ok = steps_ok && sources.size() == tiles.size() && direct == expected;
						// The next step past the band is already the zone's (or the aim is the caster's own tile). A
						// radius-0 zone is skipped: an off-axis walk ends a tile short of the aim, so only zone_ok holds.
						const int reach = game::chebyshev_distance(origin.x, origin.y, aim.x, aim.y);
						if (reach > 0 && zone_radius > 0)
						{
							const game::tile_coord next = line_step_tile(origin.x, origin.y, aim.x, aim.y,
							                                             static_cast<int>(expected.size()) + 1);
							stops_ok = stops_ok && game::chebyshev_distance(next.x, next.y, aim.x, aim.y) <= zone_radius;
						}
						else if (reach == 0)
						{
							stops_ok = stops_ok && tiles.empty();
						}
					}
				}
			}
		}
		check(distinct_ok, std::format("ray: every band tile is visited once ({} sweeps)", sweeps));
		check(caster_ok, "ray: the band never holds the caster's tile (tile 0)");
		check(zone_ok, "ray: the band never holds a zone tile - line and zone share nothing");
		check(steps_ok, "ray: the band's direct tiles are exactly the walk from tile 1, in order");
		check(sides_ok, "ray: every side is splash, across its own step, after it, within the radius");
		check(stops_ok, "ray: the band stops before the zone - the next step is the zone's");
		check(before_zone_ok, "ray: every band tile, on every aim and diagonal, is nearer than the aim - due before the zone");

		// line_length_tiles caps the band as it caps the corridor: aimed 15 out, a 13-tile ray walks steps 1..13.
		{
			constexpr int long_reach = 15;
			constexpr int long_zone = 1;
			std::vector<game::tile_coord> tiles;
			std::vector<tile_source> sources;
			collect_ray_band_tiles(origin, origin.x + long_reach, origin.y, 0, long_zone, gods_hand_length, tiles,
			                       sources);
			const bool capped = tiles.size() == static_cast<std::size_t>(gods_hand_length) &&
			                    tiles.back() == game::tile_coord{origin.x + gods_hand_length, origin.y};
			check(capped, std::format("ray: line_length_tiles {} caps the band aimed {} out ({} steps)", gods_hand_length,
			                          long_reach, tiles.size()));
		}

		// A straight cast is a full band: 3 wide, side radius 1, every step whole.
		{
			constexpr int straight_reach = 6;
			constexpr int straight_zone = 1;
			constexpr int straight_sides = 1;
			constexpr std::size_t tiles_per_step = 3;
			constexpr std::size_t straight_steps = straight_reach - straight_zone - 1; // steps 1..4
			std::vector<game::tile_coord> tiles;
			std::vector<tile_source> sources;
			collect_ray_band_tiles(origin, origin.x + straight_reach, origin.y, straight_sides, straight_zone,
			                       ray_uncapped_length, tiles, sources);
			check(tiles.size() == straight_steps * tiles_per_step,
			      std::format("ray: a straight cast 6 out with a radius-1 zone is 4 steps x 3 tiles ({} tiles)",
			                  tiles.size()));
		}

		// The zone radius is the widest ray_impact row's; none is the aim tile alone.
		{
			constexpr int narrow_zone = 1;
			constexpr int wide_zone = 2;
			spell_definition shaped;
			spell_outcome_def zone_row;
			zone_row.target = static_cast<int>(game::outcome_target::ray_impact);
			zone_row.radius = narrow_zone;
			spell_outcome_def wide_row = zone_row;
			wide_row.radius = wide_zone;
			spell_outcome_def band_row;
			band_row.target = static_cast<int>(game::outcome_target::ray_band);
			band_row.radius = wide_zone + 1;
			const int bare = ray_zone_radius(shaped);
			shaped.outcomes = {band_row, zone_row, wide_row};
			check(bare == line_splash_none && ray_zone_radius(shaped) == wide_zone,
			      "ray: the zone radius is the widest ray_impact row's, 0 with none, band rows ignored");
		}

		// --- 2. THE WHOLE PATH on the self-test's world, with a synthetic God's Hand (the band and the zone) ---
		constexpr int field_half = 5;
		constexpr std::uint32_t player_id = 0x7F000066;
		constexpr std::int64_t player_character = 9066;
		constexpr std::uint32_t first_ucid = creature_ucid_base + 6600;
		constexpr int sturdy_hp = 1'000'000; // outlives every hit below
		constexpr int fixed_roll = 100;      // magnitude_min == magnitude_max, no scale stat: a known roll
		constexpr int half_splash_pct = 50;
		constexpr int ray_radius = 1;        // band sides and zone ring alike
		constexpr int ray_step_ms = 40;
		constexpr int caster_offset = 3;     // the caster stands this far west of the field's centre
		constexpr int aim_reach = 6;         // band steps 1..4, zone 5..7 tiles out
		constexpr double settle_seconds = 5.0;
		constexpr double just_after = 0.005; // inside one beat

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const spell_definition* wave = rig.loaded ? rig.spells.definition_of_name("earth_shock_wave") : nullptr;
		check(rig.loaded && field.has_value() && wave != nullptr && !wave->outcomes.empty(),
		      "ray: the catalogs load, a map has clear ground and Earth Shock Wave is there to copy");
		if (!rig.loaded || !field.has_value() || wave == nullptr || wave->outcomes.empty())
		{
			return check.ok();
		}

		// Earth Shock Wave's element, aspects and category; the rows and caps are the contract's.
		spell_definition hand = *wave;
		hand.retarget_each_tick = true; // real offsets, or every beat is due at 0 and "one beat" proves nothing
		hand.beat_step_ms = ray_step_ms;
		hand.impact_lead_ms = 0;
		hand.can_target_self = true; // the code spares the caster, not the data
		hand.max_hits_per_target_per_strike = ray_hit_cap;
		hand.max_hits_per_target_total = ray_hit_cap;
		hand.max_hits_per_target_per_tick = 0;
		hand.line_start_tiles = 1;
		hand.line_length_tiles = gods_hand_length;
		spell_outcome_def band_row = wave->outcomes.front();
		band_row.kind = static_cast<int>(game::outcome_kind::damage);
		band_row.target = static_cast<int>(game::outcome_target::ray_band);
		band_row.radius = ray_radius;
		band_row.chance_pct = outcome_chance_certain_pct;
		band_row.magnitude_min = fixed_roll;
		band_row.magnitude_max = fixed_roll;
		band_row.magnitude_bonus = 0;
		band_row.scale_stat = static_cast<int>(game::stat_code::none);
		band_row.scale_floor = 0;
		band_row.scale_percent_per = 0.0;
		band_row.splash_damage_pct = half_splash_pct;
		band_row.grants_experience = false;
		band_row.roll_group = 0;
		band_row.strike_count = strike_count_single;
		band_row.scatter_radius = scatter_radius_none;
		band_row.strike_step_ms = strike_step_none_ms;
		band_row.beat_mode = beat_draw_mode::direct_only; // 0232 row 243, emits_beats 3: a beat per line tile
		band_row.ordinal = 1;
		spell_outcome_def zone_row = band_row;
		zone_row.target = static_cast<int>(game::outcome_target::ray_impact);
		zone_row.beat_mode = beat_draw_mode::single_at_aim; // 0232 row 244, emits_beats 2: one beat at the aim
		zone_row.ordinal = 2;
		zone_row.id = band_row.id + 1;
		hand.outcomes = {band_row, zone_row};
		const int splash_hit = splash_scaled_magnitude(fixed_roll, half_splash_pct);

		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const game::tile_coord caster_tile{field->centre.x - caster_offset, field->centre.y};
		const game::tile_coord aim{caster_tile.x + aim_reach, caster_tile.y};
		bool ground_ok = maps.damage_allowed(map_id) && field_map != nullptr;
		for (int y = caster_tile.y - ray_radius; ground_ok && y <= caster_tile.y + ray_radius; ++y)
		{
			for (int x = caster_tile.x - ray_radius; ground_ok && x <= aim.x + ray_radius; ++x)
			{
				ground_ok = !game::is_no_damage_tile(*field_map, x, y);
			}
		}
		check(ground_ok, "ray: the test ground allows damage");
		if (!ground_ok)
		{
			return check.ok();
		}
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, caster_tile.x, caster_tile.y);
		player.max_hp = sturdy_hp;
		player.current_hp = sturdy_hp;

		// A creature on every band and zone tile, each remembering what it should take.
		std::vector<game::tile_coord> band_tiles;
		std::vector<tile_source> band_sources;
		collect_ray_band_tiles(caster_tile, aim.x, aim.y, ray_radius, ray_radius, hand.line_length_tiles, band_tiles,
		                       band_sources);
		const std::size_t band_line_tiles = static_cast<std::size_t>(
			std::ranges::count_if(band_sources, [](const tile_source& source) { return source.direct; }));
		struct placed_creature
		{
			std::uint32_t ucid = 0;
			game::tile_coord tile;
			bool in_zone = false;
			int expected_loss = 0;
		};
		std::vector<placed_creature> placed;
		const auto place = [&](game::tile_coord tile, bool in_zone, bool direct)
		{
			placed_creature entry;
			entry.ucid = first_ucid + static_cast<std::uint32_t>(placed.size());
			entry.tile = tile;
			entry.in_zone = in_zone;
			entry.expected_loss = direct ? fixed_roll : splash_hit;
			npc row = self_test_creature(entry.ucid, map_id, tile.x, tile.y);
			row.entity.set_faction(game::faction::enemy);
			row.max_hp = sturdy_hp;
			row.current_hp = sturdy_hp;
			sim.add_npc(std::move(row), 0.0);
			placed.push_back(entry);
		};
		for (std::size_t index = 0; index < band_tiles.size(); ++index)
		{
			place(band_tiles[index], false, band_sources[index].direct);
		}
		for (int y = aim.y - ray_radius; y <= aim.y + ray_radius; ++y)
		{
			for (int x = aim.x - ray_radius; x <= aim.x + ray_radius; ++x)
			{
				place({x, y}, true, x == aim.x && y == aim.y);
			}
		}
		const auto reset_all = [&]()
		{
			for (const placed_creature& entry : placed)
			{
				if (npc* subject = sim.find_npc(entry.ucid); subject != nullptr)
				{
					subject->current_hp = sturdy_hp;
				}
			}
			player.current_hp = sturdy_hp;
		};
		const auto loss_of = [&](const placed_creature& entry)
		{
			const npc* subject = sim.find_npc(entry.ucid);
			return subject != nullptr ? sturdy_hp - subject->current_hp : -1;
		};

		double at = 1000.0;
		// Safe mode off and Ctrl held, so every permission gate lets the cast through.
		const auto cast = [&](const spell_definition& spell, game::tile_coord at_aim)
		{
			at += settle_seconds;
			const std::uint32_t cast_id = sim.m_next_cast_id++;
			sim.schedule_spell_cast(sim.player_cast_caster(player, false, true, false), &player, spell, at_aim.x,
			                        at_aim.y, cast_id, std::string_view(), at);
			return cast_id;
		};
		const auto pending_of = [&sim](std::uint32_t cast_id) -> pending_cast*
		{
			const auto found = std::ranges::find(sim.m_pending_casts, cast_id, &pending_cast::cast_id);
			return found != sim.m_pending_casts.end() ? &*found : nullptr;
		};

		// The schedule: the zone shares one offset, the aim's reach, after every band application; a step's own
		// hit is due before its sides; one beat per band tile and exactly one in the zone, at the aim.
		reset_all();
		const std::size_t mark = player.conn.queued_bytes().size();
		const std::uint32_t cast_id = cast(hand, aim);
		const int zone_offset_ms = aim_reach * ray_step_ms;
		bool zone_one_offset = false;
		bool zone_after_band = false;
		bool step_before_sides = false;
		if (const pending_cast* pending = pending_of(cast_id); pending != nullptr)
		{
			zone_one_offset = true;
			zone_after_band = true;
			step_before_sides = true;
			int latest_band_ms = 0;
			std::size_t zone_count = 0;
			std::optional<int> step_offset;
			for (const scheduled_application& application : pending->applications)
			{
				if (application.outcome_index == zone_row_index)
				{
					zone_one_offset = zone_one_offset && application.offset_ms == zone_offset_ms;
					++zone_count;
					continue;
				}
				latest_band_ms = std::max(latest_band_ms, application.offset_ms);
				// A splash at an offset no step has opened yet is a side landing before its step.
				if (application.direct)
				{
					step_offset = application.offset_ms;
				}
				else
				{
					step_before_sides = step_before_sides && step_offset.has_value() &&
					                    *step_offset == application.offset_ms;
				}
			}
			constexpr std::size_t zone_tiles = (2 * ray_radius + 1) * (2 * ray_radius + 1);
			zone_one_offset = zone_one_offset && zone_count == zone_tiles;
			zone_after_band = latest_band_ms < zone_offset_ms;
		}
		check(zone_one_offset && zone_after_band,
		      std::format("ray: the zone's 9 tiles share one offset ({} ms, the aim's reach), after every band tile",
		                  zone_offset_ms));
		check(step_before_sides, "ray: each step's direct hit is scheduled before that step's splash");
		std::optional<net::spell_cast_resolved> resolved;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			if (const std::optional<net::spell_cast_resolved> read = net::spell_cast_resolved::deserialize(sent);
			    read.has_value() && read->cast_id == cast_id)
			{
				resolved = read;
			}
		}
		std::size_t zone_beats = 0;
		bool zone_beat_on_aim = false;
		if (resolved.has_value())
		{
			for (const net::spell_beat& beat : resolved->beats)
			{
				if (game::chebyshev_distance(beat.tile_x, beat.tile_y, aim.x, aim.y) <= ray_radius)
				{
					++zone_beats;
					zone_beat_on_aim = beat.tile_x == aim.x && beat.tile_y == aim.y && beat.offset_ms == zone_offset_ms;
				}
			}
		}
		check(resolved.has_value() && zone_beats == 1 && zone_beat_on_aim &&
		          resolved->beats.size() == band_line_tiles + 1,
		      std::format("ray: 0232's beats - one per line tile plus ONE zone beat at the aim ({} beats, {} in the zone)",
		                  resolved.has_value() ? resolved->beats.size() : 0, zone_beats));

		// The zone lands in one beat: untouched just before it, every zone creature struck just after.
		sim.advance_pending_casts(at + zone_offset_ms / units::milliseconds_per_second - just_after);
		bool zone_waited = true;
		bool band_landed = true;
		for (const placed_creature& entry : placed)
		{
			if (entry.in_zone)
			{
				zone_waited = zone_waited && loss_of(entry) == 0;
			}
			else
			{
				band_landed = band_landed && loss_of(entry) == entry.expected_loss;
			}
		}
		sim.advance_pending_casts(at + zone_offset_ms / units::milliseconds_per_second + just_after);
		bool zone_landed = true;
		for (const placed_creature& entry : placed)
		{
			if (entry.in_zone)
			{
				zone_landed = zone_landed && loss_of(entry) == entry.expected_loss;
			}
		}
		sim.advance_pending_casts(at + settle_seconds);
		check(band_landed, std::format("ray: band step tiles take the full {} and sides the {}% splash ({})", fixed_roll,
		                               half_splash_pct, splash_hit));
		check(zone_waited && zone_landed,
		      std::format("ray: the zone lands all at once - centre the full {}, ring the splash {}", fixed_roll,
		                  splash_hit));
		bool once_each = true;
		for (const placed_creature& entry : placed)
		{
			once_each = once_each && loss_of(entry) == entry.expected_loss;
		}
		check(once_each, "ray: after the cast every creature took exactly one hit - no double hits where line meets zone");

		// The caps: a second band row over the same tiles finds every target already hit once and lands nothing.
		{
			reset_all();
			spell_definition doubled = hand;
			spell_outcome_def second_band = band_row;
			second_band.id = zone_row.id + 1;
			second_band.ordinal = zone_row.ordinal + 1;
			doubled.outcomes.push_back(second_band);
			const std::uint32_t capped_id = cast(doubled, aim);
			int most_hits = 0;
			// Read before the zone, the cast's last beat, or the pending cast has retired and reads nothing.
			sim.advance_pending_casts(at + zone_offset_ms / units::milliseconds_per_second - just_after);
			if (const pending_cast* pending = pending_of(capped_id); pending != nullptr)
			{
				for (const auto& budget : pending->hits_this_tick)
				{
					most_hits = std::max(most_hits, budget.second);
				}
			}
			sim.advance_pending_casts(at + settle_seconds);
			bool capped = true;
			for (const placed_creature& entry : placed)
			{
				capped = capped && loss_of(entry) == entry.expected_loss;
			}
			check(capped && most_hits == ray_hit_cap,
			      std::format("ray: caps 1/1 hold - a second band row adds nothing (most hits on one target {})",
			                  most_hits));
		}

		// Diagonal and angled casts: every band application is due before the zone's one offset.
		{
			constexpr int diagonal_reach = 4;  // an exact diagonal, the walk lagging a tile off it
			constexpr int angled_major = 5;
			constexpr int angled_minor = 3;
			const std::array<game::tile_coord, 3> slanted_aims = {
				{{caster_tile.x + diagonal_reach, caster_tile.y + diagonal_reach},
				 {caster_tile.x + diagonal_reach, caster_tile.y - diagonal_reach},
				 {caster_tile.x + angled_major, caster_tile.y + angled_minor}}};
			bool slanted_ok = true;
			for (const game::tile_coord slanted : slanted_aims)
			{
				reset_all();
				const std::uint32_t slanted_id = cast(hand, slanted);
				const int slanted_zone_ms =
					game::chebyshev_distance(caster_tile.x, caster_tile.y, slanted.x, slanted.y) * ray_step_ms;
				const pending_cast* pending = pending_of(slanted_id);
				slanted_ok = slanted_ok && pending != nullptr;
				if (pending != nullptr)
				{
					for (const scheduled_application& application : pending->applications)
					{
						slanted_ok = slanted_ok && (application.outcome_index == zone_row_index
						                                ? application.offset_ms == slanted_zone_ms
						                                : application.offset_ms < slanted_zone_ms);
					}
				}
				sim.advance_pending_casts(at + settle_seconds);
			}
			check(slanted_ok, "ray: on diagonal and angled casts every band tile lands before the zone's one beat");
		}

		// The caster: aimed one tile out the zone covers the caster's own tile, and still never strikes them.
		{
			reset_all();
			const game::tile_coord hugging_aim{caster_tile.x + 1, caster_tile.y};
			static_cast<void>(cast(hand, hugging_aim));
			sim.advance_pending_casts(at + settle_seconds);
			const bool zone_struck = std::ranges::any_of(placed, [&](const placed_creature& entry)
			{
				return game::chebyshev_distance(entry.tile.x, entry.tile.y, hugging_aim.x, hugging_aim.y) <= ray_radius &&
				       loss_of(entry) > 0;
			});
			check(player.current_hp == sturdy_hp && zone_struck,
			      std::format("ray: a zone over the caster strikes round them but never them (caster hp {} of {})",
			                  player.current_hp, sturdy_hp));
		}
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
