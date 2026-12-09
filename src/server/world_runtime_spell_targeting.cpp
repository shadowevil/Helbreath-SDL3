#include "world_runtime.h"

#include "shared/game/ranged_attack.h"
#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's spell targeting: footprints, strike rolls, magnitudes and resolve_spell_cast.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	hb::shared::game::tile_coord world_runtime::line_step_tile(int from_x, int from_y, int to_x, int to_y, int step)
	{
		// The 1999 corridor (Misc.cpp GetPoint2 + ICE_LINEAR): the error term resets every step, cross-checked
		// bit-exact 2026-09-06.
		const int dx_total = to_x - from_x;
		const int dy_total = to_y - from_y;
		const int x_inc = dx_total >= 0 ? 1 : -1;
		const int y_inc = dy_total >= 0 ? 1 : -1;
		const int dx = std::abs(dx_total);
		const int dy = std::abs(dy_total);
		int walked_x = from_x;
		int walked_y = from_y;
		if (dx == 0 && dy == 0)
		{
			return {walked_x, walked_y};
		}
		int error = 0;
		int taken = 0;
		if (dx > dy)
		{
			for (int index = 0; index <= dx && taken < step; ++index)
			{
				error += dy;
				if (error > dx)
				{
					error -= dx;
					walked_y += y_inc;
				}
				walked_x += x_inc;
				++taken;
			}
		}
		else
		{
			for (int index = 0; index <= dy && taken < step; ++index)
			{
				error += dx;
				if (error > dy)
				{
					error -= dy;
					walked_x += x_inc;
				}
				walked_y += y_inc;
				++taken;
			}
		}
		return {walked_x, walked_y};
	}

	void world_runtime::collect_line_tiles(int from_x, int from_y, int to_x, int to_y,
	                                       const spell_definition& spell, int splash_radius,
	                                       std::vector<hb::shared::game::tile_coord>& tiles,
	                                       std::vector<tile_source>& sources)
	{
		namespace game = hb::shared::game;

		// The walk is line_step_tile's; what each step paints (the splash square) is ours.
		if (to_x == from_x && to_y == from_y)
		{
			return; // aimed at your own feet: there is no corridor
		}
		const int half_width = std::max(0, spell.line_width_tiles);
		// The per-step splash (PM, 2026-09-07), floored here; the upper bound is the loader's alone.
		const int splash = std::max(line_splash_none, splash_radius);

		for (int step = std::max(1, spell.line_start_tiles); step <= spell.line_length_tiles; ++step)
		{
			const game::tile_coord walked = line_step_tile(from_x, from_y, to_x, to_y, step);
			const int walked_x = walked.x;
			const int walked_y = walked.y;

			// The splash square, then the 1999 plus's arms beyond it (a union, so no tile doubles). Only the step
			// tile is direct (user, 2026-09-07); the rest, arms included, is splash, recorded per push.
			for (int splash_y = walked_y - splash; splash_y <= walked_y + splash; ++splash_y)
			{
				for (int splash_x = walked_x - splash; splash_x <= walked_x + splash; ++splash_x)
				{
					tiles.push_back({splash_x, splash_y});
					sources.push_back({0, splash_x == walked_x && splash_y == walked_y});
				}
			}
			for (int arm = splash + 1; arm <= half_width; ++arm)
			{
				// The 1999 plus's arms in their pinned order (W, E, N, S); never direct, being off the walked line.
				const std::array<hb::shared::game::tile_coord, plus_arm_count> arm_tiles = {
					{{walked_x - arm, walked_y}, {walked_x + arm, walked_y}, {walked_x, walked_y - arm},
					 {walked_x, walked_y + arm}}};
				for (const hb::shared::game::tile_coord& arm_tile : arm_tiles)
				{
					tiles.push_back(arm_tile);
					sources.push_back({0, false});
				}
			}
			// Stop within one tile of the aim, as 1999 did.
			if (game::chebyshev_distance(walked_x, walked_y, to_x, to_y) <= 1)
			{
				break;
			}
		}
	}

	void world_runtime::roll_impact_points(hb::shared::game::tile_coord caster_tile, int aim_x, int aim_y,
	                                       const spell_definition& spell, const hb::shared::game::map_data* map,
	                                       hb::shared::util::rng& roll, std::vector<impact_point>& impacts,
	                                       int& dropped_off_map, bool& clamped)
	{
		namespace game = hb::shared::game;

		// Dropped, not re-rolled or clamped inward, which would bias the shape; the slot's time is not reused.
		// Every impact waits the spell's lead first (0212): the shard's fall, so close beats never bunch on screen.
		const auto land = [&](game::tile_coord tile, int ramped_ms, bool in_zone)
		{
			if (map != nullptr && !map->in_bounds(tile.x, tile.y))
			{
				++dropped_off_map;
				return;
			}
			impacts.push_back({tile, strike_beat_offset_ms(spell.impact_lead_ms + ramped_ms, 0, 0, clamped), in_zone});
		};
		// An even two-way pick: the step tile or its side, and either side on a tie.
		constexpr int coin_heads = 0;
		constexpr int coin_tails = 1;
		const auto coin_flip = [&roll] { return roll.range(coin_heads, coin_tails) == coin_heads; };
		const auto squared_distance_to_aim = [aim_x, aim_y](game::tile_coord tile)
		{
			const int offset_x = tile.x - aim_x;
			const int offset_y = tile.y - aim_y;
			return offset_x * offset_x + offset_y * offset_y;
		};

		// THE CORRIDOR (user, 2026-11-05): one impact per step, on the step tile or its minor-axis neighbour nearer
		// the aim (either one on a tie), so the band is 3 wide on a straight cast and 2 on an angled one.
		if (caster_tile.x != aim_x || caster_tile.y != aim_y)
		{
			// The walk's own major axis: x when |dx| > |dy|, so an exact diagonal steps along y.
			const bool x_major = std::abs(aim_x - caster_tile.x) > std::abs(aim_y - caster_tile.y);
			for (int step = std::max(1, spell.line_start_tiles); step <= spell.line_length_tiles; ++step)
			{
				const game::tile_coord walked = line_step_tile(caster_tile.x, caster_tile.y, aim_x, aim_y, step);
				const game::tile_coord before = x_major ? game::tile_coord{walked.x, walked.y - 1}
				                                        : game::tile_coord{walked.x - 1, walked.y};
				const game::tile_coord after = x_major ? game::tile_coord{walked.x, walked.y + 1}
				                                       : game::tile_coord{walked.x + 1, walked.y};
				const int before_distance = squared_distance_to_aim(before);
				const int after_distance = squared_distance_to_aim(after);
				const bool take_before = before_distance == after_distance ? coin_flip()
				                                                           : before_distance < after_distance;
				const game::tile_coord side = take_before ? before : after;
				land(coin_flip() ? walked : side, spell_travel_ms(spell, step), false);
				// Stop within one tile of the aim, as the corridor does.
				if (game::chebyshev_distance(walked.x, walked.y, aim_x, aim_y) <= 1)
				{
					break;
				}
			}
		}

		// THE ZONE: one of the four 2x2 squares holding the aim, then 4 uniform picks in it, repeats allowed; pick i
		// lands one beat after the aim's own reach, plus i.
		const int corner_x = aim_x - roll.range(0, impact_zone_offset_max);
		const int corner_y = aim_y - roll.range(0, impact_zone_offset_max);
		const int aim_reach = game::chebyshev_distance(caster_tile.x, caster_tile.y, aim_x, aim_y);
		for (int pick = 0; pick < impact_zone_picks; ++pick)
		{
			const game::tile_coord tile{corner_x + roll.range(0, impact_zone_offset_max),
			                            corner_y + roll.range(0, impact_zone_offset_max)};
			land(tile, spell_travel_ms(spell, aim_reach + 1 + pick), true);
		}
	}

	void world_runtime::collect_impact_footprint(const std::vector<impact_point>& impacts, int splash_radius,
	                                             std::vector<hb::shared::game::tile_coord>& tiles,
	                                             std::vector<tile_source>& sources)
	{
		const int splash = std::max(line_splash_none, splash_radius);
		for (std::size_t index = 0; index < impacts.size(); ++index)
		{
			const hb::shared::game::tile_coord centre = impacts[index].tile;
			const int impact_index = static_cast<int>(index);
			// The impact first, so on one tile its damage lands ahead of its own ring's.
			tiles.push_back(centre);
			sources.push_back({impact_index, true});
			for (int y = centre.y - splash; y <= centre.y + splash; ++y)
			{
				for (int x = centre.x - splash; x <= centre.x + splash; ++x)
				{
					if (x == centre.x && y == centre.y)
					{
						continue;
					}
					tiles.push_back({x, y});
					sources.push_back({impact_index, false});
				}
			}
		}
	}

	int world_runtime::ray_zone_radius(const spell_definition& spell)
	{
		// The widest ray_impact row is the zone every band avoids; with none the zone is the aim tile alone.
		int radius = line_splash_none;
		for (const spell_outcome_def& outcome : spell.outcomes)
		{
			if (outcome.target == static_cast<int>(hb::shared::game::outcome_target::ray_impact))
			{
				radius = std::max(radius, outcome.radius);
			}
		}
		return radius;
	}

	void world_runtime::collect_ray_band_tiles(hb::shared::game::tile_coord caster_tile, int aim_x, int aim_y,
	                                           int side_radius, int zone_radius, int length_tiles,
	                                           std::vector<hb::shared::game::tile_coord>& tiles,
	                                           std::vector<tile_source>& sources)
	{
		namespace game = hb::shared::game;

		const int reach = game::chebyshev_distance(caster_tile.x, caster_tile.y, aim_x, aim_y);
		// The zone lands at the aim's reach, so a band tile at that reach or past it would land with or after the zone
		// (the walk lags a tile off-axis, and wide sides overhang); such a tile is not the band's.
		const auto in_zone = [aim_x, aim_y, zone_radius, caster_tile, reach](game::tile_coord tile)
		{
			return game::chebyshev_distance(tile.x, tile.y, aim_x, aim_y) <= zone_radius ||
			       game::chebyshev_distance(caster_tile.x, caster_tile.y, tile.x, tile.y) >= reach;
		};
		// The step tiles first, from tile 1 until the walk reaches the zone or line_length_tiles (as the corridor caps
		// it), so a tile that is both a step and a side is claimed as a step before any side is pushed.
		std::vector<game::tile_coord> steps;
		const int last_step = std::min(reach, length_tiles);
		for (int step = 1; step <= last_step; ++step)
		{
			const game::tile_coord walked = line_step_tile(caster_tile.x, caster_tile.y, aim_x, aim_y, step);
			if (in_zone(walked))
			{
				break;
			}
			steps.push_back(walked);
		}
		// The sides lie across the walk's major axis (x when |dx| > |dy|, as roll_impact_points reads it).
		const bool x_major = std::abs(aim_x - caster_tile.x) > std::abs(aim_y - caster_tile.y);
		const int side_reach = std::max(line_splash_none, side_radius);
		std::vector<game::tile_coord> claimed = steps;
		constexpr std::array<int, 2> side_signs = {{-1, 1}};
		for (const game::tile_coord& walked : steps)
		{
			// The step's own hit, then its splash: one offset, pushed in that order, so the stable sort keeps it.
			tiles.push_back(walked);
			sources.push_back({0, true});
			for (int across = 1; across <= side_reach; ++across)
			{
				for (const int sign : side_signs)
				{
					const game::tile_coord side = x_major ? game::tile_coord{walked.x, walked.y + sign * across}
					                                      : game::tile_coord{walked.x + sign * across, walked.y};
					const bool taken = std::ranges::find(claimed, side) != claimed.end();
					if (taken || side == caster_tile || in_zone(side))
					{
						continue;
					}
					claimed.push_back(side);
					tiles.push_back(side);
					sources.push_back({0, false});
				}
			}
		}
	}

	void world_runtime::collect_outcome_tiles(hb::shared::game::tile_coord caster_tile, const spell_definition& spell,
	                                          const spell_outcome_def& outcome, int aim_x, int aim_y,
	                                          std::vector<hb::shared::game::tile_coord>& tiles,
	                                          std::vector<tile_source>& sources) const
	{
		namespace game = hb::shared::game;

		// The footprint's authority is spell_outcomes.radius, never the client's area preview (spells.md 4.32).
		// The centre tile is the impact; the rest of the square is splash.
		const auto rectangle = [&tiles, &sources](int centre_x, int centre_y, int radius)
		{
			for (int y = centre_y - radius; y <= centre_y + radius; ++y)
			{
				for (int x = centre_x - radius; x <= centre_x + radius; ++x)
				{
					tiles.push_back({x, y});
					sources.push_back({0, x == centre_x && y == centre_y});
				}
			}
		};
		// A one-tile footprint is the impact by construction.
		const auto single_tile = [&tiles, &sources](int x, int y)
		{
			tiles.push_back({x, y});
			sources.push_back({0, true});
		};

		switch (static_cast<game::outcome_target>(outcome.target))
		{
		case game::outcome_target::caster:
			single_tile(caster_tile.x, caster_tile.y);
			break;
		case game::outcome_target::target_entity:
		case game::outcome_target::target_tile:
			single_tile(aim_x, aim_y);
			break;
		case game::outcome_target::area_around_target:
			rectangle(aim_x, aim_y, outcome.radius);
			break;
		case game::outcome_target::area_around_caster:
			rectangle(caster_tile.x, caster_tile.y, outcome.radius);
			break;
		case game::outcome_target::line_caster_to_target:
			// radius reaches the corridor too since 2026-09-07 (spells.md 4.50 item 1), as a per-step square; a
			// corridor's impact is its whole walked line (user, 2026-09-07).
			collect_line_tiles(caster_tile.x, caster_tile.y, aim_x, aim_y, spell, outcome.radius, tiles,
			                   sources);
			break;
		case game::outcome_target::impact_line:
			// Rolled, so schedule_spell_cast collects it from the cast's one impact list (HB-0883); nothing here.
			break;
		case game::outcome_target::ray_band:
			collect_ray_band_tiles(caster_tile, aim_x, aim_y, outcome.radius, ray_zone_radius(spell),
			                       spell.line_length_tiles, tiles, sources);
			break;
		case game::outcome_target::ray_impact:
			// Timed and drawn as one beat at the aim by schedule_spell_cast; the band never reaches these tiles.
			rectangle(aim_x, aim_y, outcome.radius);
			break;
		}
	}

	hb::shared::game::tile_coord world_runtime::multi_strike_anchor(hb::shared::game::tile_coord caster_tile,
	                                                                const spell_outcome_def& outcome,
	                                                                int aim_x, int aim_y)
	{
		namespace game = hb::shared::game;

		// Caster-centred targets scatter around the caster, the rest around the aim. A corridor never arrives
		// (the loader strips it); the aim is the harmless answer if one does.
		switch (static_cast<game::outcome_target>(outcome.target))
		{
		case game::outcome_target::caster:
		case game::outcome_target::area_around_caster:
			return caster_tile;
		default:
			return {aim_x, aim_y};
		}
	}

	world_runtime::aim_tolerance_result world_runtime::resolve_aim_tolerance(int aim_x, int aim_y, int target_x,
	                                                                         int target_y, int caster_x,
	                                                                         int caster_y, int cast_range_tiles)
	{
		namespace game = hb::shared::game;

		// The order of spells.md 4.56: tolerance against the aim, then range against the caster.
		const int drift = game::chebyshev_distance(target_x, target_y, aim_x, aim_y);
		if (drift == 0)
		{
			return aim_tolerance_result::on_aim;
		}
		if (drift > spell_target_tolerance_tiles)
		{
			return aim_tolerance_result::beyond_tolerance;
		}
		// The range re-check, or the tolerance would be a free tile of reach.
		if (!game::within_attack_reach(target_x - caster_x, target_y - caster_y, cast_range_tiles))
		{
			return aim_tolerance_result::beyond_range;
		}
		return aim_tolerance_result::moved;
	}

	int world_runtime::strike_beat_offset_ms(int ramped_ms, int roll_index, int strike_step_ms, bool& clamped)
	{
		// Widened before the add, so a raised ceiling can never wrap negative into a beat due before the cast.
		const std::int64_t stagger = static_cast<std::int64_t>(roll_index) * strike_step_ms;
		const std::int64_t total = static_cast<std::int64_t>(ramped_ms) + stagger;
		if (total > max_beat_offset_ms)
		{
			clamped = true;
			return max_beat_offset_ms;
		}
		return static_cast<int>(total);
	}

	void world_runtime::roll_strike_points(hb::shared::game::tile_coord caster_tile, const spell_outcome_def& outcome,
	                                       int aim_x, int aim_y, const hb::shared::game::map_data* map,
	                                       std::vector<strike_point>& strikes, int& dropped_off_map)
	{
		const hb::shared::game::tile_coord anchor = multi_strike_anchor(caster_tile, outcome, aim_x, aim_y);

		// A square (scatter_radius is a half-extent), rolled uniformly. Scatter 0 is legal: every strike lands on
		// the anchor as its own beat, and the splash still spreads (Mass Lightning Arrow's shape).
		for (int strike = 0; strike < outcome.strike_count; ++strike)
		{
			const int tile_x = anchor.x + m_roll.range(-outcome.scatter_radius, outcome.scatter_radius);
			const int tile_y = anchor.y + m_roll.range(-outcome.scatter_radius, outcome.scatter_radius);
			if (map != nullptr && !map->in_bounds(tile_x, tile_y))
			{
				// Dropped, not re-rolled or clamped, which would bias the shape; the roll index is not reused.
				++dropped_off_map;
				continue;
			}
			strikes.push_back({{tile_x, tile_y}, strike});
		}
	}

	void world_runtime::collect_strike_footprint(const std::vector<strike_point>& strikes, int splash_radius,
	                                             hb::shared::game::tile_coord anchor, int scatter_radius,
	                                             std::vector<hb::shared::game::tile_coord>& tiles,
	                                             std::vector<tile_source>& sources)
	{
		// The damaged area is max(scatter, splash) around the anchor (PM, 2026-09-07), so a concentrated volley
		// still spreads (user, on Mass Lightning Arrow).
		const int box_radius = strike_box_radius(scatter_radius, splash_radius);
		const int box_min_x = anchor.x - box_radius;
		const int box_max_x = anchor.x + box_radius;
		const int box_min_y = anchor.y - box_radius;
		const int box_max_y = anchor.y + box_radius;

		for (const strike_point& strike : strikes)
		{
			// Clipped in the loop bounds, so no per-tile test can be forgotten.
			const int from_x = std::max(strike.tile.x - splash_radius, box_min_x);
			const int to_x = std::min(strike.tile.x + splash_radius, box_max_x);
			const int from_y = std::max(strike.tile.y - splash_radius, box_min_y);
			const int to_y = std::min(strike.tile.y + splash_radius, box_max_y);
			for (int y = from_y; y <= to_y; ++y)
			{
				for (int x = from_x; x <= to_x; ++x)
				{
					// No de-duplication: each entry is its own strike's, with its own offset and budget. Only a
					// strike's own tile is direct (user, 2026-09-07).
					tiles.push_back({x, y});
					sources.push_back({strike.roll_index, x == strike.tile.x && y == strike.tile.y});
				}
			}
		}
	}

	int world_runtime::pick_roll_group_winner(const std::vector<spell_outcome_def>& outcomes, int roll_group,
	                                          int ticket)
	{
		// The weighted walk, pure for the self-test: members in catalog order, weight 0 never wins, 0 for no group.
		for (const spell_outcome_def& outcome : outcomes)
		{
			if (outcome.roll_group != roll_group)
			{
				continue;
			}
			ticket -= std::max(0, outcome.roll_weight);
			if (ticket <= 0)
			{
				return outcome.id;
			}
		}
		return 0;
	}

	int world_runtime::roll_outcome_magnitude(const spell_outcome_def& outcome, const stat_block& caster)
	{
		// The dice are the server's; the rest is hb::shared::game::scaled_magnitude, the tooltip's formula
		// (spells.md 4.74). Seeded to reproduce the 1999 MAG/3.3 percent.
		return scaled_outcome_roll(outcome, caster, m_roll.range(outcome.magnitude_min, outcome.magnitude_max));
	}

	hb::shared::game::magnitude_band world_runtime::magnitude_band_of(const spell_outcome_def& outcome)
	{
		hb::shared::game::magnitude_band band;
		band.magnitude_min = outcome.magnitude_min;
		band.magnitude_max = outcome.magnitude_max;
		band.magnitude_bonus = outcome.magnitude_bonus;
		band.scale_stat = static_cast<hb::shared::game::stat_code>(outcome.scale_stat);
		band.scale_floor = outcome.scale_floor;
		band.scale_percent_per = outcome.scale_percent_per;
		return band;
	}

	int world_runtime::scaled_outcome_roll(const spell_outcome_def& outcome, const stat_block& caster, int rolled)
	{
		namespace game = hb::shared::game;

		// The caster's stats in wire layout: one layout, one pick, one formula with the client tooltip.
		const game::magnitude_band band = magnitude_band_of(outcome);
		const std::array<int, game::primary_stat_count> stats = primary_stats_of(caster);
		return game::scaled_magnitude(rolled, band, game::primary_stat_of(band.scale_stat, stats));
	}

	world_runtime::client_session* world_runtime::player_at(std::int64_t map_id, int x, int y)
	{
		for (client_session& session : m_clients)
		{
			if (session.entered && !session.dead && session.map_id == map_id &&
			    session.entity.tile_x() == x && session.entity.tile_y() == y)
			{
				return &session;
			}
		}
		return nullptr;
	}

	npc* world_runtime::npc_at(std::int64_t map_id, int x, int y)
	{
		for (const std::uint32_t id : m_activity.roster_of(map_id))
		{
			npc* subject = find_npc(id);
			if (subject != nullptr && !subject->dead && subject->entity.tile_x() == x && subject->entity.tile_y() == y)
			{
				return subject;
			}
		}
		return nullptr;
	}

	void world_runtime::broadcast_spell_hit(const hb::shared::net::spell_hit& event)
	{
		const hb::shared::net::message packed = event.serialize();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			const std::uint32_t self = observer.entity.id();
			// Observers who know the caster or the target, plus those two. A range test could name an entity the
			// observer was never told about.
			if (self == event.caster_id || self == event.target_id ||
			    known_contains(observer.known_ids, event.caster_id) ||
			    known_contains(observer.known_ids, event.target_id))
			{
				observer.conn.queue_message(packed);
			}
		}
	}

	void world_runtime::announce_resisted(std::uint32_t cast_id, std::uint32_t caster_id,
	                                      std::uint32_t target_id, int spell_id, int element, bool direct)
	{
		// A resisted outcome says so on screen (user, 2026-09-08: "But it should say resisted"), through the
		// existing spell_hit_result::resisted - no new vocabulary.
		announce_no_payload(hb::shared::game::spell_hit_result::resisted, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_immune(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
	                                    int spell_id, int element, bool direct)
	{
		// A rider stopped by a ward reads IMMUNE, not resisted (user, 2026-09-08) - the word the damage outcome
		// already draws for the same victim state.
		announce_no_payload(hb::shared::game::spell_hit_result::immune, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_evaded(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
	                                    int spell_id, int element, bool direct)
	{
		announce_no_payload(hb::shared::game::spell_hit_result::evaded, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_no_payload(hb::shared::game::spell_hit_result result, std::uint32_t cast_id,
	                                        std::uint32_t caster_id, std::uint32_t target_id, int spell_id,
	                                        int element, bool direct)
	{
		hb::shared::net::spell_hit hit;
		hit.cast_id = cast_id;
		hit.caster_id = caster_id;
		hit.target_id = target_id;
		hit.spell_id = static_cast<std::uint16_t>(spell_id);
		hit.element = static_cast<std::uint8_t>(element);
		hit.result = static_cast<std::uint8_t>(result);
		// Resist and immunity are the ABSENCE of a payload, stated explicitly; the client draws the word.
		hit.amount = 0;
		hit.killed = 0;
		hit.splash = direct ? 0 : 1;
		broadcast_spell_hit(hit);
	}

	void world_runtime::resolve_spell_cast(client_session& session, const spell_definition& spell, double now)
	{
		namespace game = hb::shared::game;

		const std::uint32_t cast_id = session.cast_id;
		int aim_x = session.cast_tile_x;
		int aim_y = session.cast_tile_y;

		// retarget_each_tick re-reads the target at resolution (spells.md 4.4), within a one-tile tolerance
		// by identity (4.56); anything further or gone holds the named tile - never a refusal.
		std::string aim_note;
		if (spell.retarget_each_tick && session.cast_target_id != 0)
		{
			int moved_x = 0;
			int moved_y = 0;
			bool alive = false;
			if (const npc* moved = find_npc(session.cast_target_id); moved != nullptr && !moved->dead)
			{
				moved_x = moved->entity.tile_x();
				moved_y = moved->entity.tile_y();
				alive = true;
			}
			else if (const client_session* other = find_session(session.cast_target_id);
			         other != nullptr && other->entered && !other->dead)
			{
				moved_x = other->entity.tile_x();
				moved_y = other->entity.tile_y();
				alive = true;
			}
			if (!alive)
			{
				aim_note = std::format(" | target {} gone, aim held", session.cast_target_id);
			}
			else
			{
				// The decision is resolve_aim_tolerance's; the distances are for the record only.
				const int drift = game::chebyshev_distance(moved_x, moved_y, aim_x, aim_y);
				const int reach = static_cast<int>(game::ranged_distance_tiles(
					moved_x - session.entity.tile_x(), moved_y - session.entity.tile_y()));
				switch (resolve_aim_tolerance(aim_x, aim_y, moved_x, moved_y, session.entity.tile_x(),
				                              session.entity.tile_y(), spell.cast_range_tiles))
				{
				case aim_tolerance_result::on_aim:
					// Said out loud so the record tells "did not move" from "the tolerance never ran".
					aim_note = std::format(" | target {} still on the aim", session.cast_target_id);
					break;
				case aim_tolerance_result::beyond_tolerance:
					aim_note =
						std::format(" | target {} drifted {} tiles to ({},{}) - past the {}-tile tolerance, aim held",
					                session.cast_target_id, drift, moved_x, moved_y, spell_target_tolerance_tiles);
					break;
				case aim_tolerance_result::beyond_range:
					aim_note =
						std::format(" | target {} moved to ({},{}), {} tiles out - beyond range {}, aim held",
					                session.cast_target_id, moved_x, moved_y, reach, spell.cast_range_tiles);
					break;
				case aim_tolerance_result::moved:
					aim_note =
						std::format(" | TOLERANCE moved the aim {} tile to target {} at ({},{}) from ({},{})", drift,
					                session.cast_target_id, moved_x, moved_y, aim_x, aim_y);
					aim_x = moved_x;
					aim_y = moved_y;
					break;
				}
			}
		}

		// Mana and cooldown are paid ONCE, here (the 1999 MAGIC_NOEFFECT point, spell_system.md 8.4): a
		// no-target cast still costs, and beats never re-charge (4.4a). The mana is what the arm worked out (HB-0395);
		// the worn gear's damage factor is read by player_cast_caster below.
		spend_cast_mana(session, session.cast_mana_cost);
		m_statistics.add(session.character_id, statistic_table::spells_cast, spell.id); // HB-0794: a cast that resolved
		if (spell.cooldown_ms > 0)
		{
			session.spell_cooldown_until[spell.id] =
				now + static_cast<double>(spell.cooldown_ms) / units::milliseconds_per_second;
		}

		// Snapshot: the beats keep the safe mode the release was made under (spells.md 4.58).
		const cast_caster caster =
			player_cast_caster(session, session.cast_safe_attack, session.cast_force_held, true);

		session.cast_spell_id = 0;
		session.cast_target_id = 0;
		session.cast_id = 0;
		session.cast_mana_cost = 0;
		schedule_spell_cast(caster, &session, spell, aim_x, aim_y, cast_id, aim_note, now);
	}

	int world_runtime::spell_travel_ms(const spell_definition& spell, int reach_tiles)
	{
		return reach_tiles * spell.beat_step_ms;
	}

	world_runtime::cast_caster world_runtime::player_cast_caster(const client_session& session, bool safe_attack,
	                                                             bool force_held, bool apply_worn_gear) const
	{
		cast_caster caster;
		caster.id = session.entity.id();
		caster.map_id = session.map_id;
		caster.tile = {session.entity.tile_x(), session.entity.tile_y()};
		caster.facing = session.entity.facing();
		caster.stats = session.stats;
		if (apply_worn_gear)
		{
			// worn gear first, then a complete set's magic bonus (HB-0465), folded as one product
			caster.magic_damage_factor =
				fold_damage_output_factor(worn_cast_gear_of(session.inventory, m_items).magic_damage_factor,
			                              worn_set_bonus(session).magic_damage_factor);
		}
		caster.identity = hb::shared::game::identity_of_player(session.entity);
		caster.safe_attack = safe_attack;
		caster.force_held = force_held;
		caster.kind = caster_kind::player;
		return caster;
	}

	bool world_runtime::resolve_creature_cast(npc& caster, const spell_definition& spell, int aim_x, int aim_y,
	                                          cast_target_rule rule, double now)
	{
		return !try_creature_cast(caster, spell, aim_x, aim_y, rule, now, creature_cast_swing{}).has_value();
	}

	std::optional<scripts::cast_refusal> world_runtime::try_creature_cast(npc& caster, const spell_definition& spell,
	                                                                      int aim_x, int aim_y, cast_target_rule rule,
	                                                                      double now, const creature_cast_swing& swing)
	{
		namespace game = hb::shared::game;

		// In range of where it stands, as a player's release is; a death blast on its own tile always is.
		if (!game::within_attack_reach(aim_x - caster.entity.tile_x(), aim_y - caster.entity.tile_y(),
		                               spell.cast_range_tiles))
		{
			return scripts::cast_refusal::out_of_range;
		}
		// Its own pool pays (plan sect. 6): the spell's cost as creature_on_cast leaves it, never below 0.
		int mana_cost = spell.mana_cost;
		static_cast<void>(fire_hook<scripts::hook_creature_on_cast>(
			caster, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_on_cast{
					.context = context, .spell_id = spell.id, .base_mana_cost = spell.mana_cost, .mana_cost = mana_cost};
			}));
		mana_cost = std::max(0, mana_cost);
		if (caster.current_mp < mana_cost)
		{
			return scripts::cast_refusal::not_enough_mana;
		}
		apply_pool_delta(caster, game::stat_pool::mp, -mana_cost);
		// A cast at a mark takes the swing's cadence and faces it first, so the spell launches the way it looks; a
		// shown swing is its motion, told before the spell's own packets (attack_delivery spell, no blow).
		if (swing.mark != nullptr)
		{
			begin_creature_swing(caster, *swing.mark, now);
			if (swing.shown)
			{
				hb::shared::net::attack_event motion =
					creature_swing_event(caster, swing.mark->id(), attack_type_basic);
				motion.hit = hb::shared::net::attack_hit_missed;
				motion.delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::spell);
				broadcast_attack(motion);
			}
		}

		// Blank stats: every outcome rolls at its base, with no caster scaling (user, 2026-10-07).
		cast_caster snapshot;
		snapshot.id = caster.entity.id();
		snapshot.map_id = caster.map_id;
		snapshot.tile = {caster.entity.tile_x(), caster.entity.tile_y()};
		snapshot.facing = caster.entity.facing();
		snapshot.identity = game::identity_of_creature(caster.entity);
		snapshot.kind = caster_kind::creature;
		snapshot.target_rule = rule;
		schedule_spell_cast(snapshot, nullptr, spell, aim_x, aim_y, m_next_cast_id++, std::string_view(), now);
		const hb::shared::game::tile_coord aim{aim_x, aim_y};
		static_cast<void>(fire_hook<scripts::hook_creature_after_cast>(
			caster, now, [&spell, aim](const scripts::hook_context& context)
			{ return scripts::hook_creature_after_cast{.context = context, .spell_id = spell.id, .aim_tile = aim}; }));
		return std::nullopt;
	}

	bool world_runtime::creature_cast_reaches(const pending_cast& pending, bool harms,
	                                          const client_session* victim_player, const npc* victim_npc,
	                                          double now) const
	{
		namespace game = hb::shared::game;

		// A keeper is never harmed, whatever the rule (user, 2026-10-07).
		const bool keeper = victim_npc != nullptr && refuses_harm(*victim_npc);
		if (pending.target_rule == cast_target_rule::everyone)
		{
			return !(harms && keeper);
		}
		// Faction: what the caster would attack, by its own prey filters with the leash left out - a spell's reach
		// is its footprint, not the chase's. Its own side is spared unless it struck first: the one it fights back
		// against stays fair game while its chase holds (user, 2026-10-07). A caster already reaped falls back to its
		// snapshot's hostility.
		bool prey = false;
		if (const npc* caster = find_npc(pending.caster_id); caster != nullptr)
		{
			prey_terms terms = prey_terms_of(*caster, nullptr, now);
			terms.leash_tiles = creature_template::chase_unlimited;
			terms.aggressor_id = caster->target_id;
			prey = victim_player != nullptr ? player_is_prey(*caster, *victim_player, terms)
			                                : creature_is_prey(*caster, *victim_npc, terms);
		}
		else
		{
			const game::combatant_identity victim = victim_player != nullptr
			                                            ? game::identity_of_player(victim_player->entity)
			                                            : game::identity_of_creature(victim_npc->entity);
			prey = game::compute_relationship(pending.caster_identity, victim) == game::relationship::enemy;
		}
		// A harm lands only on prey; a boon only on what it would not attack.
		return harms ? prey && !keeper : !prey;
	}

	void world_runtime::schedule_spell_cast(const cast_caster& caster, client_session* placing_player,
	                                        const spell_definition& spell, int aim_x, int aim_y,
	                                        std::uint32_t cast_id, std::string_view aim_note, double now)
	{
		namespace game = hb::shared::game;

		// The schedule, not the outcome: one application per (outcome, tile) stamped with its wire beat's
		// offset (spells.md 4.4a). The pending cast is self-contained, since the caster may change or leave.
		pending_cast pending;
		pending.cast_id = cast_id;
		pending.caster_id = caster.id;
		pending.kind = caster.kind;
		pending.target_rule = caster.target_rule;
		pending.map_id = caster.map_id;
		pending.spell = spell;
		pending.caster_stats = caster.stats;
		pending.caster_magic_damage_factor = caster.magic_damage_factor;
		pending.caster_identity = caster.identity;
		pending.safe_attack = caster.safe_attack;
		pending.force_held = caster.force_held;
		pending.aim_x = aim_x;
		pending.aim_y = aim_y;
		// Judged from where the caster stood at the resolve; read only by impact_line rows (HB-0883).
		const int aim_reach_tiles = game::chebyshev_distance(caster.tile.x, caster.tile.y, aim_x, aim_y);
		pending.impact_spares_caster = aim_reach_tiles > impact_caster_safe_aim_tiles;
		pending.started_at = now;

		// retarget_each_tick 0 locks the beats: every application is due at offset 0, reproducing the old
		// instant resolution exactly (4.4a). The wire beat keeps its real offset either way.
		const bool locked = !spell.retarget_each_tick;

		std::vector<hb::shared::game::tile_coord> tiles;
		// Per-tile data parallel to `tiles`: its offset / hit budget and whether it is impact or splash.
		std::vector<tile_source> tile_sources;
		// A multi-strike outcome's rolled strike points (spells.md 4.48), reused across outcomes.
		std::vector<strike_point> strikes;
		// The cast's one impact list (HB-0883), rolled at the first impact_line row and read by every one after it.
		std::vector<impact_point> impacts;
		bool impacts_rolled = false;
		bool impact_beats_drawn = false;
		int impacts_off_map = 0;
		std::vector<hb::shared::net::spell_beat> beats;
		// Drawn tiles by pack_tile_key: one drawn tile, one beat, whatever reaches it.
		std::unordered_set<std::uint32_t> beat_tiles;
		// Occupant per footprint tile (0 = nobody): the beat's anchor, and pending.anchored - the DAMAGE
		// footprint's record, so an undrawn outcome's victims do not log as walked-in (4.42).
		std::unordered_map<std::uint32_t, std::uint32_t> tile_anchors;
		// Footprints near an edge run off the map; every tile is bounds-checked before it becomes a beat.
		const hb::shared::game::map_data* cast_map = m_maps.map_of(caster.map_id);

		// The resolution record (debug only): one record per cast, emitted when the last beat lands, tile
		// sweep as counts and every victim spelled out with its reason or damage.
		std::string outcome_notes;
		int tiles_collected = 0;
		int tiles_off_map = 0;
		bool beats_truncated = false;
		// A ramped offset hit the u16 ceiling; said in the record rather than inferred from equal offsets.
		bool offsets_clamped = false;

		// The three things a tile is worth, each written once, so the picture and the damage cannot drift.

		// When a tile is due: Chebyshev distance from the CASTER times beat_step_ms (4.45), plus the strike's
		// roll stagger (2026-09-07); clamped to the wire's u16 and flagged in the record.
		auto beat_offset_of_tile = [&](int tile_x, int tile_y, int roll_index = 0, int strike_step_ms = 0)
		{
			const int reach =
				game::chebyshev_distance(caster.tile.x, caster.tile.y, tile_x, tile_y);
			const int ramped_ms = spell_travel_ms(spell, reach);
			return strike_beat_offset_ms(ramped_ms, roll_index, strike_step_ms, offsets_clamped);
		};

		// Who stands here at the resolve: a beat's ANCHOR, never a hit list (spells.md 4.32). Cached per tile,
		// and never added to pending.anchored, which only the damage footprint fills.
		auto occupant_of_tile = [&](std::uint32_t packed, int tile_x, int tile_y) -> std::uint32_t
		{
			if (const auto cached = tile_anchors.find(packed); cached != tile_anchors.end())
			{
				return cached->second;
			}
			const client_session* anchor_player = player_at(caster.map_id, tile_x, tile_y);
			const npc* anchor_npc =
				anchor_player == nullptr ? npc_at(caster.map_id, tile_x, tile_y) : nullptr;
			const std::uint32_t anchor_id = anchor_player != nullptr ? anchor_player->entity.id()
			                                : anchor_npc != nullptr  ? anchor_npc->entity.id()
			                                                         : 0;
			tile_anchors.emplace(packed, anchor_id);
			return anchor_id;
		};

		// The one place a beat is pushed; it enforces only the cap, which bounds the VISUAL. The callers own
		// de-duplication (emit_beat_on_tile shares one tile set across both drawing modes).
		auto push_beat = [&](int tile_x, int tile_y, int offset_ms, std::uint32_t anchor_id)
		{
			if (beats.size() >= hb::shared::net::max_spell_beats)
			{
				beats_truncated = true;
				return;
			}
			hb::shared::net::spell_beat beat;
			beat.tile_x = static_cast<std::uint16_t>(tile_x);
			beat.tile_y = static_cast<std::uint16_t>(tile_y);
			beat.offset_ms = static_cast<std::uint16_t>(offset_ms);
			beat.target_id = anchor_id;
			beats.push_back(beat);
		};
		auto emit_beat_on_tile = [&](std::uint32_t packed, int tile_x, int tile_y, int offset_ms,
		                             std::uint32_t anchor_id)
		{
			if (!beat_tiles.insert(packed).second)
			{
				return; // already drawn by an earlier outcome, in either mode
			}
			push_beat(tile_x, tile_y, offset_ms, anchor_id);
		};

		// A strike's beat is NOT de-duplicated (PM, 2026-09-07): the authored strike count is the sprite count,
		// and staggered strikes on one tile carry different offsets. It neither reads nor claims beat_tiles.
		auto emit_strike_beat = [&](int tile_x, int tile_y, int offset_ms, std::uint32_t anchor_id)
		{ push_beat(tile_x, tile_y, offset_ms, anchor_id); };

		// Weighted pick-one: one member per roll_group, resolved ONCE per cast before any tile is collected, so
		// a loser draws nothing. Weight 0 means never picked; spell_service warns at boot on an all-zero group.
		std::unordered_map<int, int> group_winner; // roll_group -> the winning spell_outcomes.id
		{
			std::map<int, int> group_weight; // ordered, so the log line reads in group order
			for (const spell_outcome_def& outcome : spell.outcomes)
			{
				if (outcome.roll_group != 0)
				{
					group_weight[outcome.roll_group] += std::max(0, outcome.roll_weight);
				}
			}
			for (const auto& [group, total] : group_weight)
			{
				if (total <= 0)
				{
					continue; // no member can be picked; every one of them is skipped below
				}
				// Only the ticket is random; the walk is a pure function the self-test drives exhaustively.
				const int winner = pick_roll_group_winner(spell.outcomes, group, m_roll.range(1, total));
				if (winner != 0)
				{
					group_winner[group] = winner;
				}
			}
		}

		for (std::size_t outcome_index = 0; outcome_index < spell.outcomes.size(); ++outcome_index)
		{
			const spell_outcome_def& outcome = spell.outcomes[outcome_index];
			if (outcome.roll_group != 0)
			{
				const auto winner = group_winner.find(outcome.roll_group);
				if (winner == group_winner.end() || winner->second != outcome.id)
				{
					if (!outcome_notes.empty())
					{
						outcome_notes += ", ";
					}
					outcome_notes += std::format("o{} {} NOT PICKED (group {})", outcome.ordinal,
					                             outcome_kind_name(outcome.kind), outcome.roll_group);
					continue;
				}
			}
			// Place a persistent ground field (ground_fields.md): no tiles and no beats - the cells stream as live
			// objects - so a field-only spell resolves with zero beats.
			if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::place_field)
			{
				// Not branched on (ground_fields.md 9): a zero-cell placement sends no notice after a passed cast;
				// place_ground_field logs it and the per-gate counts go in the note.
				// A field is placed by a player; a creature's cast places none (noted).
				std::string field_note = " SKIPPED - a creature caster places no field";
				if (placing_player != nullptr)
				{
					field_note.clear();
					place_ground_field(*placing_player, spell, outcome, aim_x, aim_y, cast_id, now, field_note);
				}
				if (!outcome_notes.empty())
				{
					outcome_notes += ", ";
				}
				outcome_notes += std::format("o{} place_field{}", outcome.ordinal, field_note);
				continue;
			}

			// Multi-strike (spells.md 4.48): rolled HERE only, the sole source for both beats and applications.
			// A single-strike outcome never enters this path.
			const bool multi_strike = is_multi_strike(outcome);
			// The loader refuses multi-strike here, so the two paths never meet (HB-0883).
			const bool impact_line =
				!multi_strike && static_cast<game::outcome_target>(outcome.target) == game::outcome_target::impact_line;
			// The ray's zone (God's Hand) is one beat at the end of the ray: every tile shares the aim's offset, and a
			// drawing row draws that one beat at the aim, whatever its authored mode (none still draws nothing).
			const bool ray_impact =
				!multi_strike && static_cast<game::outcome_target>(outcome.target) == game::outcome_target::ray_impact;
			const beat_draw_mode drawn_mode = ray_impact && outcome.beat_mode != beat_draw_mode::none
			                                      ? beat_draw_mode::single_at_aim
			                                      : outcome.beat_mode;
			strikes.clear();
			int strikes_off_map = 0;
			tiles.clear();
			tile_sources.clear();
			if (impact_line)
			{
				if (!impacts_rolled)
				{
					roll_impact_points(caster.tile, aim_x, aim_y, spell, cast_map, m_impact_roll, impacts,
					                   impacts_off_map, offsets_clamped);
					impacts_rolled = true;
				}
				collect_impact_footprint(impacts, outcome.radius, tiles, tile_sources);
			}
			else if (multi_strike)
			{
				roll_strike_points(caster.tile, outcome, aim_x, aim_y, cast_map, strikes, strikes_off_map);
				collect_strike_footprint(strikes, outcome.radius,
				                         multi_strike_anchor(caster.tile, outcome, aim_x, aim_y),
				                         outcome.scatter_radius, tiles, tile_sources);
			}
			else
			{
				// One strike, roll 0; the collector fills tile_sources since only it knows direct from splash.
				collect_outcome_tiles(caster.tile, spell, outcome, aim_x, aim_y, tiles, tile_sources);
			}
			tiles_collected += static_cast<int>(tiles.size());
			// Impact tiles, for the record: "9 tiles, 9 direct" on a radius-1 outcome means the split did not apply.
			const auto direct_tiles = std::count_if(tile_sources.begin(), tile_sources.end(),
			                                        [](const tile_source& source) { return source.direct; });

			// Beats drawn AHEAD of the tile sweep (volley, single_at_aim), so the cap cannot turn them away after a
			// wide per_tile outcome; per_tile draws inside the sweep.
			std::string aim_beat_note(beat_mode_note(drawn_mode));
			if (impact_line)
			{
				// One beat per impact, repeats kept, drawn ONCE per cast by the first drawing row (the client contract,
				// blizzard_impacts.md): every row shares the list, so a second drawing would double every shard.
				std::string_view drawn_note = " UNDRAWN";
				if (impact_beats_drawn)
				{
					drawn_note = " (drawn by an earlier row)";
				}
				else if (outcome.beat_mode != beat_draw_mode::none && cast_map != nullptr)
				{
					for (const impact_point& impact : impacts)
					{
						const std::uint32_t packed_impact = pack_tile_key(impact.tile.x, impact.tile.y);
						beat_tiles.insert(packed_impact);
						push_beat(impact.tile.x, impact.tile.y, impact.offset_ms,
						          occupant_of_tile(packed_impact, impact.tile.x, impact.tile.y));
					}
					impact_beats_drawn = true;
					drawn_note = std::string_view();
				}
				aim_beat_note = std::format(" | {} impacts (lead {} ms) at {}{} spares caster {} (aim {} tiles){}",
				                            impacts.size(), spell.impact_lead_ms, impact_list_note(impacts),
				                            impacts_off_map > 0 ? std::format(" ({} off-map)", impacts_off_map)
				                                                : std::string(),
				                            pending.impact_spares_caster ? 1 : 0, aim_reach_tiles, drawn_note);
			}
			else if (multi_strike)
			{
				// One beat per strike (PM, 2026-09-07; spells.md 4.48), staggered by the authored strike_step_ms.
				// Mode 0 draws nothing, mode 2 is ignored (logged), mode 3 is what this already does.
				std::string_view drawn_note = " UNDRAWN";
				if (outcome.beat_mode != beat_draw_mode::none && cast_map != nullptr)
				{
					for (const strike_point& strike : strikes)
					{
						// Two strikes on one tile are two beats: the stagger gives them different offsets.
						const std::uint32_t packed_strike = pack_tile_key(strike.tile.x, strike.tile.y);
						emit_strike_beat(strike.tile.x, strike.tile.y,
						                 beat_offset_of_tile(strike.tile.x, strike.tile.y, strike.roll_index,
						                                     outcome.strike_step_ms),
						                 occupant_of_tile(packed_strike, strike.tile.x, strike.tile.y));
					}
					drawn_note = outcome.beat_mode == beat_draw_mode::single_at_aim
					                 ? " (emits_beats 2 IGNORED - a volley is not one beat at the aim)"
					                 : std::string_view();
				}
				// Where the strikes landed, and the damage box max(scatter, splash), so a stacked hit is readable.
				aim_beat_note = std::format(" | {} strikes at {} scatter {} splash {} box {} step {} ms{}{}",
				                            strikes.size(), strike_list_note(strikes, outcome.strike_step_ms),
				                            outcome.scatter_radius, outcome.radius,
				                            strike_box_radius(outcome.scatter_radius, outcome.radius),
				                            outcome.strike_step_ms,
				                            strikes_off_map > 0
				                                ? std::format(" ({} off-map)", strikes_off_map)
				                                : std::string(),
				                            drawn_note);
			}
			else if (drawn_mode == beat_draw_mode::single_at_aim)
			{
				// Mode 2: one beat at the RESOLVED aim (spells.md 4.42), outside the tile loop since the aim may
				// not be in the footprint. Off-map draws nothing; an empty aim draws with anchor 0.
				if (cast_map == nullptr || !cast_map->in_bounds(aim_x, aim_y))
				{
					aim_beat_note = " ONE-BEAT-AT-AIM (aim off-map, nothing drawn)";
				}
				else
				{
					const std::uint32_t packed_aim = pack_tile_key(aim_x, aim_y);
					const int aim_offset_ms = beat_offset_of_tile(aim_x, aim_y);
					const std::uint32_t aim_anchor_id = occupant_of_tile(packed_aim, aim_x, aim_y);
					// Read before the emit: "already drawn" is fine, "lost to the cap" is a visual/damage mismatch.
					const bool aim_already_drawn = beat_tiles.find(packed_aim) != beat_tiles.end();
					const std::size_t beats_before = beats.size();
					emit_beat_on_tile(packed_aim, aim_x, aim_y, aim_offset_ms, aim_anchor_id);
					if (aim_already_drawn)
					{
						aim_beat_note = " ONE-BEAT-AT-AIM (aim already drawn)";
					}
					else if (beats.size() == beats_before)
					{
						aim_beat_note = " ONE-BEAT-AT-AIM (aim beat lost to the cap)";
					}
				}
			}

			// A corridor's pushed and distinct tile counts (PM, 2026-09-07): their ratio is the overlap that rolls
			// a spine target several times. Built for corridors only.
			std::string corridor_note;
			if (!multi_strike && static_cast<game::outcome_target>(outcome.target) ==
			                         game::outcome_target::line_caster_to_target)
			{
				std::unordered_set<std::uint32_t> distinct_tiles;
				distinct_tiles.reserve(tiles.size());
				for (const hb::shared::game::tile_coord& tile : tiles)
				{
					distinct_tiles.insert(pack_tile_key(tile.x, tile.y));
				}
				corridor_note = std::format(" | corridor steps {}..{} width {} splash {} -> {} distinct",
				                            std::max(1, spell.line_start_tiles), spell.line_length_tiles,
				                            std::max(0, spell.line_width_tiles), outcome.radius,
				                            distinct_tiles.size());
			}

			// The direct/splash split, on a damage outcome only (the one kind that reads it). Labelled splash_pct,
			// since "splash" alone already means spell_outcomes.radius in this line.
			const std::string splash_note =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage
					? std::format(" | splash_pct {} ({} of {} tiles direct)", outcome.splash_damage_pct,
					              direct_tiles, tiles.size())
					: std::string();

			if (!outcome_notes.empty())
			{
				outcome_notes += ", ";
			}
			// The drawing mode is stated, so "it did nothing" and "it drew once" are answerable here (4.42).
			outcome_notes += std::format("o{} {}/{} tiles {}{}{}{}{}", outcome.ordinal,
			                             outcome_kind_name(outcome.kind), outcome_target_name(outcome.target),
			                             tiles.size(), corridor_note, splash_note, aim_beat_note,
			                             outcome.roll_group != 0
			                                 ? std::format(" PICKED (group {})", outcome.roll_group)
			                                 : std::string());

			// Indexed: tiles and tile_sources are filled in lockstep, so one subscript reads both.
			for (std::size_t tile_index = 0; tile_index < tiles.size(); ++tile_index)
			{
				const hb::shared::game::tile_coord& tile = tiles[tile_index];
				const tile_source& source = tile_sources[tile_index];
				const int tile_roll = source.strike_index;
				if (cast_map == nullptr || !cast_map->in_bounds(tile.x, tile.y))
				{
					++tiles_off_map;
					continue;
				}
				// One offset for the beat and the application (4.4a): ramp by distance from the caster, plus the
				// strike's stagger, gated on multi_strike so a stray step on a single-strike row stays inert.
				// An impact's ring lands with its impact: the offset is the impact's, never the tile's own reach.
				// A ray zone lands all at once with the aim's own reach, the beat its single_at_aim draw carries.
				const int offset_ms =
					impact_line  ? impacts[static_cast<std::size_t>(tile_roll)].offset_ms
					: ray_impact ? beat_offset_of_tile(aim_x, aim_y)
					             : beat_offset_of_tile(tile.x, tile.y, tile_roll, multi_strike ? outcome.strike_step_ms : 0);
				const std::uint32_t packed = pack_tile_key(tile.x, tile.y);
				const std::uint32_t anchor_id = occupant_of_tile(packed, tile.x, tile.y);
				if (anchor_id != 0)
				{
					// The instant-resolution target set, for the record only: compared at retirement for walk-in/out.
					pending.anchored.insert(anchor_id);
				}

				// Per_tile draws every tile, direct_only only impact tiles; other modes skip without claiming the
				// tile. The DAMAGE does not follow the picture: every tile is scheduled below, whatever the mode.
				if (!multi_strike && !impact_line && beat_mode_draws_tile(drawn_mode, source.direct))
				{
					emit_beat_on_tile(packed, tile.x, tile.y, offset_ms, anchor_id);
				}

				// The application, for EVERY in-bounds tile: an empty tile may hold a creature when the beat lands.
				// Corridor overlaps are deliberate re-rolls (collect_line_tiles).
				scheduled_application application;
				application.outcome_index = outcome_index;
				application.tile_x = tile.x;
				application.tile_y = tile.y;
				application.offset_ms = locked ? 0 : offset_ms;
				// Which strike threw it, kept even when locked: the per-strike hit cap is about the projectile.
				application.strike_index = tile_roll;
				// Impact or splash, settled here: the footprint that could answer is gone by the beat.
				application.direct = source.direct;
				pending.applications.push_back(application);
			}
		}

		// Stable: ties keep outcome-ordinal order, so damage lands before a freeze on one tile.
		std::stable_sort(pending.applications.begin(), pending.applications.end(),
		                 [](const scheduled_application& left, const scheduled_application& right)
		                 { return left.offset_ms < right.offset_ms; });
		const int schedule_span_ms =
			pending.applications.empty() ? 0 : pending.applications.back().offset_ms;
		// aim_note carries the target resolution (spells.md 4.56).
		pending.schedule_note = std::format(
			"aim ({},{}) map '{}'{} | outcomes {} [{}] | tiles {} off-map {} | beats {}/{}{} | ramp {} ms/tile | "
			"schedule {} over {} ms{}{}",
			aim_x, aim_y, m_maps.label_of(caster.map_id), aim_note, spell.outcomes.size(), outcome_notes,
			tiles_collected, tiles_off_map, beats.size(), hb::shared::net::max_spell_beats,
			beats_truncated ? " CAP REACHED" : "", spell.beat_step_ms, pending.applications.size(),
			schedule_span_ms, offsets_clamped ? " OFFSET CEILING" : "",
			locked ? " LOCKED (retarget_each_tick 0)" : "");

		// One resolve broadcast carrying the whole beat schedule (spells.md 4.18), before the first beat lands.
		// Per-observer culling (4.24) is not implemented: every spell stays inside the render radius.
		hb::shared::net::spell_cast_resolved resolved;
		resolved.cast_id = cast_id;
		resolved.caster_id = caster.id;
		resolved.spell_id = static_cast<std::uint16_t>(spell.id);
		resolved.origin_x = static_cast<std::uint16_t>(std::max(0, caster.tile.x));
		resolved.origin_y = static_cast<std::uint16_t>(std::max(0, caster.tile.y));
		resolved.direction = caster.facing;
		// The RESOLVED aim (after 4.56), the same one that built the beats; the client anchors to it.
		resolved.aim_x = static_cast<std::uint16_t>(std::max(0, aim_x));
		resolved.aim_y = static_cast<std::uint16_t>(std::max(0, aim_y));
		resolved.beats = std::move(beats);
		// A player caster's complete worn set plays its visual on the successful cast (HB-0465); creatures wear none.
		if (const client_session* caster_session = find_session(caster.id); caster_session != nullptr)
		{
			resolved.set_bonus = static_cast<std::uint8_t>(worn_set_bonus(*caster_session).visual);
		}
		broadcast_to_observers_of(caster.id, resolved.serialize(), true);

		m_pending_casts.push_back(std::move(pending));
		if (locked)
		{
			// resolved now, before anything can move: the whole footprint is judged at the firing instant (from inside a
			// running pass, that pass reaches it later in the same poll: HB-0407)
			advance_pending_casts(now);
		}
	}

	double world_runtime::step_occupancy(int dest_x, int dest_y, int from_x, int from_y, double started,
	                                     double ends, int x, int y, double now)
	{
		namespace game = hb::shared::game;

		// p, progress through the step. A zero or elapsed window is SETTLED, the safe default; the server keeps
		// its own step clock because the client-side slide is render-only (entity.h:88).
		const double span = ends - started;
		const double progress = span > 0.0 ? std::clamp((now - started) / span, 0.0, 1.0) : 1.0;
		if (x == dest_x && y == dest_y)
		{
			// the tile being ENTERED - or simply STOOD ON, which is the same statement with p = 1
			return progress;
		}
		// The origin half of the straddle, guarded on the clock and on adjacency (a warp must not leave one).
		if (progress >= 1.0 || x != from_x || y != from_y)
		{
			return 0.0;
		}
		if (game::chebyshev_distance(from_x, from_y, dest_x, dest_y) != 1)
		{
			return 0.0;
		}
		// p + (1 - p) == 1: a graze is neither an exploit nor a double charge (spells.md 4.4b).
		return 1.0 - progress;
	}

	void world_runtime::collect_tile_occupants(std::int64_t map_id, int x, int y, double now,
	                                           std::vector<tile_occupancy>& occupants)
	{
		occupants.clear();
		for (client_session& client : m_clients)
		{
			if (!client.entered || client.dead || client.map_id != map_id)
			{
				continue;
			}
			const double share =
				step_occupancy(client.entity.tile_x(), client.entity.tile_y(), client.step_from_x,
				               client.step_from_y, client.last_move_seconds, client.settled_at_seconds, x, y, now);
			if (share > 0.0)
			{
				occupants.push_back(tile_occupancy{&client, nullptr, share});
			}
		}
		for (const std::uint32_t id : m_activity.roster_of(map_id))
		{
			npc* listed = find_npc(id);
			if (listed == nullptr || listed->dead)
			{
				continue;
			}
			npc& subject = *listed;
			// a creature's step is its GLIDE (step_interval), not the move cadence with its rest
			const double share = step_occupancy(subject.entity.tile_x(), subject.entity.tile_y(),
			                                    subject.step_from_x, subject.step_from_y,
			                                    subject.step_started_seconds,
			                                    subject.step_started_seconds + subject.step_interval, x, y, now);
			if (share > 0.0)
			{
				occupants.push_back(tile_occupancy{nullptr, &subject, share});
			}
		}
	}

	world_runtime::client_session* world_runtime::dead_player_at(std::int64_t map_id, int x, int y)
	{
		// The complement of player_at (every other caller wants the living). A corpse holds exactly one tile.
		for (client_session& session : m_clients)
		{
			if (session.entered && session.dead && session.map_id == map_id &&
			    session.entity.tile_x() == x && session.entity.tile_y() == y)
			{
				return &session;
			}
		}
		return nullptr;
	}
} // namespace hb::server
