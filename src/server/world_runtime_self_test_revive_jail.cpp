#include "world_runtime.h"

#include "shared/util/self_test.h"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0767: where a revive lands (the 1999 rule without its level split) and the jail lock. Debug builds only.
// Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_revive_jail(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t first_object_id = 0x7F000767;
		constexpr std::int64_t first_character = 9767;
		constexpr double start_seconds = 1000.0;
		constexpr double just_before_release = 1.0; // seconds short of the term's end
		constexpr double just_after_release = 1.0;  // seconds past the term's end
		constexpr std::size_t session_count = 16;

		self_test_rig rig(world, maps);
		check(rig.loaded, "revive jail: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;

		const auto identity_of = [&maps](std::string_view name) -> std::optional<map_identity>
		{
			const std::optional<std::int64_t> id = maps.id_of(name);
			if (!id.has_value() || !maps.is_active(*id) || maps.spawn_points_of(*id).empty())
			{
				return std::nullopt;
			}
			return map_identity{*id, std::string(name)};
		};
		const std::optional<map_identity> aresden_city = identity_of(game::aresden_home_map_name);
		const std::optional<map_identity> elvine_city = identity_of(game::elvine_home_map_name);
		const std::optional<map_identity> aresden_hall = identity_of(game::aresden_revival_map_name);
		const std::optional<map_identity> elvine_hall = identity_of(game::elvine_revival_map_name);
		const std::optional<map_identity> aresden_jail = identity_of(game::aresden_jail_map_name);
		const std::optional<map_identity> elvine_jail = identity_of(game::elvine_jail_map_name);
		const std::optional<map_identity> start = identity_of(game::starting_map_name);
		const bool ready = aresden_city && elvine_city && aresden_hall && elvine_hall && aresden_jail && elvine_jail &&
		                   start;
		check(ready, "revive jail: both cities, both halls of rebirth, both jails and the start map are loaded with an "
		             "initial point (layout instances included)");
		if (!ready)
		{
			return check.ok();
		}

		sim.m_clients.reserve(session_count); // sessions are held by reference below
		std::uint32_t serial = 0;
		sim.m_now_seconds = start_seconds;
		// A player of `affiliation` standing on `where` at its initial point, then killed and revived.
		const auto die_and_revive = [&](game::faction affiliation, const map_identity& where) -> client_session&
		{
			const spawn_point point = maps.spawn_points_of(where.id).front();
			client_session& player = sim.self_test_enter_player(first_object_id + serial, first_character + serial,
			                                                    where, point.x, point.y);
			++serial;
			player.entity.set_faction(affiliation);
			sim.kill_player(player, start_seconds);
			sim.revive_player(player, start_seconds);
			return player;
		};

		// 1. Aligned players revive in their Hall of Rebirth, wherever they died that is not the enemy city.
		client_session& aresden_home_death = die_and_revive(game::faction::aresden, *aresden_city);
		check(!aresden_home_death.dead && aresden_home_death.map_id == aresden_hall->id &&
		          !sim.jail_locked(aresden_home_death),
		      "revive jail: an Aresden citizen who died in Aresden revives in the Aresden Hall of Rebirth, unlocked");
		client_session& elvine_home_death = die_and_revive(game::faction::elvine, *elvine_city);
		check(elvine_home_death.map_id == elvine_hall->id && !sim.jail_locked(elvine_home_death),
		      "revive jail: an Elvine citizen who died in Elvine revives in the Elvine Hall of Rebirth, unlocked");
		client_session& elsewhere = die_and_revive(game::faction::aresden, *start);
		check(elsewhere.map_id == aresden_hall->id && !sim.jail_locked(elsewhere),
		      "revive jail: an Aresden citizen who died in the field revives in the Hall of Rebirth (no level split)");

		// 2. Death on the ENEMY city map: that faction's jail, locked.
		client_session& aresden_in_elvine = die_and_revive(game::faction::aresden, *elvine_city);
		check(aresden_in_elvine.map_id == elvine_jail->id && sim.jail_locked(aresden_in_elvine),
		      "revive jail: an Aresden citizen who died in Elvine's city revives in the Elvine jail, locked");
		client_session& elvine_in_aresden = die_and_revive(game::faction::elvine, *aresden_city);
		check(elvine_in_aresden.map_id == aresden_jail->id && sim.jail_locked(elvine_in_aresden),
		      "revive jail: an Elvine citizen who died in Aresden's city revives in the Aresden jail, locked");

		// 3. A traveler keeps reviving at the start map, even on a faction city.
		client_session& traveler = die_and_revive(game::faction::traveler, *elvine_city);
		check(traveler.map_id == start->id && !sim.jail_locked(traveler),
		      "revive jail: a traveler who died in a city revives at the start map, unlocked");

		// 4. A pad is refused while locked, with the map_locked notice, and the player stays.
		const std::size_t mark = aresden_in_elvine.conn.queued_bytes().size();
		map_teleport pad{};
		pad.dest_map_id = start->id;
		pad.dest_x = game::position_use_initial_point;
		pad.dest_y = game::position_use_initial_point;
		pad.x = aresden_in_elvine.entity.tile_x();
		pad.y = aresden_in_elvine.entity.tile_y();
		check(!sim.teleport_allowed(aresden_in_elvine, pad), "revive jail: teleport_allowed refuses a locked prisoner");
		aresden_in_elvine.teleport_pending = true;
		aresden_in_elvine.pending_teleport = pad;
		aresden_in_elvine.teleport_resolve_seconds = 0.0;
		sim.resolve_pending_teleports(start_seconds);
		bool told = false;
		for (const net::message& sent : self_test_queued_messages(aresden_in_elvine, mark))
		{
			if (const auto notice = net::action_notice::deserialize(sent); notice.has_value())
			{
				told = told || static_cast<net::notice_code>(notice->code) == net::notice_code::map_locked;
			}
		}
		check(told && aresden_in_elvine.map_id == elvine_jail->id,
		      "revive jail: a pad inside the jail answers map_locked and the prisoner stays");

		// 5. The lock is three minutes: still held just before, free just after, and then the pad works.
		sim.m_now_seconds = start_seconds + jail_lock_seconds - just_before_release;
		check(sim.jail_locked(aresden_in_elvine), "revive jail: still locked just before the term ends");
		sim.m_now_seconds = start_seconds + jail_lock_seconds + just_after_release;
		check(!sim.jail_locked(aresden_in_elvine) && sim.teleport_allowed(aresden_in_elvine, pad),
		      "revive jail: the lock expires after the term and the pad is allowed again");
		// The poll notices the end: the row goes and the player alone hears jail_status {5, releasing}; no warp yet.
		const auto collect_statuses = [&](client_session& who)
		{
			std::vector<net::jail_status> found;
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				if (const auto status = net::jail_status::deserialize(sent); status.has_value())
				{
					found.push_back(*status);
				}
			}
			return found;
		};
		sim.update_jail_locks();
		std::vector<net::jail_status> statuses = collect_statuses(aresden_in_elvine);
		check(!statuses.empty() && statuses.back().phase == net::jail_status::phase_releasing &&
		          statuses.back().remaining_seconds == static_cast<std::uint32_t>(jail_release_countdown_seconds) &&
		          aresden_in_elvine.jail_locked_until == 0.0 && aresden_in_elvine.map_id == elvine_jail->id,
		      "revive jail: the end of the term tells the player jail_status {5, releasing} and holds them for the countdown");
		// Still in the jail just before the countdown ends, in their home town just after it.
		sim.m_now_seconds += jail_release_countdown_seconds - just_before_release;
		sim.update_jail_locks();
		check(aresden_in_elvine.map_id == elvine_jail->id, "revive jail: the release waits out its countdown");
		sim.m_now_seconds += just_before_release + just_after_release;
		sim.update_jail_locks();
		check(aresden_in_elvine.map_id == aresden_city->id,
		      "revive jail: after the countdown an Aresden prisoner is warped to Aresden's city (the Recall destination)");
		statuses = collect_statuses(aresden_in_elvine);
		check(!statuses.empty() && statuses.back().phase == net::jail_status::phase_locked &&
		          statuses.back().remaining_seconds == 0 && aresden_in_elvine.jail_release_at == 0.0,
		      "revive jail: the warp home hides the label (jail_status {0, 0})");
		check(jail_lock_seconds == 180.0, "revive jail: the term is 1999's three minutes");

		// 5b. A jail is a no-damage map (data: maps.damage_allowed = 0), creatures included.
		check(!maps.damage_allowed(aresden_jail->id) && !maps.damage_allowed(elvine_jail->id),
		      "revive jail: both jails are no-damage maps (maps.damage_allowed = 0)");
		sim.m_now_seconds = start_seconds; // the first prisoners' terms are over; a fresh one starts here
		client_session& guarded = die_and_revive(game::faction::aresden, *elvine_city);
		const int guarded_hp = guarded.current_hp;
		constexpr std::uint32_t jailer_ucid = creature_ucid_base + 767;
		constexpr int melee_reach = 1;
		constexpr double settle_seconds = 5.0;
		npc jailer = self_test_creature(jailer_ucid, guarded.map_id, guarded.entity.tile_x() + 1,
		                                guarded.entity.tile_y());
		jailer.entity.set_faction(game::faction::enemy);
		sim.add_npc(std::move(jailer), sim.m_now_seconds);
		npc& foe = *sim.find_npc(jailer_ucid);
		creature_victim struck;
		struck.player = &guarded;
		sim.creature_strike(foe, struck, sim.m_now_seconds, melee_reach, attack_type_basic, false);
		sim.resolve_pending_swings(sim.m_now_seconds + settle_seconds);
		check(guarded.current_hp == guarded_hp && sim.m_pending_swings.find(jailer_ucid) == sim.m_pending_swings.end(),
		      "revive jail: a creature cannot strike a prisoner on a no-damage jail map");

		// 5b2. The other sources: a creature's spell beat, a creature-placed field and a poison tick all land 0.
		const status_effect_definition* poison = rig.spells.status_of_name("poison");
		check(poison != nullptr && poison->default_tick_ms > 0, "revive jail: hb_world holds a periodic poison");
		if (poison != nullptr && poison->default_tick_ms > 0)
		{
			constexpr int blow = 7;
			constexpr std::uint32_t absent_caster = creature_ucid_base + 768; // no such creature: a caster already reaped
			constexpr std::uint32_t beat_cast_id = 9768;
			constexpr std::uint32_t test_field_id = 9769;
			constexpr int poison_magnitude = 5;
			constexpr double poison_seconds = 30.0;
			double at = sim.m_now_seconds;
			spell_outcome_def burst;
			burst.ordinal = 1;
			burst.kind = static_cast<int>(game::outcome_kind::damage);
			burst.magnitude_min = blow;
			burst.magnitude_max = blow;
			pending_cast beat_cast;
			beat_cast.cast_id = beat_cast_id;
			beat_cast.caster_id = absent_caster;
			beat_cast.kind = caster_kind::creature;
			beat_cast.target_rule = cast_target_rule::everyone;
			beat_cast.map_id = guarded.map_id;
			beat_cast.spell.category = static_cast<int>(game::spell_category::offensive);
			beat_cast.spell.outcomes.push_back(burst);
			scheduled_application on_prisoner;
			on_prisoner.tile_x = guarded.entity.tile_x();
			on_prisoner.tile_y = guarded.entity.tile_y();
			ground_field field;
			field.field_id = test_field_id;
			field.caster_id = absent_caster;
			field.map_id = guarded.map_id;
			std::string field_notes;
			int notes_kept = 0;
			int notes_dropped = 0;
			const std::string field_label = "revive jail field";
			const int hp_before = guarded.current_hp;
			sim.apply_spell_beat(beat_cast, on_prisoner, nullptr, at);
			const int after_spell = guarded.current_hp;
			sim.resolve_field_damage_outcome(field, nullptr, &guarded, nullptr, guarded.entity.id(), true, field_label,
			                                 burst, false, at, field_notes, notes_kept, notes_dropped);
			const int after_field = guarded.current_hp;
			guarded.statuses.clear();
			const double poison_tick = status_tick_seconds_of(poison->default_tick_ms);
			guarded.statuses.push_back(fresh_active_status(poison->id, poison_magnitude, at + poison_seconds,
			                                               poison_tick, status_source{}, at));
			at += poison_tick + just_after_release;
			sim.tick_status_effects(at);
			guarded.statuses.clear();
			check(after_spell == hp_before && after_field == hp_before && guarded.current_hp == hp_before,
			      std::format("revive jail: a creature spell, a field and a poison tick leave the prisoner's hp "
			                  "unchanged ({} -> {} -> {} -> {})",
			                  hp_before, after_spell, after_field, guarded.current_hp));
		}

		// 5c. Backstop: a prisoner who dies anyway wakes in the SAME jail, the time left unchanged.
		const double before_death = sim.jail_remaining_seconds(guarded);
		sim.kill_player(guarded, sim.m_now_seconds);
		sim.revive_player(guarded, sim.m_now_seconds);
		const double after_revive = sim.jail_remaining_seconds(guarded);
		check(!guarded.dead && guarded.map_id == elvine_jail->id && sim.jail_locked(guarded) &&
		          after_revive > before_death - just_after_release && after_revive < before_death + just_after_release,
		      std::format("revive jail: a prisoner who dies revives in the same jail with the time unchanged "
		                  "({:.1f} -> {:.1f})", before_death, after_revive));

		// 6. A relog keeps the remaining time: the sentence counts down only while online (1999), so the stored
		// remaining seconds restore as they were, however long the character stayed away.
		constexpr double served_seconds = 60.0;
		constexpr double away_seconds = 3600.0;
		sim.m_now_seconds = start_seconds;
		client_session& prisoner = die_and_revive(game::faction::aresden, *elvine_city);
		sim.m_now_seconds = start_seconds + served_seconds;
		const double remaining = sim.jail_remaining_seconds(prisoner);
		check(remaining > jail_lock_seconds - served_seconds - just_after_release &&
		          remaining < jail_lock_seconds - served_seconds + just_after_release,
		      std::format("revive jail: after 60 s online about 120 s remain (got {:.1f})", remaining));
		const spawn_point jail_point = maps.spawn_points_of(elvine_jail->id).front();
		client_session& relogged = sim.self_test_enter_player(first_object_id + serial, first_character + serial,
		                                                     *elvine_jail, jail_point.x, jail_point.y);
		++serial;
		check(!sim.jail_locked(relogged), "revive jail: a session with no stored sentence is free");
		sim.m_now_seconds += away_seconds;
		sim.restore_jail_lock(relogged, remaining, elvine_jail->id);
		const double restored = sim.jail_remaining_seconds(relogged);
		check(sim.jail_locked(relogged) && restored > remaining - just_after_release &&
		          restored < remaining + just_after_release,
		      "revive jail: a relog restores the stored remaining time, not a fresh term and not the hour away");
		// 7. Periodic check: a prisoner moved off the jail map (a GM warp) is returned, lock and time unchanged; a
		// player in the release countdown is exempt.
		map_teleport gm_warp{};
		gm_warp.dest_map_id = start->id;
		gm_warp.dest_x = game::position_use_initial_point;
		gm_warp.dest_y = game::position_use_initial_point;
		check(sim.perform_warp(relogged, gm_warp) && relogged.map_id == start->id,
		      "revive jail: a GM warp moves a prisoner off the jail map");
		const double kept = sim.jail_remaining_seconds(relogged);
		const std::size_t return_mark = relogged.conn.queued_bytes().size();
		sim.m_next_jail_return_check = 0.0;
		sim.update_jail_locks();
		check(relogged.map_id == elvine_jail->id && sim.jail_locked(relogged) &&
		          sim.jail_remaining_seconds(relogged) > kept - just_after_release,
		      "revive jail: the next periodic check returns the off-map prisoner to the jail with the time unchanged");
		bool resent = false;
		for (const net::message& sent : self_test_queued_messages(relogged, return_mark))
		{
			if (const auto status = net::jail_status::deserialize(sent); status.has_value())
			{
				resent = status->phase == net::jail_status::phase_locked && status->remaining_seconds > 0;
			}
		}
		check(resent, "revive jail: the return re-sends the timer, since the client hid it on leaving the jail map");
		sim.begin_jail_release(relogged);
		sim.perform_warp(relogged, gm_warp);
		sim.m_next_jail_return_check = 0.0;
		sim.update_jail_locks();
		check(relogged.map_id == start->id, "revive jail: a player in the release countdown is not sent back");
		// 8. place_entry: a position saved on a jail map with no live sentence goes to the home town; a live sentence
		// saved off the jail map goes into that jail.
		const auto stored_at = [&](std::int64_t map_id, game::faction affiliation) -> stored_character
		{
			stored_character stored;
			stored.row.faction = static_cast<std::int64_t>(affiliation);
			const spawn_point point = maps.spawn_points_of(map_id).front();
			stored.position = stored_position{map_id, point.x, point.y, game::default_spawn_direction};
			return stored;
		};
		const stored_character stranded = stored_at(elvine_jail->id, game::faction::elvine);
		const std::optional<entry_placement> stranded_at = sim.place_entry(stranded, "stranded");
		check(stranded_at.has_value() && stranded_at->map_id == elvine_city->id,
		      "revive jail: a login saved on a jail map with no sentence row lands in the home town");
		stored_character spent = stranded;
		spent.jail = stored_jail{elvine_jail->id, 0};
		const std::optional<entry_placement> spent_at = sim.place_entry(spent, "spent");
		check(spent_at.has_value() && spent_at->map_id == elvine_city->id,
		      "revive jail: a spent sentence row does not keep the player in the jail");
		stored_character escaped = stored_at(start->id, game::faction::aresden);
		escaped.jail = stored_jail{elvine_jail->id, static_cast<std::int64_t>(jail_lock_seconds)};
		const std::optional<entry_placement> escaped_at = sim.place_entry(escaped, "escaped");
		check(escaped_at.has_value() && escaped_at->map_id == elvine_jail->id,
		      "revive jail: a live sentence saved off the jail map is placed in its jail");
		stored_character kept_inside = stored_at(elvine_jail->id, game::faction::aresden);
		kept_inside.jail = stored_jail{elvine_jail->id, static_cast<std::int64_t>(jail_lock_seconds)};
		const std::optional<entry_placement> kept_at = sim.place_entry(kept_inside, "kept");
		check(kept_at.has_value() && kept_at->map_id == elvine_jail->id,
		      "revive jail: a live sentence saved in its jail stays there");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
