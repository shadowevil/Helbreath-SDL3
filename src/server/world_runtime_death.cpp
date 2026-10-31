#include "world_runtime.h"

#include "shared/game/spawn.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The world runtime's player death: kill, revive, recall and resurrection.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	void world_runtime::kill_player(client_session& session, double now)
	{
		namespace game = hb::shared::game;
		// HB-0724 backstop: the health funnel never kills a player in god mode, so a death arriving here took a path
		// around it. Refused and named; the player keeps at least 1 hp.
		if (in_god_mode(session))
		{
			if (session.dead)
			{
				return; // already a corpse (it died before god mode went on): nothing to refuse or raise
			}
			constexpr int living_floor_hp = 1; // the least a living player holds
			log::error("kill_player: '{}' ({}) is in god mode - a death bypassed the health funnel; refused",
			           session.name, session.entity.id());
			session.current_hp = std::max(session.current_hp, living_floor_hp);
			broadcast_entity_hp(session);
			return;
		}
		// Dead where it fell until a revive or a disconnect; the pose goes to dying for later observers.
		session.dead = true;
		sync_tile(session); // a corpse holds no tile
		session.pet_stale = true; // the pet goes with the death and returns with the revive
		session.current_hp = 0;
		session.teleport_pending = false; // a pending teleport is void once dead
		session.moving_streamed = false;  // no stop for the last step: the corpse holds the dying pose instead
		// The cast (with its notice, 4.35f) and the statuses end before the broadcast below; only statuses
		// flagged persists_through_death survive (spells.md 4.79). The one place a player's death sheds them.
		cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, now);
		cancel_pending_swing(session.entity.id()); // the dead land no blow (HB-0637)
		interrupt_fishing(session);                // nor fish (HB-0715)
		interrupt_gathering(session);              // nor pick herbs (HB-0815)
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::player_state, true);
		if (end_statuses_at_death(carrier_of(session), session.statuses))
		{
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}
		session.entity.start_action(game::entity_action::dying);
		// The criminal counter's only decay, one count per death as in 1999 (see decisions/server-tuning.md);
		// applied before the broadcast so one message carries the death and the count.
		if (m_combat.criminal.decay_on_death && session.entity.is_criminal())
		{
			session.entity.set_criminal_count(session.entity.get_criminal_count() - 1);
			log::info("player {} ({}) died a criminal - count now {}", session.entity.id(), session.name,
			          session.entity.get_criminal_count());
			// Banked now, like the brand: a crash must not reinstate a count already paid for.
			save_player(session);
		}
		// To every observer: the killing blow only reached those who could see the attacker.
		broadcast_status(session);
		log::info("player {} ({}) was killed and awaits revive", session.entity.id(), session.name);
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::handle_debug_kill(client_session& session, const hb::shared::net::debug_kill_request&,
	                                      double now)
	{
		if (session.dead)
		{
			return; // a corpse asking to die again is ignored
		}
		// Debug death on request, through the same health path as a real blow; no attacker, so no swing plays.
		constexpr std::uint32_t attacker_none = 0;
		constexpr std::uint8_t flag_yes = 1; // attack_event's hit flag (killed is stamped by the health path)

		const int damage = session.current_hp; // the blow takes exactly what is left, so the number adds up

		hb::shared::net::attack_event event;
		event.attacker_id = attacker_none;
		event.target_id = session.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = flag_yes;

		// Logged, or a death with nothing nearby is unexplainable.
		log::debug("testing kill honoured for player {} ('{}') on request - no attacker, {} hp removed",
		           session.entity.id(), session.name, damage);
		apply_health_delta(session, -damage, health_source{}, &event, now, damage_delivery::other);
	}
