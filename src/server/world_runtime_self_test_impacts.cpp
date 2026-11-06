#include "world_runtime.h"

#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0883: Blizzard as impacts - the impact_line roll, its beats, the hit cap with splash outside it and the caster's
// safe aim. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;
		namespace units = hb::shared::units;

		constexpr int geometry_seeds = 400;      // enough that every side, corner and repeat shows up
		constexpr int search_seeds = 200'000;    // a seed search for one zone layout; the rarest is 1 in 256
		constexpr int seeded_line_start = 2;     // Blizzard's corridor (blizzard_impacts.md)
		constexpr int seeded_line_length = 13;
		constexpr int seeded_beat_step_ms = 40;
		constexpr int zone_side_tiles = 2;       // the zone is a 2x2
		constexpr int straight_band_tiles = 3;   // line or either side
		constexpr int angled_band_tiles = 2;     // line or the side toward the aim
		constexpr int pure_origin_tile = 100;    // a caster far from 0, so no coordinate goes negative
		constexpr int straight_reach = 10;       // a straight aim past the corridor's last step
		// The angled aims: shallow (10 across, 4 down), steep (5 across, 8 down) and the two exact diagonals (8, 8).
		constexpr int shallow_major = 10;
		constexpr int shallow_minor = 4;
		constexpr int steep_minor = 5;
		constexpr int steep_major = 8;
		constexpr int diagonal_reach = 8;

		[[nodiscard]] spell_definition corridor_spell()
		{
			spell_definition spell;
			spell.line_start_tiles = seeded_line_start;
			spell.line_length_tiles = seeded_line_length;
			spell.beat_step_ms = seeded_beat_step_ms;
			return spell;
		}

		[[nodiscard]] int squared_distance(game::tile_coord from, game::tile_coord to)
		{
			const int offset_x = to.x - from.x;
			const int offset_y = to.y - from.y;
			return offset_x * offset_x + offset_y * offset_y;
		}

		// Does one 2x2 holding the aim hold all four zone picks?
		[[nodiscard]] bool zone_holds_aim(const std::vector<game::tile_coord>& picks, game::tile_coord aim)
		{
			for (int corner_x = aim.x - 1; corner_x <= aim.x; ++corner_x)
			{
				for (int corner_y = aim.y - 1; corner_y <= aim.y; ++corner_y)
				{
					const bool inside = std::ranges::all_of(picks, [corner_x, corner_y](game::tile_coord tile)
					{
						return tile.x >= corner_x && tile.x < corner_x + zone_side_tiles && tile.y >= corner_y &&
						       tile.y < corner_y + zone_side_tiles;
					});
					if (inside)
					{
						return true;
					}
				}
			}
			return false;
		}
	} // namespace

	bool world_runtime::self_test_impact_line(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// --- 1. THE ROLL, PURE: no map, so nothing drops and the list is exactly the corridor then the zone ---
		const spell_definition line = corridor_spell();
		const game::tile_coord origin{pure_origin_tile, pure_origin_tile};
		// A landed zone reads the HP before it and after each of its picks.
		constexpr std::size_t zone_hp_readings = static_cast<std::size_t>(impact_zone_picks) + 1;
		const auto roll_from = [&line, origin](game::tile_coord aim, std::uint64_t seed)
		{
			hb::shared::util::rng roll(seed);
			std::vector<impact_point> impacts;
			int dropped = 0;
			bool clamped = false;
			roll_impact_points(origin, aim.x, aim.y, line, nullptr, roll, impacts, dropped, clamped);
			return impacts;
		};
		// Per aim: the band's perpendicular offsets, whether every untied side was the nearer one, the step timing,
		// one impact per step, and the zone's 2x2, timing, corners and repeats.
		struct band_reading
		{
			std::set<int> offsets;
			bool sides_toward_aim = true;
			bool corridor_timed = true;
			bool one_per_step = true;
			bool zone_holds = true;
			bool zone_timed = true;
			std::set<std::pair<int, int>> corners;
			bool repeat_seen = false;
		};
		const auto read_band = [&](game::tile_coord aim)
		{
			band_reading reading;
			const bool x_major = std::abs(aim.x - origin.x) > std::abs(aim.y - origin.y);
			// The steps the walk takes before it stops within one tile of the aim.
			std::vector<game::tile_coord> step_tiles;
			for (int step = seeded_line_start; step <= seeded_line_length; ++step)
			{
				const game::tile_coord walked = line_step_tile(origin.x, origin.y, aim.x, aim.y, step);
				step_tiles.push_back(walked);
				if (game::chebyshev_distance(walked.x, walked.y, aim.x, aim.y) <= 1)
				{
					break;
				}
			}
			const int aim_reach = game::chebyshev_distance(origin.x, origin.y, aim.x, aim.y);
			for (int seed = 1; seed <= geometry_seeds; ++seed)
			{
				const std::vector<impact_point> impacts = roll_from(aim, static_cast<std::uint64_t>(seed));
				std::vector<game::tile_coord> zone;
				std::size_t corridor = 0;
				for (const impact_point& impact : impacts)
				{
					if (impact.in_zone)
					{
						const int pick = static_cast<int>(zone.size());
						reading.zone_timed = reading.zone_timed &&
						                     impact.offset_ms == (aim_reach + 1 + pick) * seeded_beat_step_ms;
						zone.push_back(impact.tile);
						continue;
					}
					if (corridor >= step_tiles.size())
					{
						reading.one_per_step = false;
						break;
					}
					const game::tile_coord walked = step_tiles[corridor];
					const int step = seeded_line_start + static_cast<int>(corridor);
					++corridor;
					reading.corridor_timed = reading.corridor_timed && impact.offset_ms == step * seeded_beat_step_ms;
					const int major_gap = x_major ? impact.tile.x - walked.x : impact.tile.y - walked.y;
					const int offset = x_major ? impact.tile.y - walked.y : impact.tile.x - walked.x;
					reading.one_per_step = reading.one_per_step && major_gap == 0 && std::abs(offset) <= 1;
					reading.offsets.insert(offset);
					if (offset != 0)
					{
						const game::tile_coord other = x_major ? game::tile_coord{walked.x, walked.y - offset}
						                                       : game::tile_coord{walked.x - offset, walked.y};
						const int taken = squared_distance(impact.tile, aim);
						const int passed = squared_distance(other, aim);
						reading.sides_toward_aim = reading.sides_toward_aim && taken <= passed;
					}
				}
				reading.one_per_step = reading.one_per_step && corridor == step_tiles.size() &&
				                       zone.size() == static_cast<std::size_t>(impact_zone_picks);
				reading.zone_holds = reading.zone_holds && zone_holds_aim(zone, aim);
				int min_x = aim.x;
				int min_y = aim.y;
				for (const game::tile_coord& tile : zone)
				{
					min_x = std::min(min_x, tile.x);
					min_y = std::min(min_y, tile.y);
				}
				reading.corners.insert({min_x, min_y});
				std::set<std::pair<int, int>> distinct;
				for (const game::tile_coord& tile : zone)
				{
					distinct.insert({tile.x, tile.y});
				}
				reading.repeat_seen = reading.repeat_seen || distinct.size() < zone.size();
			}
			return reading;
		};

		const std::array<game::tile_coord, 4> straight_aims = {
			{{origin.x + straight_reach, origin.y}, {origin.x - straight_reach, origin.y},
			 {origin.x, origin.y - straight_reach}, {origin.x, origin.y + straight_reach}}};
		bool straight_ok = true;
		bool zone_ok = true;
		bool timing_ok = true;
		std::string straight_seen;
		for (const game::tile_coord aim : straight_aims)
		{
			const band_reading reading = read_band(aim);
			straight_ok = straight_ok && reading.offsets == std::set<int>{-1, 0, 1} && reading.one_per_step;
			zone_ok = zone_ok && reading.zone_holds && reading.repeat_seen;
			timing_ok = timing_ok && reading.corridor_timed && reading.zone_timed;
			straight_seen += std::format(" {}", reading.offsets.size());
		}
		check(straight_ok, std::format("impact line: a straight cast's band is {} wide, one impact per step (widths{})",
		                               straight_band_tiles, straight_seen));

		// Angled, the two exact diagonals included: only the side nearer the aim, so 2 wide.
		const std::array<game::tile_coord, 4> angled_aims = {
			{{origin.x + shallow_major, origin.y + shallow_minor}, {origin.x - steep_minor, origin.y + steep_major},
			 {origin.x + diagonal_reach, origin.y + diagonal_reach},
			 {origin.x - diagonal_reach, origin.y + diagonal_reach}}};
		bool angled_ok = true;
		std::string angled_seen;
		for (const game::tile_coord aim : angled_aims)
		{
			const band_reading reading = read_band(aim);
			angled_ok = angled_ok && reading.offsets.size() == static_cast<std::size_t>(angled_band_tiles) &&
			            reading.offsets.contains(0) && reading.sides_toward_aim && reading.one_per_step;
			zone_ok = zone_ok && reading.zone_holds && reading.repeat_seen;
			timing_ok = timing_ok && reading.corridor_timed && reading.zone_timed;
			angled_seen += std::format(" {}", reading.offsets.size());
		}
		check(angled_ok, std::format("impact line: an angled cast's band is {} wide, always toward the aim, diagonals "
		                             "included (widths{})",
		                             angled_band_tiles, angled_seen));
		const band_reading east = read_band(straight_aims[0]);
		check(zone_ok && east.corners.size() == 4,
		      std::format("impact line: the zone is one of the four 2x2s holding the aim ({} seen), {} picks, repeats "
		                  "happen",
		                  east.corners.size(), impact_zone_picks));
		check(timing_ok, "impact line: with no lead, corridor step s lands at s x beat_step_ms, zone pick i at "
		                 "(reach + 1 + i) x it");

		// The lead (0212): the same seed lands the same tiles, every one exactly impact_lead_ms later.
		{
			constexpr int test_lead_ms = 280;
			constexpr std::uint64_t lead_seed = 1;
			spell_definition led = line;
			led.impact_lead_ms = test_lead_ms;
			hb::shared::util::rng roll(lead_seed);
			std::vector<impact_point> leading;
			int dropped = 0;
			bool clamped = false;
			roll_impact_points(origin, straight_aims[0].x, straight_aims[0].y, led, nullptr, roll, leading, dropped,
			                   clamped);
			const std::vector<impact_point> unled = roll_from(straight_aims[0], lead_seed);
			bool shifted = !leading.empty() && leading.size() == unled.size();
			for (std::size_t index = 0; shifted && index < leading.size(); ++index)
			{
				shifted = leading[index].tile == unled[index].tile &&
				          leading[index].offset_ms == unled[index].offset_ms + test_lead_ms;
			}
			check(shifted, std::format("impact line: a {} ms lead moves every impact {} ms later, tiles unchanged",
			                           test_lead_ms, test_lead_ms));
		}

		// The footprint: an impact, then its 8 ring tiles as splash, carrying the impact's index.
		{
			const std::vector<impact_point> impacts = roll_from(straight_aims[0], 1);
			std::vector<game::tile_coord> tiles;
			std::vector<tile_source> sources;
			collect_impact_footprint(impacts, 1, tiles, sources);
			constexpr std::size_t tiles_per_impact = 9;
			bool shaped = tiles.size() == impacts.size() * tiles_per_impact && sources.size() == tiles.size();
			for (std::size_t index = 0; shaped && index < tiles.size(); ++index)
			{
				const std::size_t impact = index / tiles_per_impact;
				const bool first = index % tiles_per_impact == 0;
				shaped = sources[index].strike_index == static_cast<int>(impact) && sources[index].direct == first &&
				         (first ? tiles[index] == impacts[impact].tile
				                : game::chebyshev_distance(tiles[index].x, tiles[index].y, impacts[impact].tile.x,
				                                           impacts[impact].tile.y) == 1);
			}
			std::vector<game::tile_coord> bare;
			std::vector<tile_source> bare_sources;
			collect_impact_footprint(impacts, 0, bare, bare_sources);
			check(shaped && bare.size() == impacts.size(),
			      "impact line: each impact is one direct tile and 8 splash ring tiles; radius 0 is the impacts alone");
		}

		// --- 2. THE WHOLE PATH, on the self-test's world and the seeded Blizzard rows (migration 0211) ---
		constexpr int field_half = 5;
		constexpr std::uint32_t player_id = 0x7F000883;
		constexpr std::int64_t player_character = 9883;
		constexpr std::uint32_t target_guid = creature_guid_base + 883;
		constexpr int sturdy_hp = 1'000'000; // outlives every impact below
		constexpr int target_reach = 5;      // past the caster's safe aim, so the caster is spared
		constexpr double settle_seconds = 5.0;
		constexpr double just_after = 0.005; // inside one 40 ms beat
		constexpr int safe_aim_trials = 25;  // per direction
		constexpr std::uint64_t untouched_seed = 0x0883;
		constexpr int untouched_range = 1'000'000'000;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "impact line: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		const spell_definition* blizzard = rig.spells.definition_of_name("blizzard");
		const auto impact_rows = [](const spell_definition& spell)
		{
			return std::ranges::all_of(spell.outcomes, [](const spell_outcome_def& outcome)
			{
				return outcome.target == static_cast<int>(game::outcome_target::impact_line);
			});
		};
		const bool seeded = blizzard != nullptr && blizzard->outcomes.size() == 2 && impact_rows(*blizzard) &&
		                    blizzard->outcomes[0].kind == static_cast<int>(game::outcome_kind::damage) &&
		                    blizzard->outcomes[0].radius == 1 &&
		                    blizzard->outcomes[1].kind == static_cast<int>(game::outcome_kind::apply_status) &&
		                    blizzard->outcomes[1].radius == 0 && blizzard->max_hits_per_target_total == 3 &&
		                    blizzard->line_start_tiles == seeded_line_start &&
		                    blizzard->line_length_tiles == seeded_line_length && blizzard->impact_lead_ms > 0;
		check(seeded, std::format("impact line: hb_world's Blizzard is a damage row (radius 1) and a freeze row (radius "
		                          "0), both impact_line, cap 3, corridor 2..13, a lead ({} ms)",
		                          blizzard != nullptr ? blizzard->impact_lead_ms : -1));
		if (!seeded)
		{
			return check.ok();
		}
		const spell_outcome_def& freeze_row = blizzard->outcomes[1];

		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const game::tile_coord caster_tile{field->centre.x - 2, field->centre.y};
		const game::tile_coord aim{caster_tile.x + target_reach, caster_tile.y};
		const bool ground_ok = maps.damage_allowed(map_id) && field_map != nullptr &&
		                       !game::is_no_damage_tile(*field_map, caster_tile.x, caster_tile.y) &&
		                       !game::is_no_damage_tile(*field_map, aim.x, aim.y);
		check(ground_ok, "impact line: the test ground allows damage");
		if (!ground_ok)
		{
			return check.ok();
		}
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, caster_tile.x, caster_tile.y);
		player.max_hp = sturdy_hp;
		player.current_hp = sturdy_hp;
		npc target_row = self_test_creature(target_guid, map_id, aim.x, aim.y);
		target_row.entity.set_faction(game::faction::enemy);
		target_row.max_hp = sturdy_hp;
		target_row.current_hp = sturdy_hp;
		sim.add_npc(std::move(target_row), 0.0);
		npc& target = *sim.find_npc(target_guid);

		// The impacts a seed rolls on this map, exactly as the resolve will roll them.
		const auto impacts_of = [&](const spell_definition& spell, game::tile_coord from, game::tile_coord at_aim,
		                            std::uint64_t seed)
		{
			hb::shared::util::rng roll(seed);
			std::vector<impact_point> impacts;
			int dropped = 0;
			bool clamped = false;
			roll_impact_points(from, at_aim.x, at_aim.y, spell, field_map, roll, impacts, dropped, clamped);
			return impacts;
		};
		const auto zone_of = [](const std::vector<impact_point>& impacts)
		{
			std::vector<impact_point> zone;
			std::ranges::copy_if(impacts, std::back_inserter(zone), [](const impact_point& impact) { return impact.in_zone; });
			return zone;
		};
		// The first seed whose zone picks pass `wanted`; 0 when none does.
		const auto find_seed = [&](const auto& wanted)
		{
			for (int seed = 1; seed <= search_seeds; ++seed)
			{
				const std::vector<impact_point> zone =
					zone_of(impacts_of(*blizzard, caster_tile, aim, static_cast<std::uint64_t>(seed)));
				if (zone.size() == static_cast<std::size_t>(impact_zone_picks) && wanted(zone))
				{
					return static_cast<std::uint64_t>(seed);
				}
			}
			return std::uint64_t{0};
		};
		const auto on_aim = [&aim](const impact_point& impact) { return impact.tile == aim; };

		double at = 1000.0;
		// Safe mode off and Ctrl held unless asked, so every permission gate lets the cast through.
		const auto cast = [&](const spell_definition& spell, game::tile_coord at_aim, std::uint64_t seed,
		                      bool safe_mode = false)
		{
			at += settle_seconds;
			sim.m_impact_roll.seed(seed);
			const std::uint32_t cast_id = sim.m_next_cast_id++;
			sim.schedule_spell_cast(sim.player_cast_caster(player, safe_mode, !safe_mode, false), &player, spell,
			                        at_aim.x, at_aim.y, cast_id, std::string_view(), at);
			return cast_id;
		};
		const auto pending_of = [&sim](std::uint32_t cast_id) -> pending_cast*
		{
			const auto found = std::ranges::find(sim.m_pending_casts, cast_id, &pending_cast::cast_id);
			return found != sim.m_pending_casts.end() ? &*found : nullptr;
		};
		const auto chilled = [&freeze_row](const npc& subject)
		{
			return std::ranges::any_of(subject.statuses, [&freeze_row](const active_status& status)
			                           { return status.status_effect_id == freeze_row.status_effect_id; });
		};
		const auto reset_target = [&]()
		{
			target.current_hp = sturdy_hp;
			target.statuses.clear();
		};
		// Lands a cast's zone one pick at a time: the target's HP before the zone and after each pick, its hits
		// counted after each pick but the last, and whether it is chilled at the end. The target's statuses are
		// cleared before the last pick, so a chill at the end is that pick's own.
		struct zone_landing
		{
			std::vector<int> hp;
			std::vector<int> hits;
			bool chilled_at_end = false;
		};
		const auto land_zone = [&](std::uint64_t seed)
		{
			zone_landing landing;
			reset_target();
			const std::vector<impact_point> zone = zone_of(impacts_of(*blizzard, caster_tile, aim, seed));
			const std::uint32_t cast_id = cast(*blizzard, aim, seed);
			const double start = at;
			sim.advance_pending_casts(start + zone.front().offset_ms / units::milliseconds_per_second - just_after);
			landing.hp.push_back(target.current_hp);
			for (std::size_t pick = 0; pick < zone.size(); ++pick)
			{
				if (pick + 1 == zone.size())
				{
					target.statuses.clear();
				}
				sim.advance_pending_casts(start + zone[pick].offset_ms / units::milliseconds_per_second + just_after);
				landing.hp.push_back(target.current_hp);
				if (const pending_cast* pending = pending_of(cast_id); pending != nullptr)
				{
					const auto taken = pending->hits_this_tick.find(target_guid);
					landing.hits.push_back(taken != pending->hits_this_tick.end() ? taken->second : 0);
				}
			}
			landing.chilled_at_end = chilled(target);
			sim.advance_pending_casts(at + settle_seconds);
			return landing;
		};

		// The readings of a landed zone: hp[0] before it, hp[i + 1] after pick i; hits[i] after pick i (but the last).
		constexpr std::size_t last_pick = static_cast<std::size_t>(impact_zone_picks) - 1;
		constexpr std::size_t before_last_pick = last_pick - 1;
		constexpr std::size_t hp_after_last = zone_hp_readings - 1;
		constexpr std::size_t hp_before_last = hp_after_last - 1;
		const int hit_cap = blizzard->max_hits_per_target_total;
		// The target's hits once every pick but the last has landed; -1 when the cast retired early.
		const auto hits_before_last = [](const zone_landing& landing)
		{
			return landing.hits.size() > before_last_pick ? landing.hits[before_last_pick] : -1;
		};
		// Did the HP fall at each of the first `picks` picks?
		const auto fell_at_each = [](const zone_landing& landing, std::size_t picks)
		{
			bool fell = landing.hp.size() == zone_hp_readings;
			for (std::size_t pick = 1; fell && pick <= picks; ++pick)
			{
				fell = landing.hp[pick] < landing.hp[pick - 1];
			}
			return fell;
		};

		// The cap: four zone picks on the target's tile are 3 impacts; the 4th deals nothing and still freezes.
		const std::uint64_t all_on_target = find_seed([&](const std::vector<impact_point>& zone)
		                                              { return std::ranges::all_of(zone, on_aim); });
		check(all_on_target != 0, "impact line: a seed lands all four zone picks on the target's tile");
		if (all_on_target != 0)
		{
			const zone_landing landing = land_zone(all_on_target);
			const bool capped = fell_at_each(landing, last_pick) &&
			                    landing.hp[hp_after_last] == landing.hp[hp_before_last] &&
			                    hits_before_last(landing) == hit_cap;
			std::string hp_trail;
			for (const int hp : landing.hp)
			{
				hp_trail += std::format(" {}", hp);
			}
			check(capped && landing.chilled_at_end,
			      std::format("impact line: 4 zone hits on one tile are 3 impacts and the 4th still freezes (HP{}, "
			                  "hits {}, chilled {})",
			                  hp_trail, hits_before_last(landing), landing.chilled_at_end));
		}

		// Splash after the cap: three picks on the target then one beside it still splashes, and spends nothing.
		const std::uint64_t splash_after_cap = find_seed([&](const std::vector<impact_point>& zone)
		{
			return std::all_of(zone.begin(), zone.begin() + static_cast<std::ptrdiff_t>(last_pick), on_aim) &&
			       !on_aim(zone[last_pick]);
		});
		check(splash_after_cap != 0, "impact line: a seed lands three picks on the target and the fourth beside it");
		if (splash_after_cap != 0)
		{
			const zone_landing landing = land_zone(splash_after_cap);
			check(landing.hp.size() == zone_hp_readings && landing.hp[hp_after_last] < landing.hp[hp_before_last] &&
			          hits_before_last(landing) == hit_cap,
			      "impact line: splash is never capped - it lands after the target's 3 impacts");
		}

		// "1 impact + 3 splash" (user, 2026-11-05): one pick on each zone tile; the target's own pick comes first.
		constexpr int one_impact = 1;
		const std::uint64_t one_each = find_seed([&](const std::vector<impact_point>& zone)
		{
			std::set<std::pair<int, int>> distinct;
			for (const impact_point& impact : zone)
			{
				distinct.insert({impact.tile.x, impact.tile.y});
			}
			return distinct.size() == zone.size() && !on_aim(zone[last_pick]);
		});
		check(one_each != 0, "impact line: a seed lands one pick on each zone tile");
		if (one_each != 0)
		{
			const zone_landing landing = land_zone(one_each);
			check(fell_at_each(landing, zone_hp_readings - 1) && hits_before_last(landing) == one_impact,
			      std::format("impact line: one pick per zone tile is 1 impact and 3 splash, the splash never counted "
			                  "(hits {})",
			                  hits_before_last(landing)));
		}

		// A corridor side tile inside the zone is kept: aimed 3 out, the one corridor step's side can be a zone tile.
		{
			constexpr int short_reach = 3;
			constexpr std::size_t short_corridor_steps = 1; // step 2 stops within one tile of the aim
			const game::tile_coord short_aim{caster_tile.x + short_reach, caster_tile.y};
			bool always_kept = true;
			bool side_in_zone_seen = false;
			for (int seed = 1; seed <= geometry_seeds; ++seed)
			{
				const std::vector<impact_point> impacts =
					impacts_of(*blizzard, caster_tile, short_aim, static_cast<std::uint64_t>(seed));
				const std::vector<impact_point> zone = zone_of(impacts);
				const std::size_t corridor = impacts.size() - zone.size();
				always_kept = always_kept && corridor == short_corridor_steps &&
				              zone.size() == static_cast<std::size_t>(impact_zone_picks);
				if (corridor == short_corridor_steps && !impacts.front().in_zone)
				{
					const game::tile_coord side = impacts.front().tile;
					const bool off_line = side.y != caster_tile.y;
					side_in_zone_seen = side_in_zone_seen ||
					                    (off_line && std::ranges::any_of(zone, [side](const impact_point& pick)
					                                                     { return pick.tile == side; }));
				}
			}
			check(always_kept && side_in_zone_seen,
			      "impact line: a corridor side tile that falls inside the zone is kept as its own impact");
		}

		// An off-map impact is dropped: aimed at a map's corner, the zone squares past the edge lose their picks.
		{
			constexpr int corner_caster_tiles = 3; // the caster stands this far in from the corner on both axes
			const game::tile_coord edge_caster{corner_caster_tiles, corner_caster_tiles};
			const game::tile_coord corner_aim{0, 0};
			int dropped_total = 0;
			bool all_in_bounds = true;
			bool counted = true;
			for (int seed = 1; seed <= geometry_seeds; ++seed)
			{
				hb::shared::util::rng roll(static_cast<std::uint64_t>(seed));
				std::vector<impact_point> impacts;
				int dropped = 0;
				bool clamped = false;
				roll_impact_points(edge_caster, corner_aim.x, corner_aim.y, *blizzard, field_map, roll, impacts,
				                   dropped, clamped);
				hb::shared::util::rng unbounded_roll(static_cast<std::uint64_t>(seed));
				std::vector<impact_point> unbounded;
				int none_dropped = 0;
				roll_impact_points(edge_caster, corner_aim.x, corner_aim.y, *blizzard, nullptr, unbounded_roll,
				                   unbounded, none_dropped, clamped);
				dropped_total += dropped;
				counted = counted && impacts.size() + static_cast<std::size_t>(dropped) == unbounded.size();
				all_in_bounds = all_in_bounds && std::ranges::all_of(impacts, [field_map](const impact_point& impact)
				                                                     { return field_map->in_bounds(impact.tile.x,
				                                                                                   impact.tile.y); });
			}
			check(dropped_total > 0 && all_in_bounds && counted,
			      std::format("impact line: an off-map impact is dropped, never moved inward ({} dropped over {} casts)",
			                  dropped_total, geometry_seeds));
		}

		// The schedule of one cast: the freeze lands exactly where and when the damage impacts do; one beat per
		// impact, in order, timed, naming the tile's occupant.
		{
			reset_target();
			const std::uint64_t seed = all_on_target != 0 ? all_on_target : 1;
			const std::vector<impact_point> impacts = impacts_of(*blizzard, caster_tile, aim, seed);
			const std::size_t mark = player.conn.queued_bytes().size();
			const std::uint32_t cast_id = cast(*blizzard, aim, seed);
			std::vector<std::pair<std::pair<int, int>, int>> damage_impacts;
			std::vector<std::pair<std::pair<int, int>, int>> freezes;
			if (const pending_cast* pending = pending_of(cast_id); pending != nullptr)
			{
				for (const scheduled_application& application : pending->applications)
				{
					const std::pair<std::pair<int, int>, int> landed{{application.tile_x, application.tile_y},
					                                                 application.offset_ms};
					if (application.outcome_index == 0 && application.direct)
					{
						damage_impacts.push_back(landed);
					}
					else if (application.outcome_index == 1)
					{
						freezes.push_back(landed);
					}
				}
			}
			std::ranges::sort(damage_impacts);
			std::ranges::sort(freezes);
			// The damage is due exactly when its rolled impact is, the lead included.
			std::vector<std::pair<std::pair<int, int>, int>> rolled;
			for (const impact_point& impact : impacts)
			{
				rolled.push_back({{impact.tile.x, impact.tile.y}, impact.offset_ms});
			}
			std::ranges::sort(rolled);
			check(!freezes.empty() && freezes == damage_impacts && damage_impacts == rolled,
			      std::format("impact line: the freeze and the damage land on the rolled impacts at their leaded "
			                  "times ({} freezes, {} damage, {} impacts)",
			                  freezes.size(), damage_impacts.size(), rolled.size()));
			std::optional<net::spell_cast_resolved> resolved;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::spell_cast_resolved> read = net::spell_cast_resolved::deserialize(sent);
				    read.has_value() && read->cast_id == cast_id)
				{
					resolved = read;
				}
			}
			bool beats_match = resolved.has_value() && resolved->beats.size() == impacts.size();
			for (std::size_t index = 0; beats_match && index < impacts.size(); ++index)
			{
				const net::spell_beat& beat = resolved->beats[index];
				const bool on_target_tile = impacts[index].tile == aim;
				beats_match = beat.tile_x == impacts[index].tile.x && beat.tile_y == impacts[index].tile.y &&
				              beat.offset_ms == impacts[index].offset_ms && beat.variant == 0 &&
				              beat.target_id == (on_target_tile ? target_guid : 0u) &&
				              beat.offset_ms >= blizzard->impact_lead_ms;
			}
			check(beats_match, std::format("impact line: one beat per impact, in order, timed, naming the occupant "
			                               "({} beats, {} impacts)",
			                               resolved.has_value() ? resolved->beats.size() : 0, impacts.size()));
			sim.advance_pending_casts(at + settle_seconds);
		}

		// m_roll untouched: the resolve draws its impacts from m_impact_roll alone.
		{
			sim.m_roll.seed(untouched_seed);
			hb::shared::util::rng twin(untouched_seed);
			static_cast<void>(cast(*blizzard, aim, 1));
			check(sim.m_roll.range(0, untouched_range) == twin.range(0, untouched_range),
			      "impact line: scheduling a cast leaves m_roll exactly where it was");
			sim.advance_pending_casts(at + settle_seconds);
		}

		// The caster: a corridor from step 1 rings the caster's own tile every cast, so only the gate spares them.
		spell_definition hugging = *blizzard;
		hugging.line_start_tiles = 1;
		constexpr std::array<std::pair<int, int>, 8> directions = {
			{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};
		constexpr int safe_aim = impact_caster_safe_aim_tiles + 1;
		int spared = 0;
		int tried = 0;
		for (const auto& [step_x, step_y] : directions)
		{
			for (int trial = 1; trial <= safe_aim_trials; ++trial)
			{
				player.current_hp = sturdy_hp;
				const game::tile_coord far_aim{caster_tile.x + step_x * safe_aim, caster_tile.y + step_y * safe_aim};
				static_cast<void>(cast(hugging, far_aim, static_cast<std::uint64_t>(trial)));
				sim.advance_pending_casts(at + settle_seconds);
				++tried;
				spared += player.current_hp == sturdy_hp ? 1 : 0;
			}
		}
		check(spared == tried, std::format("impact line: aimed {} tiles out the caster is never hit ({} of {} casts "
		                                   "spared)",
		                                   safe_aim, spared, tried));
		int struck = 0;
		for (int trial = 1; trial <= safe_aim_trials; ++trial)
		{
			player.current_hp = sturdy_hp;
			const game::tile_coord near_aim{caster_tile.x + impact_caster_safe_aim_tiles, caster_tile.y};
			static_cast<void>(cast(hugging, near_aim, static_cast<std::uint64_t>(trial)));
			sim.advance_pending_casts(at + settle_seconds);
			struck += player.current_hp < sturdy_hp ? 1 : 0;
		}
		check(struck == safe_aim_trials,
		      std::format("impact line: aimed {} tiles out the caster's own corridor splashes them ({} of {} casts)",
		                  impact_caster_safe_aim_tiles, struck, safe_aim_trials));
		// The same casts in safe mode: the spell-wide self rule still spares the caster within the safe aim.
		int safe_spared = 0;
		for (int trial = 1; trial <= safe_aim_trials; ++trial)
		{
			player.current_hp = sturdy_hp;
			const game::tile_coord near_aim{caster_tile.x + impact_caster_safe_aim_tiles, caster_tile.y};
			static_cast<void>(cast(hugging, near_aim, static_cast<std::uint64_t>(trial), true));
			sim.advance_pending_casts(at + settle_seconds);
			safe_spared += player.current_hp == sturdy_hp ? 1 : 0;
		}
		check(safe_spared == safe_aim_trials,
		      std::format("impact line: in safe mode, aimed {} tiles out, the caster is spared ({} of {} casts)",
		                  impact_caster_safe_aim_tiles, safe_spared, safe_aim_trials));

		// Within the safe aim a zone pick on the caster's own tile is a full impact (blizzard_impacts.md edge cases).
		reset_target();
		const game::tile_coord adjacent_aim{caster_tile.x + 1, caster_tile.y};
		std::uint64_t on_caster = 0;
		for (int seed = 1; seed <= search_seeds && on_caster == 0; ++seed)
		{
			const std::vector<impact_point> zone =
				zone_of(impacts_of(*blizzard, caster_tile, adjacent_aim, static_cast<std::uint64_t>(seed)));
			if (!zone.empty() && zone.front().tile == caster_tile)
			{
				on_caster = static_cast<std::uint64_t>(seed);
			}
		}
		check(on_caster != 0, "impact line: a seed lands the first zone pick on the caster's tile");
		if (on_caster != 0)
		{
			player.current_hp = sturdy_hp;
			const std::vector<impact_point> zone = zone_of(impacts_of(*blizzard, caster_tile, adjacent_aim, on_caster));
			const std::uint32_t cast_id = cast(*blizzard, adjacent_aim, on_caster);
			const double start = at;
			sim.advance_pending_casts(start + zone.front().offset_ms / units::milliseconds_per_second + just_after);
			int caster_hits = 0;
			if (const pending_cast* pending = pending_of(cast_id); pending != nullptr)
			{
				const auto taken = pending->hits_this_tick.find(player_id);
				caster_hits = taken != pending->hits_this_tick.end() ? taken->second : 0;
			}
			sim.advance_pending_casts(at + settle_seconds);
			check(caster_hits >= 1 && player.current_hp < sturdy_hp,
			      std::format("impact line: aimed 1 tile out a zone pick on the caster is a full impact ({} hit(s))",
			                  caster_hits));
		}
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
