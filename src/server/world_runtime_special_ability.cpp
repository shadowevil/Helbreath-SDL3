#include "world_runtime.h"

#include "shared/game/day_cycle.h"
#include "shared/game/item.h"
#include "shared/game/ranged_attack.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// The world runtime's special items (HB-0856..0863, special_items_contracts.md): the activated ability's state machine
// (E.1), the one-ability-item rule (E.2), the ability hits (E.3-E.6), the Blood cut (E.7), the day / night and
// category bonuses (E.8, E.9) and the boot faults (S.6). Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	namespace
	{
		namespace game = hb::shared::game;

		// The slot a worn piece occupies: its recorded slot, else its definition's (a row from before worn_slot).
		[[nodiscard]] int worn_slot_order(const hb::shared::net::inventory_item& item, const item_definition& def)
		{
			return item.worn_slot != 0 ? item.worn_slot : def.equip_position;
		}

		// Seconds left until `deadline`, rounded up, clamped to the notice's u16.
		[[nodiscard]] std::uint16_t notice_seconds_until(double deadline, double now)
		{
			const double left = std::max(0.0, std::ceil(deadline - now));
			return static_cast<std::uint16_t>(
				std::min(left, static_cast<double>(std::numeric_limits<std::uint16_t>::max())));
		}

		// Milliseconds left until `deadline`, clamped to the state's u32.
		[[nodiscard]] std::uint32_t wire_ms_until(double deadline, double now)
		{
			const double left = std::max(0.0, deadline - now) * units::milliseconds_per_second;
			return static_cast<std::uint32_t>(
				std::min(std::round(left), static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
		}

		[[nodiscard]] bool is_broken(const hb::shared::net::inventory_item& item)
		{
			return item.max_durability > 0 && item.current_durability == 0;
		}

		// HB-0867: the least value a kind 35 (seconds) or kind 41 (percent) row carries, as the model CHECK holds
		constexpr int min_special_effect_value = 1;
	} // namespace

	// --- the worn ability ---

	std::optional<world_runtime::worn_ability> world_runtime::worn_ability_of(const client_session& session) const
	{
		std::optional<worn_ability> found;
		int found_slot = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			// HB-0867: a broken one counts, as in item_may_wear_ability; the request refuses to switch it on
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			const effect_definition* effect = def != nullptr ? m_items.ability_effect_of(*def) : nullptr;
			if (effect == nullptr)
			{
				continue;
			}
			// the first in equip_position order, so the answer never depends on the bag's in-memory order
			const int slot = worn_slot_order(item, *def);
			if (!found.has_value() || slot < found_slot)
			{
				found = worn_ability{.item = &item, .effect = effect};
				found_slot = slot;
			}
		}
		return found;
	}

	bool world_runtime::item_may_wear_ability(const client_session& session, const item_definition& def,
	                                          std::uint64_t equipping_guid, hb::shared::game::equip_position target,
	                                          int sub_type) const
	{
		if (m_items.ability_effect_of(def) == nullptr)
		{
			return true;
		}
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.guid == equipping_guid || item.location != location_equipped)
			{
				continue;
			}
			const item_definition* worn_def = m_items.definition_of(static_cast<int>(item.item_id));
			if (worn_def == nullptr || m_items.ability_effect_of(*worn_def) == nullptr)
			{
				continue;
			}
			// a piece this equip takes off (the same slot, both hands, a robe and pants) does not count
			const auto worn_slot = static_cast<game::equip_position>(worn_slot_order(item, *worn_def));
			if (!game::worn_pieces_clash(target, sub_type, worn_slot, worn_def->item_sub_type))
			{
				return false;
			}
		}
		return true;
	}

	int world_runtime::shed_extra_ability_items(client_session& session, write_unit& unit)
	{
		const std::optional<worn_ability> kept = worn_ability_of(session);
		if (!kept.has_value())
		{
			return 0;
		}
		const std::uint64_t kept_guid = kept->item->guid;
		const std::int64_t stamp = hb::shared::util::to_db(hb::shared::util::now_unix_seconds()); // row stamp
		int shed = 0;
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.guid == kept_guid || item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || m_items.ability_effect_of(*def) == nullptr)
			{
				continue;
			}
			// A worn row already counts against the bag, so taking it off always fits (the PM's E.2 ruling, 2026-11-04).
			unequip_item(session, item, unequip_cause::load_fixup);
			unit.ops.push_back(item_row_update(item.guid, {{"location", static_cast<std::int64_t>(location_inventory)},
			                                               {"worn_slot", std::int64_t{0}},
			                                               {"last_updated", stamp}}));
			session.ability_items_shed.push_back(item.item_id);
			log::info("special items: character {} wore a second ability item (guid {}) - moved to the bag",
			          session.character_id, item.guid);
			++shed;
		}
		return shed;
	}

	// --- the state machine (E.1) ---

	void world_runtime::settle_special_items(double now)
	{
		for (client_session& session : m_clients)
		{
			if (session.entered && session.special_items_stale)
			{
				settle_special_items(session, now);
			}
		}
	}

	void world_runtime::settle_special_items(client_session& session, double now)
	{
		if (!session.special_items_stale)
		{
			return;
		}
		session.special_items_stale = false;
		const bool restored = session.ability_state_restored; // an entry or a reload re-sends; an equip is `worn`
		session.ability_state_restored = false;
		for (const std::uint32_t item_id : session.ability_items_shed)
		{
			send_action_notice(session, hb::shared::net::notice_code::special_item_unequipped, item_id);
		}
		session.ability_items_shed.clear();

		// E.7: a Blood weapon on or off re-cuts max HP; current HP only clamps (removal leaves it)
		if (worn_max_hp_penalty_pct(session) != session.max_hp_penalty_applied_pct)
		{
			recompute_max_pools(session);
			session.current_hp = std::min(session.current_hp, session.max_hp);
			broadcast_entity_hp(session);
			send_stats_updated(session);
		}

		const std::optional<worn_ability> worn = worn_ability_of(session);
		// User ruling 2026-11-04 (1999, Game.cpp:32918-32950): the resolved item taking off, swapped, changed or broken
		// ends an active window at once; the cooldown runs on from the original end. Never at entry (nothing resolved).
		const bool resolved_lost =
			session.ability_effect_id != 0 &&
			(session.ability_item_came_off || !worn.has_value() || worn->item->guid != session.ability_item_guid ||
			 worn->effect->id != session.ability_effect_id);
		const bool resolved_broken = session.ability_effect_id != 0 && worn.has_value() && is_broken(*worn->item);
		session.ability_item_came_off = false;
		// entered with a live window and no ability item worn: it ends, so an equip inside it cannot revive it
		const bool entered_unworn = !worn.has_value() && session.ability_effect_id == 0 && session.ability_timer_cap_pending;
		const bool window_ended =
			(resolved_lost || resolved_broken || entered_unworn) && end_special_ability_window(session, now);
		if (!worn.has_value())
		{
			if (session.ability_effect_id != 0)
			{
				// the item comes off; the character's cooldown stays (HB-0868)
				session.ability_effect_id = 0;
				session.ability_kind = 0;
				session.ability_item_guid = 0;
				session.ability_item_id = 0;
				session.ability_lifetime_seconds = 0;
				session.ability_cooldown_ms = 0;
				send_special_ability_state(session, hb::shared::net::special_ability_cause::removed, now);
			}
			return;
		}
		const effect_definition& effect = *worn->effect;
		const bool unchanged = !resolved_lost && session.ability_item_guid == worn->item->guid &&
		                       session.ability_effect_id == effect.id &&
		                       session.ability_lifetime_seconds == effect.lifetime_seconds &&
		                       session.ability_cooldown_ms == effect.cooldown_ms;
		if (unchanged)
		{
			if (window_ended)
			{
				send_special_ability_state(session, hb::shared::net::special_ability_cause::expired, now); // it broke
			}
			return;
		}
		if (session.ability_timer_cap_pending)
		{
			session.ability_timer_cap_pending = false;
			cap_special_ability_timer(session, effect, now);
		}
		// The item went on (an equip, a swap, the entry, a reload that added or changed it): it reads the character's
		// timer and never starts or restarts the cooldown (HB-0868). A window that ran out while nothing was worn is
		// closed here, so the sweep tells no late `expired`.
		session.ability_effect_id = effect.id;
		session.ability_kind = effect.kind;
		session.ability_item_guid = worn->item->guid;
		session.ability_item_id = static_cast<int>(worn->item->item_id);
		session.ability_lifetime_seconds = effect.lifetime_seconds;
		session.ability_cooldown_ms = effect.cooldown_ms;
		if (session.ability_active_until > 0.0 && now >= session.ability_active_until)
		{
			session.ability_active_until = 0.0;
		}
		session.ability_ready_announced = session.ability_active_until == 0.0 && now >= session.ability_ready_at;
		send_special_ability_state(session,
		                           restored ? hb::shared::net::special_ability_cause::restored
		                                    : hb::shared::net::special_ability_cause::worn,
		                           now);
	}

	void world_runtime::sweep_special_abilities(double now)
	{
		for (client_session& session : m_clients)
		{
			if (session.entered && session.ability_effect_id != 0)
			{
				sweep_special_ability(session, now);
			}
		}
	}

	void world_runtime::sweep_special_ability(client_session& session, double now)
	{
		if (session.ability_effect_id == 0)
		{
			return;
		}
		// M2: the cooldown runs from the END of the active window; the activation already set ready_at there (HB-0868)
		if (session.ability_active_until > 0.0 && now >= session.ability_active_until)
		{
			session.ability_active_until = 0.0;
			session.ability_ready_announced = false;
			send_special_ability_state(session, hb::shared::net::special_ability_cause::expired, now);
			return;
		}
		if (session.ability_active_until == 0.0 && !session.ability_ready_announced && now >= session.ability_ready_at)
		{
			session.ability_ready_announced = true;
			send_special_ability_state(session, hb::shared::net::special_ability_cause::ready, now);
		}
	}

	void world_runtime::handle_special_ability_request(client_session& session,
	                                                   const hb::shared::net::special_ability_request&, double now)
	{
		namespace net = hb::shared::net;
		// A corpse's request is dropped silently, as is one inside the floor of the last (W.8).
		if (session.dead)
		{
			return;
		}
		if (session.ability_last_request.has_value() &&
		    (now - *session.ability_last_request) * units::milliseconds_per_second < special_ability_request_floor_ms)
		{
			return;
		}
		session.ability_last_request = now;
		// The state as of now: a worn change on this poll, an expiry or ready the sweep has not reached
		settle_special_items(session, now);
		sweep_special_ability(session, now);
		if (session.ability_effect_id == 0)
		{
			send_action_notice(session, net::notice_code::special_ability_none);
			return;
		}
		const auto item_id = static_cast<std::uint32_t>(session.ability_item_id);
		// HB-0867: a broken worn ability item holds the slot but switches nothing on (the broken-item refusal)
		const auto worn_item = std::ranges::find(session.inventory, session.ability_item_guid,
		                                         &hb::shared::net::inventory_item::guid);
		if (worn_item != session.inventory.end() && is_broken(*worn_item))
		{
			if (end_special_ability_window(session, now)) // broken while on: ends as a removal does
			{
				send_special_ability_state(session, net::special_ability_cause::expired, now);
			}
			send_action_notice(session, net::notice_code::item_broken, item_id);
			return;
		}
		if (now < session.ability_active_until)
		{
			send_action_notice(session, net::notice_code::special_ability_already_active, item_id,
			                   notice_seconds_until(session.ability_active_until, now));
			return;
		}
		if (now < session.ability_ready_at)
		{
			send_action_notice(session, net::notice_code::special_ability_cooling, item_id,
			                   notice_seconds_until(session.ability_ready_at, now));
			return;
		}
		// Not an attack: no concealment breaks, and no status, zone or mana gate applies (1999). M2: the cooldown
		// runs from the window's end, so both deadlines are known now and stored as the character's (HB-0868).
		session.ability_active_until = now + static_cast<double>(session.ability_lifetime_seconds);
		session.ability_ready_at = session.ability_active_until +
		                           static_cast<double>(session.ability_cooldown_ms) / units::milliseconds_per_second;
		session.ability_ready_announced = true;
		store_special_ability_timer(session, now);
		send_special_ability_state(session, net::special_ability_cause::activated, now);
		log::info("special items: character {} switched on ability effect {} for {} s", session.character_id,
		          session.ability_effect_id, session.ability_lifetime_seconds);
	}

	void world_runtime::send_special_ability_state(client_session& session, hb::shared::net::special_ability_cause cause,
	                                               double now)
	{
		namespace net = hb::shared::net;
		net::special_ability_state state;
		state.cause = cause;
		if (session.ability_effect_id != 0)
		{
			state.effect_id = static_cast<std::uint16_t>(session.ability_effect_id);
			state.item_id = static_cast<std::uint16_t>(session.ability_item_id);
			if (now < session.ability_active_until)
			{
				state.phase = net::special_ability_phase::active;
				state.remaining_ms = wire_ms_until(session.ability_active_until, now);
			}
			else if (now < session.ability_ready_at)
			{
				state.phase = net::special_ability_phase::cooling;
				state.remaining_ms = wire_ms_until(session.ability_ready_at, now);
			}
			else
			{
				state.phase = net::special_ability_phase::ready;
			}
		}
		session.conn.queue_message(state.serialize());
		refresh_ability_aura(session, now); // HB-0869: the window's start or end shows on the wearer and its viewers
	}

	std::uint8_t world_runtime::ability_aura_of(const client_session& session, double now)
	{
		namespace net = hb::shared::net;
		if (special_ability_active(session, game::item_effect::ability_half_health_strike, now) ||
		    special_ability_active(session, game::item_effect::ability_status_on_hit, now))
		{
			return static_cast<std::uint8_t>(net::special_ability_aura::attack);
		}
		if (special_ability_active(session, game::item_effect::ability_break_attacker_weapon, now) ||
		    special_ability_active(session, game::item_effect::ability_untouchable, now))
		{
			return static_cast<std::uint8_t>(net::special_ability_aura::protect);
		}
		return static_cast<std::uint8_t>(net::special_ability_aura::none);
	}

	bool world_runtime::make_special_ability_ready(client_session& session, double now)
	{
		settle_special_items(session, now);
		sweep_special_ability(session, now); // an expiry due now lands first, so the sweep cannot undo the ready
		// E.12 (HB-0868): the character's timer is cleared, window and cooldown both, and its row goes (no row =
		// ready) - worn or not, as the timer is the character's. Announced here, so the sweep sends no second `ready`.
		session.ability_active_until = 0.0;
		session.ability_ready_at = 0.0;
		session.ability_ready_announced = true;
		session.ability_timer_cap_pending = false;
		if (session.character_id != 0)
		{
			write_unit unit = atomic_unit(unit_ability_timer);
			unit.ops.push_back(ability_timer_row_remove(session.character_id));
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		if (session.ability_effect_id == 0)
		{
			return false; // nothing worn: cleared, and the reply says none is worn
		}
		send_special_ability_state(session, hb::shared::net::special_ability_cause::gm_ready, now);
		return true;
	}

	bool world_runtime::end_special_ability_window(client_session& session, double now)
	{
		if (now >= session.ability_active_until)
		{
			return false;
		}
		// The window ends now; ready_at stays where the activation put it (from the original end, M2).
		session.ability_active_until = 0.0;
		session.ability_ready_announced = false;
		store_special_ability_timer(session, now);
		log::info("special items: character {}'s ability window ended early (the item came off, changed or broke)",
		          session.character_id);
		return true;
	}

	void world_runtime::cap_special_ability_timer(client_session& session, const effect_definition& effect, double now)
	{
		const double longest_active = now + static_cast<double>(effect.lifetime_seconds);
		const double active_until = std::min(session.ability_active_until, longest_active);
		const double window_end = std::max(active_until, now);
		const double longest_ready =
			window_end + static_cast<double>(effect.cooldown_ms) / units::milliseconds_per_second;
		const double ready_at = std::min(session.ability_ready_at, longest_ready);
		if (active_until == session.ability_active_until && ready_at == session.ability_ready_at)
		{
			return;
		}
		log::warning("special items: character {}'s stored ability timer ran past effect {}'s lifetime / cooldown - "
		             "capped (a clock correction or an edited row)",
		             session.character_id, effect.id);
		session.ability_active_until = active_until;
		session.ability_ready_at = ready_at;
		store_special_ability_timer(session, now);
	}

	void world_runtime::store_special_ability_timer(const client_session& session, double now)
	{
		if (session.character_id == 0)
		{
			return;
		}
		const std::int64_t unix_now_ms = hb::shared::util::now_unix_millis().time_since_epoch().count();
		const stored_ability_timer row = special_ability_timer_row(session, now, unix_now_ms);
		write_unit unit = atomic_unit(unit_ability_timer);
		unit.ops.push_back(
			ability_timer_row_overwrite(session.character_id, row.active_until_unix_ms, row.ready_at_unix_ms));
		enqueue_player_unit(session.character_id, std::move(unit));
	}

	void world_runtime::restore_special_ability_timer(client_session& session,
	                                                  const std::optional<stored_ability_timer>& stored, double now,
	                                                  std::int64_t unix_now_ms)
	{
		session.ability_active_until = 0.0;
		session.ability_ready_at = 0.0;
		session.ability_ready_announced = false;
		session.ability_state_restored = true; // the entry's first settle tells it as restored, not worn (HB-0869)
		if (!stored.has_value())
		{
			return; // never used: ready
		}
		// a stored deadline still ahead of the wall clock, as seconds on this session's clock; 0 = passed
		const auto session_deadline = [now, unix_now_ms](std::int64_t stored_ms)
		{
			return stored_ms > unix_now_ms
			           ? now + static_cast<double>(stored_ms - unix_now_ms) / units::milliseconds_per_second
			           : 0.0;
		};
		session.ability_active_until = session_deadline(stored->active_until_unix_ms);
		session.ability_ready_at = session_deadline(stored->ready_at_unix_ms);
		// the first resolved item caps it to its own lifetime / cooldown (cap_special_ability_timer)
		session.ability_timer_cap_pending = session.ability_active_until > 0.0 || session.ability_ready_at > 0.0;
	}

	stored_ability_timer world_runtime::special_ability_timer_row(const client_session& session, double now,
	                                                              std::int64_t unix_now_ms)
	{
		// a session deadline still ahead, as wall-clock milliseconds; 0 = not running
		const auto stored_deadline = [now, unix_now_ms](double deadline)
		{
			return deadline > now
			           ? unix_now_ms + static_cast<std::int64_t>(std::llround((deadline - now) *
			                                                                  units::milliseconds_per_second))
			           : std::int64_t{0};
		};
		return stored_ability_timer{stored_deadline(session.ability_active_until),
		                            stored_deadline(session.ability_ready_at)};
	}

	std::optional<bool> world_runtime::gm_ready_special_ability(std::int64_t character_id)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		const bool readied = make_special_ability_ready(*session, m_now_seconds);
		if (readied)
		{
			log::info("gm: special ability of '{}' made ready", session->name);
		}
		return readied;
	}

	bool world_runtime::special_ability_active(const client_session& session, hb::shared::game::item_effect kind,
	                                           double now)
	{
		return session.ability_effect_id != 0 && session.ability_kind == static_cast<int>(kind) &&
		       now < session.ability_active_until;
	}

	// --- the hits (E.3-E.6) ---

	int world_runtime::half_health_strike_damage(const client_session& attacker, const client_session& target, int damage,
	                                             double now)
	{
		if (!special_ability_active(attacker, game::item_effect::ability_half_health_strike, now))
		{
			return damage;
		}
		// M4: after the resolve, at least half the target's current HP, never below the landed floor
		return std::max({damage, target.current_hp / half_health_strike_divisor, landed_damage_floor});
	}

	void world_runtime::apply_ability_status(const client_session& attacker, client_session& target, double now)
	{
		if (target.dead || !special_ability_active(attacker, game::item_effect::ability_status_on_hit, now))
		{
			return;
		}
		const effect_definition* effect = m_items.effect_of(attacker.ability_effect_id);
		const status_effect_definition* status =
			effect != nullptr ? m_spells.status_of(effect->status_effect_id) : nullptr;
		if (status == nullptr || status->positive)
		{
			return; // the boot refuses both (special_items_resolve); a live reload could still race it
		}
		// M5: never on a target that already holds it; no resist and no proc roll
		const auto held = [status](const active_status& live) { return live.status_effect_id == status->id; };
		if (std::ranges::any_of(target.statuses, held))
		{
			return;
		}
		const int duration_ms = static_cast<int>(std::lround(effect->value_min * units::milliseconds_per_second));
		const status_source source{.caster_id = attacker.entity.id()};
		if (apply_status(carrier_of(target), target.statuses, *status, 0, duration_ms, status->default_tick_ms, source,
		                 now))
		{
			broadcast_status_effects(target.entity.id(), target.statuses, now);
		}
	}

	void world_runtime::apply_ability_weapon_break(client_session& attacker, const client_session& target, double now)
	{
		if (!special_ability_active(target, game::item_effect::ability_break_attacker_weapon, now))
		{
			return;
		}
		for (hb::shared::net::inventory_item& item : attacker.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || def->item_type != static_cast<int>(game::item_type::weapon))
			{
				continue;
			}
			// E.5: through the one break path (hooks, auto-unequip); an indestructible weapon is untouched
			if (item.max_durability > 0 && item.current_durability > 0)
			{
				log::info("special items: character {}'s weapon (guid {}) broke on character {}'s armour",
				          attacker.character_id, item.guid, target.character_id);
				wear_item(attacker, item, item.current_durability);
			}
			return; // one equipped weapon at most
		}
	}

	// --- the worn bonuses (E.7-E.9) ---

	int world_runtime::worn_max_hp_penalty_pct(const client_session& session) const
	{
		int largest = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped || is_broken(item))
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			const effect_definition* penalty =
				def != nullptr ? m_items.equip_effect_of(*def, game::item_effect::max_hp_penalty_percent) : nullptr;
			if (penalty != nullptr)
			{
				largest = std::max(largest, penalty->value_min);
			}
		}
		return std::clamp(largest, 0, game::max_hp_penalty_percent_max);
	}

	int world_runtime::category_scaled_damage(const session_combat_profile& profile, const npc* target_npc, int raw) const
	{
		if (target_npc == nullptr || profile.category_damage_id == 0 ||
		    !m_creatures.in_category(target_npc->creature_id, profile.category_damage_id))
		{
			return raw;
		}
		const std::int64_t scaled = static_cast<std::int64_t>(raw) * (game::percent_whole + profile.category_damage_pct) /
		                            game::percent_whole;
		return static_cast<int>(std::min<std::int64_t>(scaled, std::numeric_limits<int>::max()));
	}

	int world_runtime::day_night_damage_bonus(const session_combat_profile& profile) const
	{
		// the global sky clock; a paused clock holds its phase
		return game::is_day_phase(m_sky.time01()) ? profile.day_damage_bonus : profile.night_damage_bonus;
	}

	// --- the boot faults (S.6) ---

	bool world_runtime::special_items_resolve(const item_service& items, const spell_service& spells,
	                                          const creature_service& creatures, std::string& fault)
	{
		const auto kind_in = [](int kind, game::item_effect first, game::item_effect last)
		{ return kind >= static_cast<int>(first) && kind <= static_cast<int>(last); };
		for (const auto& [id, item] : items.definitions())
		{
			int abilities = 0;
			bool battle_staff = false;
			for (const int effect_id : item.effect_ids)
			{
				const effect_definition* effect = items.effect_of(effect_id);
				battle_staff |= effect != nullptr && effect->kind == static_cast<int>(game::item_effect::cast_on_attack);
			}
			const bool weapon = item.item_type == static_cast<int>(game::item_type::weapon);
			for (const int effect_id : item.effect_ids)
			{
				const effect_definition* effect = items.effect_of(effect_id);
				if (effect == nullptr)
				{
					continue; // item_effects_resolve names an unknown row
				}
				const auto kind = static_cast<game::item_effect>(effect->kind);
				if (game::is_special_ability(kind))
				{
					++abilities;
					if (!item.is_equippable || effect->trigger != static_cast<int>(game::effect_trigger::on_equipped_use))
					{
						fault = std::format("items: '{}' (id {}) carries ability effect {} but is not equippable or the "
						                    "row is not on_equipped_use",
						                    item.item_name, id, effect->id);
						return false;
					}
				}
				// HB-0867: a status for 0 s reads as indefinite, a 0 percent is no bonus: both carry at least 1
				if ((kind == game::item_effect::ability_status_on_hit ||
				     kind == game::item_effect::damage_percent_vs_category) &&
				    effect->value_min < min_special_effect_value)
				{
					fault = std::format("items: '{}' (id {}) effect {} (kind {}) carries value {}; it needs at least {}",
					                    item.item_name, id, effect->id, effect->kind, effect->value_min,
					                    min_special_effect_value);
					return false;
				}
				if (kind == game::item_effect::ability_status_on_hit)
				{
					const status_effect_definition* status = spells.status_of(effect->status_effect_id);
					if (status == nullptr || status->positive)
					{
						fault = std::format("items: '{}' (id {}) effect {} names status {}, which is unknown or a boon",
						                    item.item_name, id, effect->id, effect->status_effect_id);
						return false;
					}
				}
				if (kind_in(effect->kind, game::item_effect::damage_bonus_by_day, game::item_effect::melee_reach_tiles) &&
				    !weapon)
				{
					fault = std::format("items: '{}' (id {}) carries weapon effect {} (kind {}) but is not a weapon",
					                    item.item_name, id, effect->id, effect->kind);
					return false;
				}
				if (kind == game::item_effect::melee_reach_tiles &&
				    (game::is_ranged_weapon(item.item_type, item.ammo_sub_type) || battle_staff))
				{
					fault = std::format("items: '{}' (id {}) carries a melee reach but is a ranged weapon or a battle staff",
					                    item.item_name, id);
					return false;
				}
				if (kind == game::item_effect::damage_percent_vs_category &&
				    !creatures.category_exists(effect->creature_category_id))
				{
					fault = std::format("items: '{}' (id {}) effect {} names creature category {}, which is unknown",
					                    item.item_name, id, effect->id, effect->creature_category_id);
					return false;
				}
			}
			if (abilities > 1)
			{
				fault = std::format("items: '{}' (id {}) carries {} special ability effects; one item has at most one",
				                    item.item_name, id, abilities);
				return false;
			}
		}
		return true;
	}

} // namespace hb::server
