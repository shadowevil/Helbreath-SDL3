#include "world_runtime.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0638: an invulnerable creature (a keeper, the beginner guide) is no target for harm of any kind. Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_invulnerable_target(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int knight_aresden_id = 102; // creatures.id of aresden_knight (migration 0063)
		constexpr int knight_elvine_id = 103;  // creatures.id of elvine_knight
		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 0x7F000151;
		constexpr std::int64_t player_character = 9151;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 151;
		constexpr std::uint32_t foe_guid = creature_guid_base + 152;
		constexpr int sturdy_hp = 100000; // outlives every blow below
		constexpr int area_radius = 1;     // the foe's tile and the keeper's beside it
		constexpr int blow = 25;           // a direct funnel blow, any harm at all
		constexpr int status_ms = 10000;
		constexpr int status_tick_ms = 1000;
		constexpr int status_magnitude = 1;
		constexpr std::uint8_t stance_combat = 1;
		constexpr double settle_seconds = 5.0; // past every beat of a cast and the swing's impact

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "invulnerable: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		// HB-0876: the city-hall knights are seeded invulnerable, so every refusal below covers them.
		const creature_template* aresden_knight = rig.creatures.template_of(knight_aresden_id);
		const creature_template* elvine_knight = rig.creatures.template_of(knight_elvine_id);
		check(aresden_knight != nullptr && aresden_knight->invulnerable && elvine_knight != nullptr &&
		          elvine_knight->invulnerable,
		      "invulnerable: both city-hall knights are seeded invulnerable");
		const spell_definition* missile = rig.spells.definition_of_name("magic_missile");
		const status_effect_definition* affliction = rig.spells.status_of_name("inhibited");
		check(missile != nullptr && affliction != nullptr && !affliction->positive,
		      "invulnerable: hb_world holds magic_missile and the 'inhibited' affliction, as seeded");
		if (missile == nullptr || affliction == nullptr)
		{
			return check.ok();
		}
		const auto damage_row = std::ranges::find(missile->outcomes, static_cast<int>(game::outcome_kind::damage),
		                                          &spell_outcome_def::kind);
		check(damage_row != missile->outcomes.end(), "invulnerable: magic_missile carries a damage outcome");
		if (damage_row == missile->outcomes.end())
		{
			return check.ok();
		}

		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const bool zone_allows = maps.damage_allowed(map_id) && field_map != nullptr &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x + 1, centre.y) &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x + 2, centre.y);
		check(zone_allows, "invulnerable: the test ground allows damage");
		if (!zone_allows)
		{
			return check.ok();
		}
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x,
		                                                    centre.y);
		npc keeper_row = self_test_creature(keeper_guid, map_id, centre.x + 1, centre.y);
		keeper_row.entity.set_faction(game::faction::neutral);
		keeper_row.entity.set_invulnerable(true);
		keeper_row.max_hp = sturdy_hp;
		keeper_row.current_hp = sturdy_hp;
		npc foe_row = self_test_creature(foe_guid, map_id, centre.x + 2, centre.y);
		foe_row.entity.set_faction(game::faction::enemy);
		foe_row.max_hp = sturdy_hp;
		foe_row.current_hp = sturdy_hp;
		sim.add_npc(std::move(keeper_row), 0.0);
		sim.add_npc(std::move(foe_row), 0.0);
		npc& keeper = *sim.find_npc(keeper_guid); // looked up after every add: add_npc may move the roster
		npc& foe = *sim.find_npc(foe_guid);

		double at = 1000.0;
		// Untouched: full health, no aggro, no affliction, and no spell_hit naming the keeper since `mark`.
		const auto untouched = [&](std::size_t mark)
		{
			bool hit_told = false;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::spell_hit> hit = net::spell_hit::deserialize(sent);
				hit_told = hit_told || (hit.has_value() && hit->target_id == keeper_guid);
			}
			return keeper.current_hp == sturdy_hp && keeper.target_id == 0 && keeper.statuses.empty() && !hit_told;
		};
		const auto cast_at = [&](const spell_definition& spell, game::tile_coord aim)
		{
			at += settle_seconds;
			sim.schedule_spell_cast(sim.player_cast_caster(player, false, true, false), &player, spell, aim.x, aim.y,
			                        sim.m_next_cast_id++, std::string_view(), at);
			sim.advance_pending_casts(at + settle_seconds);
		};

		// 1. Melee, Ctrl held and safe mode off: refused before any swing is queued.
		at += settle_seconds;
		std::size_t mark = player.conn.queued_bytes().size();
		net::attack_request request;
		request.target_id = keeper_guid;
		request.attack_type = attack_type_basic;
		request.stance = stance_combat;
		request.attack_modes = net::pack_attack_modes(false, true);
		sim.handle_attack(player, request, at);
		sim.resolve_pending_swings(at + settle_seconds);
		check(untouched(mark), "invulnerable: a Ctrl-forced swing is refused - no damage, no aggro");

		// 1b. The funnel backstop: a blow that reaches the health path anyway lands nowhere.
		const health_outcome direct = sim.apply_health_delta(keeper, -blow, struck_by(player), nullptr, at);
		check(direct.damage == 0 && !direct.killed && !direct.evaded && untouched(mark),
		      std::format("invulnerable: a {} blow at the funnel lands as nothing (dealt {})", blow, direct.damage));

		// 2. The staff bolt (HB-0630), fired at the keeper with Ctrl held.
		mark = player.conn.queued_bytes().size();
		at += settle_seconds;
		sim.fire_on_attack_cast(player, *missile, 0, keeper.entity, false, true, at);
		sim.advance_pending_casts(at + settle_seconds);
		check(untouched(mark), "invulnerable: a staff bolt at the keeper strikes nothing and is not announced");

		// 3. A single-target spell of a non-offensive category: no permission is asked, the target gate still refuses.
		spell_definition single = *missile;
		single.category = static_cast<int>(game::spell_category::support);
		mark = player.conn.queued_bytes().size();
		cast_at(single, {keeper.entity.tile_x(), keeper.entity.tile_y()});
		check(untouched(mark), "invulnerable: a harmful single-target spell of any category skips the keeper");

		// 4. An area spell over the foe and the keeper: the foe is struck, the keeper skipped.
		spell_definition area = *missile;
		spell_outcome_def outcome = *damage_row;
		outcome.target = static_cast<int>(game::outcome_target::area_around_target);
		outcome.radius = area_radius;
		outcome.chance_pct = outcome_chance_certain_pct;
		area.outcomes = {outcome};
		area.max_hits_per_target_per_tick = 0;
		area.max_hits_per_target_total = 0;
		mark = player.conn.queued_bytes().size();
		cast_at(area, {foe.entity.tile_x(), foe.entity.tile_y()});
		check(foe.current_hp < sturdy_hp && untouched(mark),
		      std::format("invulnerable: an area spell strikes the foe beside the keeper ({} taken) and skips her",
		                  sturdy_hp - foe.current_hp));

		// 5. A harmful status by any route is refused at the one apply point.
		check(!sim.apply_status(carrier_of(keeper), keeper.statuses, *affliction, status_magnitude, status_ms,
		                        status_tick_ms, status_source{}, at) &&
		          keeper.statuses.empty(),
		      "invulnerable: an affliction never lands on the keeper");

		// 6. No creature makes her prey, even named as the one that struck first.
		prey_terms terms = sim.prey_terms_of(foe, nullptr, at);
		terms.leash_tiles = creature_template::chase_unlimited;
		terms.aggressor_id = keeper_guid;
		check(!sim.creature_is_prey(foe, keeper, terms), "invulnerable: a hostile creature never picks her as prey");

		// 7. A creature swing that reaches the health backstop anyway still closes, as a miss with no number.
		constexpr int melee_reach = 1;
		at += settle_seconds;
		mark = player.conn.queued_bytes().size();
		player.known_ids.push_back(foe_guid); // the player watches the fight, so its resolution reaches it
		creature_victim struck;
		struck.creature = &keeper;
		sim.creature_strike(foe, struck, at, melee_reach, attack_type_basic, false);
		sim.resolve_pending_swings(at + settle_seconds);
		const std::vector<net::swing_resolution> seen = self_test_swing_resolutions(player, mark);
		const bool closed_as_miss = std::ranges::any_of(
			seen, [](const net::swing_resolution& r)
			{
				return r.attacker_id == foe_guid && r.target_id == keeper_guid &&
				       r.outcome == net::swing_outcome::missed && r.damage == 0;
			});
		check(closed_as_miss && !sim.m_pending_swings.contains(foe_guid) && untouched(mark),
		      std::format("invulnerable: a creature swing refused at the backstop resolves as a miss ({} resolution(s))",
		                  seen.size()));
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
