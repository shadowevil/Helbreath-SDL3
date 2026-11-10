#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

// The world runtime's movement: move requests and budget, tile occupancy, stance and facing, warps.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	void world_runtime::handle_move(client_session& session, const hb::shared::net::move_request& request,
	                                double now)
	{
		namespace game = hb::shared::game;

		// Snap back to the authoritative tile with a reason; only blocked_entity and blocked_terrain license the
		// client to re-path, everything else is an authority correction.
		const auto reject = [&](hb::shared::net::move_reject_reason reason)
		{
			hb::shared::net::move_reject response;
			response.sequence = request.sequence;
			response.x = session.entity.tile_x();
			response.y = session.entity.tile_y();
			response.direction = session.entity.facing();
			response.reason = reason;
			// ahead of any open motion bundle (HB-0399): it names no other entity, and the client's next step waits on it
			session.conn.queue_overtaking(response.serialize());
			log::debug("move reject: object {} seq {} reason {} (claimed {},{} -> {},{})", session.entity.id(),
			           request.sequence, static_cast<int>(reason), request.from_x, request.from_y, request.to_x,
			           request.to_y);
		};

		// 0. dead: immovable until revived (the authority against a client that ignores its own input lock).
		if (session.dead)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0a. committed to a teleport tile: locked until the teleport resolves.
		if (session.teleport_pending)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0a2. a station in use (HB-0661): an item-use state, like talking to an NPC - the player stays put until a hit,
		//      Cancel, closing the window or a warp ends it.
		if (session.station_locked)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0b. Moving cancels the cast (spells.md 4.35b), on the request's arrival - the client has already let the
		//     cast go. No mana refund: none was spent. The cancel starts the move hold, so 0c refuses this step.
		//     Ahead of the stagger, which changes nothing: a hit cancels before it flinches.
		cancel_cast(session, std::nullopt, now);

		// 0c. Recovery: a stagger, then the post-action hold (HB-0354). Each its own reason, since both clear
		//     themselves and the client may retry rather than abandon the journey.
		if (const auto recovering = recovery_refusal(session, now))
		{
			reject(*recovering);
			return;
		}

		// 0d. a status that blocks movement (a paralyze); the server refuses regardless of what the client shows.
		const status_gates move_gates = gates_of(session.statuses);
		if (move_gates.blocks_move)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 1. the claimed origin must match where the server has the character (anti-desync / anti-cheat)
		if (request.from_x != session.entity.tile_x() || request.from_y != session.entity.tile_y())
		{
			reject(hb::shared::net::move_reject_reason::bad_origin);
			return;
		}
		// 2. the destination must be a single adjacent tile, and the facing must match that step
		const int dx = request.to_x - request.from_x;
		const int dy = request.to_y - request.from_y;
		if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0))
		{
			reject(hb::shared::net::move_reject_reason::out_of_range);
			return;
		}
		const game::direction step_dir = game::direction_from_delta(dx, dy);
		if (step_dir != static_cast<game::direction>(request.direction))
		{
			// Step and claimed facing disagree: a malformed request, so its own reason and never a re-path.
			reject(hb::shared::net::move_reject_reason::bad_facing);
			return;
		}
		// 3. the destination must be standable on this map (in-bounds, not blocked, not water)
		const game::map_data* map = m_maps.map_of(session.map_id);
		if (map == nullptr)
		{
			// The session names a map the server does not hold: a server fault, named so it can be diagnosed.
			reject(hb::shared::net::move_reject_reason::map_unavailable);
			return;
		}
		if (!map->is_passable(request.to_x, request.to_y))
		{
			reject(hb::shared::net::move_reject_reason::blocked_terrain);
			return;
		}
		// 4. anti-speedhack: a token-bucket movement budget (see decisions/server-tuning.md); a slowing status
		//    stretches the floor. Spent only on an accepted step, below.
		const double move_floor = move_floor_of(session);
		if (now < session.move_ready_at_seconds)
		{
			// Every number in the test: the report behind this gate was undiagnosable without them.
			log::debug("move too fast: object {} seq {} - now {:.3f}, ready at {:.3f} (short by {:.0f} ms), "
			           "floor {:.0f} ms, speed scale {:.3f}, last step {:.3f}",
			           session.entity.id(), request.sequence, now, session.move_ready_at_seconds,
			           (session.move_ready_at_seconds - now) * units::milliseconds_per_second,
			           move_floor * units::milliseconds_per_second, move_gates.speed_scale,
			           session.last_move_seconds);
			reject(hb::shared::net::move_reject_reason::too_fast);
			return;
		}
		// 5. tile-claim: one body per tile; a race resolves in processing order, and the loser may re-path.
		if (tile_occupied(session.map_id, request.to_x, request.to_y, session.entity.id()))
		{
			// A summon in the way is told to step aside (user, 2026-09-08); the step is still refused, so the
			// one-body-per-tile invariant never bends.
			nudge_summon_aside(session, request.to_x, request.to_y, now);
			reject(hb::shared::net::move_reject_reason::blocked_entity);
			return;
		}

		// Accept. A 0-SP player is forced to walk (the client predicts the same, so there is no mismatch).
		end_arrival_grace(session);
		const bool running = request.running != 0 && session.current_sp > 0;
		session.entity.set_direction(request.direction);
		// The vacated tile: a spell beat landing mid-step needs both halves of the straddle (spells.md 4.4b).
		session.step_from_x = session.entity.tile_x();
		session.step_from_y = session.entity.tile_y();
		session.entity.start_move(step_dir, running);
		sync_tile(session);
		cancel_pending_swing(session.entity.id()); // an accepted step cancels a swing short of its impact (HB-0637)
		interrupt_fishing(session);                // and reels in a line (HB-0715)
		interrupt_gathering(session);              // and stops a herb pick (HB-0815)
		// Only an accepted step charges the budget, so a lost tile race may retry at once (1999's
		// m_bIsMoveBlocked). Do not move this above the validation.
		spend_move_budget(session, now, move_floor);
		// HB-0794: one accepted step, one tile; a warp never passes here.
		m_statistics.add(session.character_id, statistic::tiles_traversed);
		if (running)
		{
			m_statistics.add(session.character_id, statistic::tiles_run);
		}
		// Fully on the tile only once the slide finishes; creatures gate their strikes on this.
		session.settled_at_seconds = now + session.entity.action_duration(session.entity.action());
		hb::shared::net::move_confirm response;
		response.sequence = request.sequence;
		session.conn.queue_overtaking(response.serialize()); // as the reject: never behind a motion bundle
		broadcast_move(session);
		// walking away from a conversation partner ends the conversation once the step crosses the range
		enforce_npc_interaction_range(session);
		enforce_object_dialog_range(session); // and walking away from an object closes its window
		// Running spends stamina and each spent SP nibbles hunger, both carried as fractional debt; walking is free.
		if (running)
		{
			session.last_run_seconds = now; // pause SP regen while running (it resumes a short window after)
			// Debt accrues only while there is SP, so a later refill is never drained in one tile.
			if (session.current_sp > 0)
			{
				session.run_sp_debt += m_combat.run_stamina_per_tile;
				const int sp_to_spend = std::min(session.current_sp, static_cast<int>(session.run_sp_debt));
				if (sp_to_spend > 0)
				{
					session.run_sp_debt -= sp_to_spend;
					session.current_sp -= sp_to_spend;
					session.hunger_debt += sp_to_spend * m_combat.hunger_percent_per_stamina;
					const int hunger_to_spend = std::min(session.hunger, static_cast<int>(session.hunger_debt));
					if (hunger_to_spend > 0)
					{
						session.hunger_debt -= hunger_to_spend;
						session.hunger -= hunger_to_spend;
					}
					// A pool that hit 0 drops its leftover debt, so a later refill is not re-drained by it.
					if (session.current_sp == 0)
						session.run_sp_debt = 0.0;
					if (session.hunger == 0)
						session.hunger_debt = 0.0;
					send_player_vitals(session);
				}
			}
		}

		// A teleport tile starts a teleport that resolve_pending_teleports completes once the slide finishes;
		// the lock is set after the step is accepted, so the step itself still confirms.
		if (const auto teleport = m_maps.teleport_at(session.map_id, request.to_x, request.to_y))
		{
			const hb::shared::game::entity_action slide_action =
				running ? hb::shared::game::entity_action::run
				        : hb::shared::game::entity_action::walk_peace;
			session.teleport_pending = true;
			session.pending_teleport = *teleport;
			// The slide duration from the moving player's own timing table.
			session.teleport_resolve_seconds =
				now + session.entity.action_duration(static_cast<std::uint8_t>(slide_action));
		}
	}

	double world_runtime::move_floor_of(const client_session& session) const
	{
		return min_move_interval_seconds * gates_of(session.statuses).speed_scale;
	}

	double world_runtime::advance_move_budget(double ready_at, double now, double floor_seconds)
	{
		// The bucket's floor: idling banks at most move_burst_steps of allowance, never a minute of credit.
		return std::max(ready_at, now - floor_seconds * move_burst_steps) + floor_seconds;
	}

	void world_runtime::spend_move_budget(client_session& session, double now, double floor_seconds)
	{
		session.move_ready_at_seconds = advance_move_budget(session.move_ready_at_seconds, now, floor_seconds);
		// The step clock, not the speedhack test: perform_warp and the reject log read it.
		session.last_move_seconds = now;
	}

	bool world_runtime::tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const
	{
		// The index lists living bodies only: a dead player is a corpse and does not block the tile (1999
		// behavior), nor does a slain creature's, or a kill walls a doorway (1999's m_sDeadOwner).
		return m_tiles.occupied(map_id, x, y, exclude_id);
	}

	void world_runtime::sync_tile(client_session& session)
	{
		m_tiles.sync(session.tile_slot, session.entered && !session.dead,
		             tile_index::occupant{session.entity.id(), session.accept_sequence, session.entity.tile_x(),
		                                      session.entity.tile_y(), tile_index::occupant_kind::player},
		             session.map_id);
	}

	void world_runtime::sync_tile(npc& subject)
	{
		m_tiles.sync(subject.tile_slot, !subject.dead,
		             tile_index::occupant{subject.entity.id(), subject.roster_order, subject.entity.tile_x(),
		                                      subject.entity.tile_y(), tile_index::occupant_kind::creature},
		             subject.map_id);
	}

	bool world_runtime::teleport_allowed(const client_session& session, const map_teleport& teleport) const
	{
		// The one hook for per-teleport and map-entry gates. Today: the jail lock (HB-0767).
		static_cast<void>(teleport);
		return !jail_locked(session);
	}

	bool world_runtime::map_level_refused(client_session& session, std::int64_t dest_map_id)
	{
		// HB-0781: only a MAP CHANGE is gated - a character already inside who levels past the cap stays, and GM mode
		// does not bypass it.
		const int cap = m_maps.max_level_of(dest_map_id);
		if (cap <= 0 || dest_map_id == session.map_id || session.stats.level <= cap)
		{
			return false;
		}
		send_action_notice(session, hb::shared::net::notice_code::map_level_cap, 0,
		                   static_cast<std::uint16_t>(cap + 1));
		return true;
	}

	bool world_runtime::perform_warp(client_session& session, const map_teleport& teleport, warp_landing landing,
	                                 warp_gate gate)
	{
		if (gate == warp_gate::normal && map_level_refused(session, teleport.dest_map_id))
		{
			return false;
		}

		// Resolve the destination via spawn validation (-1 -> the map's initial point, facing south); an invalid
		// one aborts. Returns whether the warp landed.
		std::optional<spawn_point> spawn =
			m_maps.resolve_spawn(teleport.dest_map_id, teleport.dest_x, teleport.dest_y, default_spawn_facing);
		// HB-0645: an anchor under an object's footprint (a rock) is no reason to abort a sliding warp; the slide
		// below lands beside it. A terrain-blocked anchor still aborts.
		const hb::shared::game::map_data* anchor_map = m_maps.map_of(teleport.dest_map_id);
		if (!spawn && landing == warp_landing::nearest_free && anchor_map != nullptr &&
		    anchor_map->is_object_blocked(teleport.dest_x, teleport.dest_y) &&
		    (anchor_map->attributes[anchor_map->index(teleport.dest_x, teleport.dest_y)] &
		     hb::shared::game::map_flags::blocked) == 0)
		{
			spawn = spawn_point{teleport.dest_x, teleport.dest_y, default_spawn_facing};
		}
		if (!spawn)
		{
			log::warning("teleport aborted: '{}' -> {} ({},{}) is not a valid destination", session.name,
			             m_maps.label_of(teleport.dest_map_id), teleport.dest_x, teleport.dest_y);
			return false;
		}

		// Occupancy: every warp (teleport tile, revive, recall) lands here, on the nearest free tile, or aborts.
		const hb::shared::game::map_data* dest_map_data = m_maps.map_of(teleport.dest_map_id);
		int dest_x = spawn->x;
		int dest_y = spawn->y;
		const auto tile_free = [this, dest_map_data, &teleport, &session](int x, int y)
		{
			return dest_map_data->is_passable(x, y) && !tile_occupied(teleport.dest_map_id, x, y, session.entity.id());
		};
		// An exact landing (Teleport) is that one tile or nothing: the slide to a neighbour is the nearest_free rule.
		const bool exact = landing == warp_landing::exact;
		const bool landed = dest_map_data != nullptr &&
		                    (exact ? tile_free(dest_x, dest_y)
		                           : resolve_landing_tile(spawn->x, spawn->y, tile_recovery_radius_tiles, tile_free,
		                                                  dest_x, dest_y));
		if (!landed)
		{
			// Abort as above: the session is untouched, so every caller's abort handling already fits.
			if (exact)
			{
				log::warning("teleport aborted: '{}' -> {} ({},{}) is not a free tile and the landing is exact",
				             session.name, m_maps.label_of(teleport.dest_map_id), spawn->x, spawn->y);
				return false;
			}
			log::warning("teleport aborted: '{}' -> {} ({},{}) has no free tile within {} of it - every "
			             "candidate is occupied",
			             session.name, m_maps.label_of(teleport.dest_map_id), spawn->x, spawn->y,
			             tile_recovery_radius_tiles);
			return false;
		}
		if (dest_x != spawn->x || dest_y != spawn->y)
		{
			log::info("teleport: '{}' -> {} ({},{}) was occupied - landed at ({},{}) instead", session.name,
			          m_maps.label_of(teleport.dest_map_id), spawn->x, spawn->y, dest_x, dest_y);
		}

		const std::int64_t from_map = session.map_id;
		// Only a MAP CHANGE makes the client load, so only it is graced: a same-map warp (a recall, a blink)
		// can never be used to shrug off a fight.
		const bool changes_map = from_map != teleport.dest_map_id;

		// a warp is the hardest possible walk-away: end any open NPC conversation before leaving the map
		end_npc_interaction(session, true);
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::player_state, true);
		// And any wind-up, or it would land on the map just left; with a notice, since the player did not ask
		// (spells.md 4.35f).
		cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, m_now_seconds);
		cancel_pending_swing(session.entity.id()); // a warped swing lands nowhere (HB-0637)
		interrupt_fishing(session);                // a line cast on the map left (HB-0715; GM teleports land here too)
		interrupt_gathering(session);              // and a herb pick (HB-0815)

		// The map points fire on a map change only: a same-map warp leaves nothing.
		if (changes_map)
		{
			on_map_left(session, map_change_reason::warp);
		}
		// Drop the player from the OLD map's observers FIRST, while the session still names the old map.
		announce_leave(session, hb::shared::game::entity_vanish_reason::left_view);

		// Switch map and SNAP the player to the destination (no slide), standing and facing the spawn dir.
		session.map_id = teleport.dest_map_id;
		session.entity.set_tile(static_cast<std::int16_t>(dest_x), static_cast<std::int16_t>(dest_y));
		sync_tile(session);
		// An exact landing keeps the facing the release turned toward the aim; every other warp faces the spawn dir.
		const std::uint8_t arrival_direction =
			exact ? session.entity.facing() : static_cast<std::uint8_t>(spawn->direction);
		session.entity.set_direction(arrival_direction);
		// start_rest is stance-aware, so a drawn weapon is not silently sheathed by the warp.
		session.entity.start_rest();
		// The snap ends any step in flight, and its step clock with it (spells.md 4.4b); last_move_seconds
		// itself is the speedhack floor and stays.
		session.moving_streamed = false;
		session.settled_at_seconds = session.last_move_seconds;
		session.step_from_x = session.entity.tile_x();
		session.step_from_y = session.entity.tile_y();

		// The interest sets all reference OLD-map subjects/objects/tiles - clear them so the new map streams
		// fresh, and reset the blocked-teleport log so it is once-per-tile per visit.
		session.known_ids.clear();
		session.known_object_ids.clear();
		session.known_felled_object_ids.clear();
		session.known_teleport_tiles.clear();
		session.logged_blocked_teleports.clear();
		// Field cells are cleared, unlike known_ground_item_ids: a stale cell's vanish carries a reason and would
		// play a fire's death on a map the player has left.
		session.known_field_cell_ids.clear();

		// Tell the client to load the new map and reset its world state BEFORE the new AOI streams arrive.
		hb::shared::net::world_warp warp;
		warp.map_name = std::string(m_maps.label_of(session.map_id));
		warp.x = static_cast<std::int16_t>(dest_x);
		warp.y = static_cast<std::int16_t>(dest_y);
		warp.direction = arrival_direction;
		warp.damage_allowed = m_maps.damage_allowed(session.map_id) ? 1 : 0;
		warp.layout_name = std::string(m_maps.layout_name_of(session.map_id)); // HB-0752
		warp.map_id = static_cast<std::uint32_t>(session.map_id); // HB-0757: the map's own id, not the layout's
		session.conn.queue_message(warp.serialize());
		// the destination's sky rides the same flush, so the arrival fades in under the right weather
		hb::shared::net::map_weather weather;
		weather.map_name = std::string(m_maps.label_of(session.map_id));
		const sky_service::sky_levels levels = m_sky.levels_of(session.map_id);
		weather.clouds = levels.clouds;
		weather.weather = levels.weather;
		session.conn.queue_message(weather.serialize());

		// Graced before the new map's creatures are woken and shown the arrival.
		if (changes_map && !session.dead)
		{
			begin_arrival_grace(session, m_now_seconds);
		}

		// Stream the new map in and persist the position immediately.
		announce_enter(session);
		bring_summons(session, m_now_seconds);
		if (changes_map)
		{
			on_map_entered(session, map_change_reason::warp);
		}
		save_player(session);
		return true;
	}

	void world_runtime::resolve_pending_teleports(double now)
	{
		// A pending teleport fires once the slide ends: allowed warps, refused frees the lock (logged once).
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.teleport_pending || now < session.teleport_resolve_seconds)
			{
				continue;
			}
			const map_teleport teleport = session.pending_teleport;
			session.teleport_pending = false;
			if (teleport_allowed(session, teleport))
			{
				perform_warp(session, teleport);
			}
			else
			{
				if (jail_locked(session))
				{
					send_action_notice(session, hb::shared::net::notice_code::map_locked);
				}
				const std::uint32_t key = pack_tile_key(teleport.x, teleport.y);
				if (session.logged_blocked_teleports.insert(key).second)
				{
					log::info("teleport blocked: '{}' at {} ({},{}) -> {} (requirements not met)", session.name,
					          m_maps.label_of(session.map_id), teleport.x, teleport.y,
					          m_maps.label_of(teleport.dest_map_id));
				}
			}
		}
	}

	void world_runtime::adopt_combat_stance(client_session& session, bool combat)
	{
		// Any adoption is the newest word on the pose, so a held request it outran is void.
		session.stance_pending = false;
		if (session.entity.is_combat_stance() == combat)
		{
			return;
		}
		// Mid-slide safe: the swap keeps the same timing, so neither the slide nor the gait restarts.
		session.entity.set_combat_stance(combat);
		broadcast_status(session);
	}

	bool world_runtime::accept_stance_request(client_session& session, bool combat, double now)
	{
		// Stance switches at will (HB-0591): no stagger, swing or slide gate. A swing in flight keeps the stance
		// its request carried; resolution never reads the pose. Only a corpse refuses.
		if (session.dead)
		{
			return false;
		}
		if (session.entity.is_combat_stance() == combat)
		{
			session.stance_pending = false; // back to the current pose: a held opposite request is cancelled
			return false;
		}
		// FLOOD: never dropped, only held; the tick applies the latest once the floor passes.
		if (now - session.last_stance_change_seconds < stance_change_min_interval_seconds)
		{
			session.stance_pending = true;
			session.pending_combat_stance = combat;
			return false;
		}
		session.last_stance_change_seconds = now;
		return true;
	}

	std::optional<bool> world_runtime::take_due_stance(client_session& session, double now)
	{
		if (!session.stance_pending || now - session.last_stance_change_seconds < stance_change_min_interval_seconds)
		{
			return std::nullopt;
		}
		session.stance_pending = false;
		if (session.dead || session.entity.is_combat_stance() == session.pending_combat_stance)
		{
			return std::nullopt;
		}
		session.last_stance_change_seconds = now;
		return session.pending_combat_stance;
	}

	bool world_runtime::attack_may_latch_stance(const client_session& session, bool combat, double now)
	{
		if (session.stance_pending || session.entity.is_combat_stance() == combat)
		{
			return false;
		}
		return now - session.last_stance_change_seconds >= stance_request_outranks_latch_seconds;
	}

	void world_runtime::flush_pending_stances(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.stance_pending || !session.conn.is_open())
			{
				continue;
			}
			const std::optional<bool> due = take_due_stance(session, now);
			if (due.has_value())
			{
				adopt_combat_stance(session, *due);
			}
		}
	}

	void world_runtime::handle_stance_change(client_session& session,
	                                         const hb::shared::net::stance_change_request& request, double now)
	{
		if (accept_stance_request(session, request.combat_stance != stance_peace, now))
		{
			adopt_combat_stance(session, request.combat_stance != stance_peace);
		}
	}

	void world_runtime::handle_facing_change(client_session& session,
	                                         const hb::shared::net::facing_change_request& request, double now)
	{
		// A turn in place: the thinnest gate list, since facing gates no mechanic and 1999 let a player turn freely.

		// 1. MALFORMED: set_direction would fold an out-of-range byte into a wrong facing, so refuse it.
		if (request.direction >= static_cast<std::uint8_t>(hb::shared::game::direction_count))
		{
			log::debug("facing rejected: object {} claimed direction {} (outside 0-{})", session.entity.id(),
			           static_cast<int>(request.direction), static_cast<int>(hb::shared::game::direction_count) - 1);
			return;
		}
		// 2. DEAD: a corpse holds its dying pose, facing included.
		if (session.dead)
		{
			return;
		}
		// Deliberately not gated on stagger, mid-swing or moving: a turn disturbs no action, and the client's
		// "stopped" precedes the server's by the latency, so a moving gate would refuse legitimate turns.

		// 3. NO-OP: a held right-button re-sends the facing; checked before the floor so it never spends it.
		if (session.entity.facing() == request.direction)
		{
			return;
		}
		// 4. FLOOD. Last, so it only ever throttles a request that would otherwise have been accepted.
		if (now - session.last_facing_change_seconds < facing_change_min_interval_seconds)
		{
			return;
		}
		session.last_facing_change_seconds = now;
		session.entity.set_direction(request.direction);
		broadcast_facing(session); // save_player banks the new facing
	}
} // namespace hb::server