#endif

	std::int64_t world_runtime::home_map_for(hb::shared::game::faction affiliation) const
	{
		namespace game = hb::shared::game;
		// The faction-home town; a traveler (and any non-town faction), or an unloaded home map, gets the start map.
		std::int64_t home_map = m_starting_map_id;
		switch (affiliation)
		{
		case game::faction::aresden:
			home_map = m_aresden_home_map_id;
			break;
		case game::faction::elvine:
			home_map = m_elvine_home_map_id;
			break;
		case game::faction::traveler:
		case game::faction::neutral:
		case game::faction::enemy:
		default:
			break;
		}
		if (!m_maps.is_active(home_map))
		{
			home_map = m_starting_map_id;
		}
		return home_map;
	}

	world_runtime::revive_target world_runtime::revive_target_for(const client_session& session) const
	{
		namespace game = hb::shared::game;
		// HB-0767, the 1999 rule minus its level split (user, 2026-10-28): a citizen who died on the ENEMY city map
		// goes to that faction's jail; any other citizen to their Hall of Rebirth; the rest to the start map. A map
		// that is not loaded falls through to the next choice. Crusade lock-out timers (1999 m_iDeadPenaltyTime)
		// would be decided here; none for now.
		std::int64_t jail_map = no_map_id;
		std::int64_t revival_map = no_map_id;
		switch (session.entity.get_faction())
		{
		case game::faction::aresden:
			jail_map = session.map_id == m_elvine_home_map_id ? m_elvine_jail_map_id : no_map_id;
			revival_map = m_aresden_revival_map_id;
			break;
		case game::faction::elvine:
			jail_map = session.map_id == m_aresden_home_map_id ? m_aresden_jail_map_id : no_map_id;
			revival_map = m_elvine_revival_map_id;
			break;
		case game::faction::traveler:
		case game::faction::neutral:
		case game::faction::enemy:
		default:
			break;
		}
		revive_target target;
		target.teleport.dest_x = game::position_use_initial_point;
		target.teleport.dest_y = game::position_use_initial_point;
		if (jail_locked(session))
		{
			// HB-0767 fallback: a prisoner who dies anyway (a jail is a no-damage map, so this is a backstop) wakes
			// in the same jail with the time left unchanged; revive_player only starts a lock when none runs.
			target.teleport.dest_map_id = session.jail_map_id;
			target.jail = true;
			return target;
		}
		if (jail_map != no_map_id && m_maps.is_active(jail_map))
		{
			target.teleport.dest_map_id = jail_map;
			target.jail = true;
		}
		else if (revival_map != no_map_id && m_maps.is_active(revival_map))
		{
			target.teleport.dest_map_id = revival_map;
		}
		else
		{
			target.teleport.dest_map_id = m_starting_map_id; // a traveler, or the hall is not loaded
		}
		return target;
	}

	bool world_runtime::is_jail_map(std::int64_t map_id) const
	{
		return map_id != no_map_id && (map_id == m_aresden_jail_map_id || map_id == m_elvine_jail_map_id);
	}

	bool world_runtime::jail_locked(const client_session& session) const
	{
		// Lazy expiry: the lock is a deadline, so it runs out by comparison and needs no timer tick. It holds the
		// player wherever they stand: off the jail map they are sent back by update_jail_locks.
		return session.jail_locked_until > m_now_seconds && is_jail_map(session.jail_map_id);
	}

	double world_runtime::jail_remaining_seconds(const client_session& session) const
	{
		return jail_locked(session) ? session.jail_locked_until - m_now_seconds : 0.0;
	}

	void world_runtime::restore_jail_lock(client_session& session, double remaining, std::int64_t jail_map)
	{
		session.jail_locked_until = m_now_seconds + remaining;
		session.jail_map_id = jail_map;
	}

	void world_runtime::send_jail_status(client_session& session)
	{
		if (!jail_locked(session))
		{
			return;
		}
		hb::shared::net::jail_status status;
		status.remaining_seconds = static_cast<std::uint32_t>(std::ceil(jail_remaining_seconds(session)));
		session.conn.queue_message(status.serialize());
	}

	void world_runtime::release_jail(client_session& session)
	{
		const bool was_held = session.jail_locked_until > 0.0 || session.jail_release_at > 0.0;
		session.jail_locked_until = 0.0;
		session.jail_release_at = 0.0;
		if (session.character_id != 0)
		{
			write_unit unit = atomic_unit(unit_player_save);
			unit.ops.push_back(jail_row_remove(session.character_id));
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		if (was_held)
		{
			session.conn.queue_message(hb::shared::net::jail_status{}.serialize()); // 0 = released
			log::info("player {} ({}) is released from jail", session.entity.id(), session.name);
		}
	}

	void world_runtime::begin_jail_release(client_session& session)
	{
		session.jail_locked_until = 0.0;
		session.jail_release_at = m_now_seconds + jail_release_countdown_seconds;
		if (session.character_id != 0)
		{
			write_unit unit = atomic_unit(unit_player_save);
			unit.ops.push_back(jail_row_remove(session.character_id));
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		hb::shared::net::jail_status status;
		status.remaining_seconds = static_cast<std::uint32_t>(jail_release_countdown_seconds);
		status.phase = hb::shared::net::jail_status::phase_releasing;
		session.conn.queue_message(status.serialize());
		log::info("player {} ({}) served the sentence - leaving jail in {:.0f}s", session.entity.id(), session.name,
		          jail_release_countdown_seconds);
	}

	void world_runtime::return_to_jail(client_session& session)
	{
		map_teleport dest{};
		dest.dest_map_id = session.jail_map_id;
		dest.dest_x = hb::shared::game::position_use_initial_point;
		dest.dest_y = hb::shared::game::position_use_initial_point;
		if (perform_warp(session, dest))
		{
			send_jail_status(session); // the client hid the label on leaving the jail map: restart its countdown
			log::info("player {} ({}) was off their jail map - returned to '{}'", session.entity.id(), session.name,
			          m_maps.label_of(session.jail_map_id));
		}
		else if (!session.jail_return_failed)
		{
			session.jail_return_failed = true; // once per sentence, not every check
			log::error("jail return: jail spawn for player {} ('{}') did not resolve on '{}'", session.entity.id(),
			           session.name, m_maps.label_of(session.jail_map_id));
		}
	}

	void world_runtime::update_jail_locks()
	{
		const bool sweep = m_now_seconds >= m_next_jail_return_check;
		if (sweep)
		{
			m_next_jail_return_check = m_now_seconds + jail_return_check_seconds;
		}
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			if (session.jail_release_at > 0.0)
			{
				if (m_now_seconds < session.jail_release_at)
				{
					continue;
				}
				// The countdown is over: home town, through the normal warp (a corpse revives home by the normal
				// rule; a player already moved off the jail map stays where they are).
				const bool warp_home = !session.dead && is_jail_map(session.map_id);
				release_jail(session);
				if (warp_home)
				{
					map_teleport dest{};
					dest.dest_map_id = home_map_for(session.entity.get_faction());
					dest.dest_x = hb::shared::game::position_use_initial_point;
					dest.dest_y = hb::shared::game::position_use_initial_point;
					if (!perform_warp(session, dest))
					{
						log::error("jail release: home spawn for player {} ('{}') did not resolve",
						           session.entity.id(), session.name);
					}
				}
			}
			else if (session.jail_locked_until > 0.0)
			{
				if (!jail_locked(session))
				{
					begin_jail_release(session);
				}
				else if (sweep && !session.dead && session.map_id != session.jail_map_id)
				{
					return_to_jail(session);
				}
			}
		}
	}

	void world_runtime::lock_in_jail(client_session& session, double now)
	{
		session.jail_locked_until = now + jail_lock_seconds;
		session.jail_map_id = session.map_id;
		session.jail_return_failed = false;
		send_jail_status(session);
		save_player(session); // the stored sentence starts with the lock (a crash must not free the prisoner)
		log::info("player {} ({}) is held in '{}' for {:.0f}s", session.entity.id(), session.name,
		          m_maps.label_of(session.map_id), jail_lock_seconds);
	}

	void world_runtime::handle_revive(client_session& session, const hb::shared::net::revive_request&, double now)
	{
		if (session.dead)
		{
			revive_player(session, now);
		}
	}

	int world_runtime::revive_hp_of(int max_hp, double fraction)
	{
		// never past the maximum, and never a corpse standing up at 0
		return std::clamp(static_cast<int>(std::floor(static_cast<double>(max_hp) * fraction)), 1, std::max(1, max_hp));
	}

	void world_runtime::revive_player(client_session& session, double now)
	{
		// combat.death.revive_hp_fraction of max hp (full as seeded) and a warp home; dead is cleared first so the
		// re-stream shows a live player, and restored if the warp aborts so Revive can be retried.
		session.current_hp = revive_hp_of(session.max_hp, m_combat.revive_hp_fraction);
		session.dead = false;
		const revive_target target = revive_target_for(session);
		const map_teleport home = target.teleport;
		if (!perform_warp(session, home))
		{
			session.dead = true;    // no valid home spawn: remain a corpse, Revive stays available
			sync_tile(session);
			session.current_hp = 0;
			log::error("revive: home spawn for player {} ('{}') did not resolve - staying dead",
			           session.entity.id(), session.name);
			return;
		}
		if (target.jail && !jail_locked(session))
		{
			lock_in_jail(session, now);
		}
		// A revive resets the movement budget to one floor from now: no free burst, no throttled first step.
		session.move_ready_at_seconds = now + move_floor_of(session);
		session.last_move_seconds = now;
		session.settled_at_seconds = now;
		// A resurrection offer dies with the corpse it was made to, or a second death could accept it. Silent.
		session.resurrect_offer_caster_id = 0;
		session.resurrect_offer_expires_seconds = 0.0;
		session.resurrect_offer_caster_name.clear();

		session.pet_stale = true; // alive again: the worn pendant's pet comes back
		broadcast_entity_hp(session); // perform_warp does not touch hp
		// Alive again, to every observer: the warp only re-streams those at the destination.
		broadcast_status(session);

		log::info("player {} ({}) revived at the '{}' initial point", session.entity.id(), session.name,
		          m_maps.label_of(home.dest_map_id));
		m_statistics.add(session.character_id, statistic::revives); // HB-0794
	}

	void world_runtime::recall_player(client_session& session)
	{
		// Recall (spells.md 4.50 item 6): warp a live player to a random spawn point of their home town.
		// The faction-home CITY (not the Hall of Rebirth a revive uses), initial-point sentinel by default.
		map_teleport dest{};
		dest.dest_map_id = home_map_for(session.entity.get_faction());
		dest.dest_x = hb::shared::game::position_use_initial_point;
		dest.dest_y = hb::shared::game::position_use_initial_point;
		const std::vector<spawn_point> points = m_maps.spawn_points_of(dest.dest_map_id);
		if (!points.empty())
		{
			const int pick = m_roll.range(0, static_cast<int>(points.size()) - 1);
			dest.dest_x = points[static_cast<std::size_t>(pick)].x;
			dest.dest_y = points[static_cast<std::size_t>(pick)].y;
		}
		if (!perform_warp(session, dest))
		{
			log::error("recall: town spawn for player {} ('{}') did not resolve on '{}'", session.entity.id(),
			           session.name, m_maps.label_of(dest.dest_map_id));
			return;
		}
		log::info("player {} ({}) recalled to a '{}' spawn ({},{})", session.entity.id(), session.name,
		          m_maps.label_of(dest.dest_map_id), dest.dest_x, dest.dest_y);
		m_statistics.add(session.character_id, statistic::recalls); // HB-0794
	}

	// --- RESURRECTION (#94; .claude/design/plans/partial/spells.md 4.50 item 8) ---

	bool world_runtime::may_resurrect(std::uint32_t caster_id, std::int64_t caster_map, std::uint32_t target_id,
	                                  std::int64_t target_map, bool target_dead, bool target_entered)
	{
		// Entered, dead, not self, same map - and deliberately no faction term: the target is asked, not forced.
		return target_entered && target_dead && target_id != caster_id && target_id != 0 && caster_id != 0 &&
		       caster_map == target_map;
	}

	void world_runtime::offer_resurrection(client_session& target, const client_session& caster, double now)
	{
		// A second offer replaces the first, or one cast could lock a body against every other caster.
		const bool replaced = target.resurrect_offer_caster_id != 0 &&
		                      now < target.resurrect_offer_expires_seconds;
		const int offer_ms = m_combat.spells.resurrect_offer_ms;
		const double offer_seconds = static_cast<double>(offer_ms) / units::milliseconds_per_second;
		target.resurrect_offer_caster_id = caster.entity.id();
		target.resurrect_offer_caster_name = caster.name;
		target.resurrect_offer_expires_seconds = now + offer_seconds;

		// The prompt goes to the dead player only (user: a request, not a forced revive; 1999's own flow); the
		// caster is told nothing, and the name rides raw.
		hb::shared::net::resurrect_offer prompt;
		prompt.caster_id = caster.entity.id();
		prompt.caster_name = caster.name;
		prompt.expires_ms = static_cast<std::uint32_t>(offer_ms);
		target.conn.queue_message(prompt.serialize());

		log::info("resurrect: player {} ('{}') offers to raise player {} ('{}') at '{}' ({},{}) - {:.0f}s to "
		          "answer{}",
		          caster.entity.id(), caster.name, target.entity.id(), target.name, m_maps.label_of(target.map_id),
		          target.entity.tile_x(), target.entity.tile_y(), offer_seconds,
		          replaced ? " (replaces a standing offer)" : "");
	}

	void world_runtime::handle_resurrect_answer(client_session& target,
	                                            const hb::shared::net::resurrect_answer& answer, double now)
	{
		// The offer is checked before the answer is read, so a forged "no" cannot probe for one (silent drop).
		if (target.resurrect_offer_caster_id == 0)
		{
			log::debug("resurrect answer dropped: player {} answered with no standing offer", target.entity.id());
			return;
		}
		if (answer.accept != 0)
		{
			// accept_resurrection re-validates everything: any of it can lapse between prompt and click.
			accept_resurrection(target, now);
			return;
		}
		// A refusal clears the offer, so the next caster may offer at once.
		log::info("resurrect: player {} ('{}') declined player {}'s resurrection", target.entity.id(),
		          target.name, target.resurrect_offer_caster_id);
		target.resurrect_offer_caster_id = 0;
		target.resurrect_offer_expires_seconds = 0.0;
		target.resurrect_offer_caster_name.clear();
	}

	bool world_runtime::accept_resurrection(client_session& target, double now)
	{
		// The offer is re-validated, never trusted: a stale or forged reply is dropped silently (1999 disconnected).
		if (target.resurrect_offer_caster_id == 0)
		{
			log::debug("resurrect accept dropped: player {} has no standing offer", target.entity.id());
			return false;
		}
		if (now >= target.resurrect_offer_expires_seconds)
		{
			log::debug("resurrect accept dropped: player {} answered a lapsed offer", target.entity.id());
			target.resurrect_offer_caster_id = 0;
			return false;
		}
		if (!target.dead)
		{
			// Revived by their own hand while the prompt was up: not a hack, the offer just lapses.
			log::debug("resurrect accept ignored: player {} is already alive", target.entity.id());
			target.resurrect_offer_caster_id = 0;
			return false;
		}
		const std::uint32_t by = target.resurrect_offer_caster_id;
		const std::string by_name = target.resurrect_offer_caster_name;
		target.resurrect_offer_caster_id = 0;
		target.resurrect_offer_expires_seconds = 0.0;
		target.resurrect_offer_caster_name.clear();
		// The offer is spent either way; if no tile is free the body stays down and Revive remains.
		if (!revive_player_in_place(target, now))
		{
			log::info("resurrect: player {} ('{}') accepted player {} ('{}')'s resurrection but could not "
			          "stand up - no free tile near '{}' ({},{})",
			          target.entity.id(), target.name, by, by_name, m_maps.label_of(target.map_id),
			          target.entity.tile_x(),
			          target.entity.tile_y());
			return false;
		}
		log::info("resurrect: player {} ('{}') accepted player {} ('{}')'s resurrection and stood up at '{}' "
		          "({},{}) with {}/{} hp",
		          target.entity.id(), target.name, by, by_name, m_maps.label_of(target.map_id), target.entity.tile_x(),
		          target.entity.tile_y(), target.current_hp, target.max_hp);
		return true;
	}

	bool world_runtime::revive_player_in_place(client_session& session, double now)
	{
		// Revive where they fell (user), no warp. Half hp by default (see decisions/server-tuning.md,
		// resurrect_hp_fraction); occupancy is checked now, since a corpse does not hold its tile.
		const int death_x = session.entity.tile_x();
		const int death_y = session.entity.tile_y();
		const hb::shared::game::map_data* map = m_maps.map_of(session.map_id);
		int stand_x = death_x;
		int stand_y = death_y;
		const bool landed =
			map != nullptr &&
			resolve_landing_tile(
				death_x, death_y, tile_recovery_radius_tiles,
				[this, map, &session](int x, int y)
				{ return map->is_passable(x, y) && !tile_occupied(session.map_id, x, y, session.entity.id()); },
				stand_x, stand_y);
		if (!landed)
		{
			log::warning("resurrect in place refused: no free tile within {} of the death tile ({},{}) on "
			             "'{}' for player {} ('{}') - staying dead",
			             tile_recovery_radius_tiles, death_x, death_y, m_maps.label_of(session.map_id),
			             session.entity.id(),
			             session.name);
			return false;
		}

		// Floored, as the old integer division was.
		session.current_hp = std::max(
			1, static_cast<int>(std::floor(static_cast<double>(session.max_hp) *
			                               m_combat.spells.resurrect_hp_fraction)));
		session.dead = false;
		sync_tile(session);
		// Alive again where they fell: what a corpse let sleep wakes.
		wake_creatures_near(session, now);
		// The same movement-budget reset revive_player does.
		session.move_ready_at_seconds = now + move_floor_of(session);
		session.last_move_seconds = now;
		session.settled_at_seconds = now;
		if (stand_x != death_x || stand_y != death_y)
		{
			// The death tile was taken: perform_warp repositions and tells the owning client (a same-map warp).
			map_teleport nudge{};
			nudge.dest_map_id = session.map_id;
			nudge.dest_x = stand_x;
			nudge.dest_y = stand_y;
			if (!perform_warp(session, nudge))
			{
				// Unreachable after a fresh check on a single-threaded tick; undone like revive_player's guard.
				session.dead = true;
				sync_tile(session);
				session.current_hp = 0;
				log::error("resurrect in place: nudge to ({},{}) on '{}' failed unexpectedly for player {} "
				           "('{}') - staying dead",
				           stand_x, stand_y, m_maps.label_of(session.map_id), session.entity.id(), session.name);
				return false;
			}
			log::info("resurrect in place: death tile ({},{}) on '{}' was occupied - player {} ('{}') stood "
			          "up at ({},{}) instead",
			          death_x, death_y, m_maps.label_of(session.map_id), session.entity.id(), session.name, stand_x,
			          stand_y);
		}
		else
		{
			session.entity.start_rest();
		}
		// The two broadcasts revive_player sends, for its reasons.
		broadcast_entity_hp(session);
		broadcast_status(session);
		return true;
	}

	void world_runtime::expire_resurrect_offers(double now)
	{
		for (client_session& session : m_clients)
		{
			if (session.resurrect_offer_caster_id == 0 || now < session.resurrect_offer_expires_seconds)
			{
				continue;
			}
			// Silent to both sides: the body not standing up is the whole of the information.
			log::debug("resurrect: player {}'s offer from player {} lapsed unanswered", session.entity.id(),
			           session.resurrect_offer_caster_id);
			session.resurrect_offer_caster_id = 0;
			session.resurrect_offer_expires_seconds = 0.0;
			session.resurrect_offer_caster_name.clear();
		}
	}
} // namespace hb::server
