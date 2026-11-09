#include "world_runtime.h"

#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The world runtime's status effects: the status rules, applying and stacking, wards and status ticks.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	// --- spells (.claude/design/plans/partial/spells.md) ---

	world_runtime::status_gates world_runtime::gates_of(const std::vector<active_status>& statuses) const
	{
		namespace game = hb::shared::game;

		status_gates gates;
		// One running product of speed factors (1.0 normal; legacy world 0078), starting at normal.
		double composed = game::speed_modifier_factor_normal;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away gates nothing; the sweep will expire it
			}
			gates = fold_action_gates(gates, *def);
			composed = fold_speed_factor(composed, def->speed_modifier_factor);
		}
		// ONE inversion for the whole entity, after every status has folded in.
		gates.speed_scale = speed_scale_of(composed);
		return gates;
	}

	world_runtime::status_gates world_runtime::fold_action_gates(status_gates running,
	                                                             const status_effect_definition& status)
	{
		// A gate is a permission, so the fold is OR: one status is enough and none can hand it back (spells.md
		// 4.50 items 15, 16, 19). Quantities compose differently (product, sum).
		running.blocks_move = running.blocks_move || status.blocks_move;
		running.blocks_attack = running.blocks_attack || status.blocks_attack;
		running.blocks_cast = running.blocks_cast || status.blocks_cast;
		running.blocks_pickup = running.blocks_pickup || status.blocks_pickup;
		// Two more permissions (legacy world 0101), folded the same way.
		running.concealed = running.concealed || status.hides_from_enemies;
		running.inverts_movement = running.inverts_movement || status.inverts_movement;
		// All-OR is not the rule for a future quantity field: a percentage sums, a factor multiplies with one
		// post-pass clamp, and ORing one silently makes the second application free.
		return running;
	}

	bool world_runtime::outcome_harms_subject(int kind, bool status_is_affliction)
	{
		namespace game = hb::shared::game;

		switch (static_cast<game::outcome_kind>(kind))
		{
		case game::outcome_kind::damage:
		case game::outcome_kind::drain_pool:
			// Both take something away; drain_pool is only ever authored negative-going (4.38).
			return true;
		case game::outcome_kind::apply_status:
			// The row answers it: status_effects.positive 0 is an affliction.
			return status_is_affliction;
		case game::outcome_kind::place_field:
			// A hazard is harm (unreachable today: a field acts on the map, not the occupants).
			return true;
		case game::outcome_kind::none:
		case game::outcome_kind::heal:
		case game::outcome_kind::restore_pool:
		case game::outcome_kind::satiate_hunger:
		case game::outcome_kind::remove_status:
		case game::outcome_kind::create_item:
		case game::outcome_kind::summon:
		case game::outcome_kind::teleport:
		case game::outcome_kind::teleport_to_aim:
		case game::outcome_kind::resurrect:
		case game::outcome_kind::scan_vitals:
		case game::outcome_kind::steal_ground_item:
		case game::outcome_kind::damage_durability:
			break;
		default:
			break;
		}
		// Everything else is not harm, by choice: a new kind is then visibly wrong on a self-cast rather than
		// silently skipped. damage_durability travels with a damage row, which carries the decision.
		return false;
	}

	double world_runtime::fold_speed_factor(double running, double authored)
	{
		// The product of every live status's factor (user, 2026-09-07: "All multiplications should be
		// cumulative"), per status not per stack, unclamped: speed_scale_of floors the product.
		return running * authored;
	}

	double world_runtime::speed_scale_of(double composed_factor)
	{
		namespace game = hb::shared::game;

		// The floor is a game rule (user, 2026-09-07: "a minimum of 0.25 speed would avoid the full stop"),
		// applied once to the product; a full stop is blocks_move's job. Increases are unbounded.
		const double applied = std::max(composed_factor, game::speed_modifier_factor_composed_minimum);
		// Back into action time (the reciprocal of speed): 0.667 stretches an action to 1.5x, the floor caps it at 4x.
		return game::speed_modifier_factor_normal / applied;
	}

	int world_runtime::status_physical_absorb_pct(const std::vector<active_status>& statuses) const
	{
		// Summed (a quantity, not a factor); combat_resolve's absorb cap bounds the result.
		int bonus = 0;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away grants nothing; the sweep will expire it
			}
			bonus += def->physical_absorb_pct;
		}
		return bonus;
	}

	bool world_runtime::status_jumbles_chat(const std::vector<active_status>& statuses) const
	{
		// Almost every speaker carries no status, so this is usually an empty-vector test.
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def != nullptr && def->jumbles_chat)
			{
				return true;
			}
		}
		return false;
	}

	double world_runtime::catalog_protection_scale(const spell_service& catalog,
	                                               const std::vector<active_status>& statuses,
	                                               const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;

		// Protections multiply what they let through (two 30s leave 0.49); 100 leaves 0.0, reported as immune.
		// One pass by aspect membership over the load-time closure (legacy world 0112); the list is sparse.
		double scale = 1.0;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = catalog.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue;
			}
			for (const status_effect_definition::damage_modifier& modifier : def->damage_modifiers)
			{
				if (!carried.contains(modifier.aspect))
				{
					continue;
				}
				scale = fold_protection_scale(scale, modifier.protection_pct);
			}
		}
		return std::clamp(scale, 0.0, 1.0);
	}

	double world_runtime::fold_protection_scale(double running, int protection_pct)
	{
		namespace game = hb::shared::game;

		// The inversion (legacy world 0078): a row says what is stopped, callers need what gets through.
		const int protection =
			std::clamp(protection_pct, game::magic_protection_pct_none, game::magic_protection_pct_immune);
		return running * static_cast<double>(game::magic_protection_pct_immune - protection) / percent_full;
	}

	bool world_runtime::protection_blocks_status(double protection_scale)
	{
		// One point, not a curve (see the declaration): only a remainder of zero stops a rider.
		return protection_scale <= 0.0;
	}

	int world_runtime::protection_scaled_damage(int amount, double protection_scale)
	{
		// One rounding rule for every warded quantity (spells.md 4.68): nearest, and no floor, so 0.0 is immunity.
		return static_cast<int>(std::lround(static_cast<double>(amount) * protection_scale));
	}

	double world_runtime::catalog_damage_output_scale(const spell_service& catalog,
	                                                  const std::vector<active_status>& statuses,
	                                                  const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;

		// The mirror of the protection walk on the output column (Berserk, spells.md 4.50 item 18); sparse, so
		// no entry is no change. Unclamped: the per-row floor is applied at load.
		double scale = game::damage_modifier_factor_normal;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = catalog.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away scales nothing; the sweep will expire it
			}
			for (const status_effect_definition::damage_modifier& modifier : def->damage_modifiers)
			{
				if (!carried.contains(modifier.aspect))
				{
					continue;
				}
				scale = fold_damage_output_factor(scale, modifier.damage_modifier_factor);
			}
		}
		return scale;
	}

	double world_runtime::fold_damage_output_factor(double running, double authored)
	{
		// A product, so boons compound (two +50% give 2.25x); no floor or ceiling, since 0.0 means "deals nothing".
		return running * authored;
	}

	int world_runtime::scale_damage_output(int raw, double factor)
	{
		// Nearest, not floored at 1 (that floor is the physical resolve's); a factor of exactly 1.0 returns raw.
		if (raw <= 0)
		{
			return 0;
		}
		return static_cast<int>(std::lround(static_cast<double>(raw) * factor));
	}

	bool world_runtime::damage_breaks_status(int delta, bool breaks_on_damage)
	{
		// Only a negative delta, as for the cast cancel: a heal or zero blow releases no hold (4.50 item 15).
		return breaks_on_damage && delta < 0;
	}

	bool world_runtime::status_breaks_on(const status_effect_definition& definition, status_break_cause cause)
	{
		// A switch with no default, so a fourth cause is a compile error rather than a silent false.
		switch (cause)
		{
		case status_break_cause::damage:
			return definition.breaks_on_damage;
		case status_break_cause::cast:
			return definition.breaks_on_cast;
		case status_break_cause::attack:
			return definition.breaks_on_attack;
		}
		// An out-of-range cause breaks nothing.
		return false;
	}

	bool world_runtime::break_statuses_for(status_carrier carrier, std::vector<active_status>& statuses,
	                                       status_break_cause cause)
	{
		// A status whose catalog row went away is left alone; guessing would delete it on a content edit.
		const auto breaks = [this, cause](std::vector<active_status>& list)
		{
			return std::erase_if(list,
			                     [this, cause](const active_status& live)
			                     {
				                     const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
				                     return def != nullptr && status_breaks_on(*def, cause);
			                     }) > 0;
		};
		return end_statuses(carrier, statuses, end_reason_of(cause), breaks);
	}

	world_runtime::status_end_reason world_runtime::end_reason_of(status_break_cause cause)
	{
		switch (cause)
		{
		case status_break_cause::damage:
			return status_end_reason::broken_by_damage;
		case status_break_cause::cast:
			return status_end_reason::broken_by_cast;
		case status_break_cause::attack:
			return status_end_reason::broken_by_attack;
		}
		return status_end_reason::broken_by_damage;
	}

	bool world_runtime::break_statuses_on_damage(status_carrier carrier, std::vector<active_status>& statuses,
	                                             int delta)
	{
		// Called from the damage funnel, like the cast cancel (spells.md 4.35a2); the delta goes through
		// damage_breaks_status so production runs the rule the self-test drives.
		if (!damage_breaks_status(delta, true))
		{
			return false; // a heal, or a zero blow: nothing was taken, so nothing is released
		}
		return break_statuses_for(carrier, statuses, status_break_cause::damage);
	}

	bool world_runtime::break_statuses_on_cast(status_carrier carrier, std::vector<active_status>& statuses)
	{
		// No filter: starting the cast is the whole event.
		return break_statuses_for(carrier, statuses, status_break_cause::cast);
	}

	bool world_runtime::break_statuses_on_attack(status_carrier carrier, std::vector<active_status>& statuses)
	{
		// No filter, by decision: a mimed punch frees nobody from a hold but still costs a concealment.
		return break_statuses_for(carrier, statuses, status_break_cause::attack);
	}

	world_runtime::status_carrier world_runtime::carrier_of(const client_session& session)
	{
		return status_carrier{session.entity.id(), false};
	}

	world_runtime::status_carrier world_runtime::carrier_of(const npc& subject)
	{
		return status_carrier{subject.entity.id(), true};
	}

	bool world_runtime::end_statuses([[maybe_unused]] status_carrier carrier, std::vector<active_status>& statuses,
	                                 [[maybe_unused]] status_end_reason reason,
	                                 const std::function<bool(std::vector<active_status>&)>& remove)
	{
		// Nothing carried, nothing to end: the common case costs one test. The status hooks fire here (HB-0395).
		if (statuses.empty())
		{
			return false;
		}
#ifdef DEF_CLAUDE_TESTING
		const std::size_t before = statuses.size();
#endif
		const bool changed = remove(statuses);
#ifdef DEF_CLAUDE_TESTING
		m_funnel_record.statuses_ended[static_cast<std::size_t>(reason)] += before - statuses.size();
#endif
		return changed;
	}

	bool world_runtime::end_statuses_at_death(status_carrier carrier, std::vector<active_status>& statuses)
	{
		const auto status_of = [this](int status_effect_id)
		{
			return m_spells.status_of(status_effect_id);
		};
		const auto shed = [&status_of](std::vector<active_status>& list)
		{
			return shed_statuses_at_death(list, status_of);
		};
		return end_statuses(carrier, statuses, status_end_reason::death, shed);
	}

	bool world_runtime::status_survives_death(const status_effect_definition* definition)
	{
		// Only a row that says so survives (spells.md 4.79); a missing row does not, failing toward death's rule.
		return definition != nullptr && definition->persists_through_death;
	}

	bool world_runtime::shed_statuses_at_death(std::vector<active_status>& statuses,
	                                           const std::function<const status_effect_definition*(int)>& status_of)
	{
		// erase_if keeps the survivors in applied order.
		const std::size_t before = statuses.size();
		std::erase_if(statuses,
		              [&status_of](const active_status& live)
		              { return !status_survives_death(status_of(live.status_effect_id)); });
		return statuses.size() != before;
	}

	bool world_runtime::status_expired(double expires_at, double now)
	{
		// The indefinite sentinel is tested first, or the naive comparison expires it on the first sweep.
		if (expires_at <= status_indefinite_expiry)
		{
			return false;
		}
		return expires_at <= now;
	}

	bool world_runtime::expiry_outlasts(double candidate, double current)
	{
		// The sentinel 0.0 sorts below every deadline while meaning later than all of them.
		if (current <= status_indefinite_expiry)
		{
			return false; // nothing outlasts forever - not even another forever, which changes nothing
		}
		if (candidate <= status_indefinite_expiry)
		{
			return true; // forever outlasts every deadline
		}
		return candidate > current;
	}

	// --- statuses (.claude/design/plans/partial/spell_effects.md sect. 7) ---

	bool world_runtime::apply_status(status_carrier carrier, std::vector<active_status>& statuses,
	                                 const status_effect_definition& status, int magnitude, int duration_ms,
	                                 int tick_ms, const status_source& source, double now, int magnitude_min)
	{
		namespace game = hb::shared::game;
#ifdef DEF_CLAUDE_TESTING
		m_funnel_record.last_applied_to = carrier;
#endif

		// Zero is INDEFINITE (user, 2026-09-08: Invisibility "doesn't expire"); a negative duration is an
		// authoring mistake and lands nothing.
		if (duration_ms < 0)
		{
			return false;
		}
		// HB-0638: an affliction never lands on an invulnerable creature, whatever route it came by.
		if (const npc* subject = carrier.creature ? find_npc(carrier.id) : nullptr;
		    !status.positive && subject != nullptr && refuses_harm(*subject))
		{
			return false;
		}
		// Exclusive groups: the ARRIVAL loses (spells.md 4.46), so a cheap shield cannot downgrade a strong one.
		// handle_spell_release refuses before the mana; this enforces it on every other route.
		if (const status_effect_definition* rival = live_exclusive_rival(statuses, status); rival != nullptr)
		{
			log::debug("statuses: '{}' refused - '{}' already holds exclusive group {}", status.internal_name,
			           rival->internal_name, status.exclusive_group);
			return false;
		}

		// The indefinite sentinel, never `now + 0` (a deadline already past); see active_status::expires_at.
		const double expires_at = duration_ms > 0 ? now + static_cast<double>(duration_ms) / units::milliseconds_per_second
		                                          : status_indefinite_expiry;
		const double status_tick_seconds = status_tick_seconds_of(tick_ms);
		const auto found = std::find_if(statuses.begin(), statuses.end(), [&status](const active_status& live)
		                                { return live.status_effect_id == status.id; });
		if (found == statuses.end())
		{
			if (statuses.size() >= hb::shared::net::max_active_statuses)
			{
				return false; // the wire cannot carry more; refusing beats carrying an invisible one
			}
			statuses.push_back(
				fresh_active_status(status.id, magnitude, expires_at, status_tick_seconds, source, now));
			statuses.back().magnitude_min = std::max(hb::shared::game::status_tick_roll_min, magnitude_min);
			return true;
		}

		// Already carried: the STATUS's reapply policy decides. The tick min follows the magnitude kept (HB-0840): the
		// arrival's when it overwrote or out-ranked the live one.
		const int magnitude_before = found->magnitude;
		const bool changed =
			reapply_active_status(*found, status, magnitude, expires_at, status_tick_seconds, source, now);
		const bool arrival_kept =
			status.reapply_policy == static_cast<int>(hb::shared::game::reapply_policy::overwrite) ||
			(status.reapply_policy == static_cast<int>(hb::shared::game::reapply_policy::strongest) &&
			 found->magnitude != magnitude_before);
		if (changed && arrival_kept)
		{
			found->magnitude_min = std::max(hb::shared::game::status_tick_roll_min, magnitude_min);
		}
		return changed;
	}

	double world_runtime::status_tick_seconds_of(int tick_ms)
	{
		// A row's milliseconds to loop seconds; 0 or less is not periodic.
		return tick_ms > 0 ? static_cast<double>(tick_ms) / units::milliseconds_per_second : 0.0;
	}

	std::uint32_t world_runtime::status_tick_wire_ms(double tick_seconds)
	{
		// Rounded, never truncated (spells.md 4.78): a double quotient can land a hair under its integer (372
		// intervals below a minute, the first at 1001 ms).
		if (tick_seconds <= 0.0)
		{
			return 0;
		}
		return static_cast<std::uint32_t>(std::clamp<std::int64_t>(std::llround(tick_seconds * units::milliseconds_per_second), 0,
		                                                            std::numeric_limits<std::uint32_t>::max()));
	}

	int world_runtime::graze_paid(int rolled, double share)
	{
		// Nearest, no floor: a 5% share deals 5%, even 0. A status floors afterwards (landed_status_magnitude).
		return static_cast<int>(std::lround(static_cast<double>(rolled) * share));
	}

	int world_runtime::landed_status_magnitude(int authored_max, int scaled)
	{
		// An authored magnitude never lands below the tick minimum (legacy world 0115, spells.md 4.78): a 0 never
		// ticks and would overwrite a live poison. No authored magnitude stays 0, the wire's "none".
		if (authored_max <= 0)
		{
			return 0;
		}
		return std::max(hb::shared::game::status_tick_roll_min, scaled);
	}

	active_status world_runtime::fresh_active_status(int status_effect_id, int magnitude, double expires_at,
	                                                 double tick_seconds, const status_source& source, double now)
	{
		active_status fresh;
		fresh.status_effect_id = status_effect_id;
		fresh.magnitude = magnitude;
		fresh.stacks = 1;
		fresh.expires_at = expires_at;
		fresh.tick_interval = tick_seconds;
		fresh.next_tick_at = tick_seconds > 0.0 ? now + tick_seconds : 0.0;
		fresh.source = source;
		return fresh;
	}

	void world_runtime::overwrite_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
	                                            const status_source& source, double now)
	{
		live.magnitude = magnitude;
		live.expires_at = expires_at;
		live.tick_interval = tick_seconds;
		live.next_tick_at = tick_seconds > 0.0 ? now + tick_seconds : 0.0;
		// The arrival's provenance too (spells.md 4.74): after an overwrite the status IS the arrival.
		live.source = source;
	}

	bool world_runtime::strongest_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
	                                            const status_source& source, double now)
	{
		// A re-cast keeps the strongest and the longest (user, 2026-09-10; spells.md 4.81), each half decided
		// apart, so a weak re-cast is no cheap cure.
		const active_status before = live;

		// The magnitude, with the source and cadence of whichever application supplied it; a tie goes to the arrival.
		if (magnitude >= live.magnitude)
		{
			live.magnitude = magnitude;
			live.source = source;
			live.tick_interval = tick_seconds;
			// Never later than a tick already due, or re-applying faster than the interval would stop it ticking.
			if (tick_seconds <= 0.0)
			{
				live.next_tick_at = 0.0; // the application kept does not tick
			}
			else if (before.next_tick_at > 0.0)
			{
				live.next_tick_at = std::min(before.next_tick_at, now + tick_seconds);
			}
			else
			{
				live.next_tick_at = now + tick_seconds;
			}
		}
		// The later expiry, through expiry_outlasts so the indefinite sentinel orders correctly.
		if (expiry_outlasts(expires_at, live.expires_at))
		{
			live.expires_at = expires_at;
		}
		// STACKS ARE NOT TOUCHED; Poison and Burn author max_stacks 1.
		return live.magnitude != before.magnitude || live.expires_at != before.expires_at ||
		       live.tick_interval != before.tick_interval || live.next_tick_at != before.next_tick_at ||
		       live.source.caster_id != before.source.caster_id || live.source.spell_id != before.source.spell_id ||
		       live.source.cast_id != before.source.cast_id || live.source.field_id != before.source.field_id;
	}

	bool world_runtime::reapply_active_status(active_status& live, const status_effect_definition& status, int magnitude,
	                                          double expires_at, double tick_seconds, const status_source& source,
	                                          double now)
	{
		namespace game = hb::shared::game;

		// Apply_status's already-carried half (spells.md 4.81). An unknown policy is refused and logged (hard rule
		// 9), tested on the integer before the u8 cast could wrap it.
		if (!game::is_known_reapply_policy(status.reapply_policy))
		{
			log::error("statuses: '{}' (id {}) carries reapply_policy {}, which names no policy - the reapply is refused",
			           status.internal_name, status.id, status.reapply_policy);
			return false;
		}
		switch (static_cast<game::reapply_policy>(status.reapply_policy))
		{
		case game::reapply_policy::refuse:
			// the 1999 default (the ICE handler): a second freeze is dropped, silently
			return false;
		case game::reapply_policy::refresh:
			return refresh_active_status(live, expires_at);
		case game::reapply_policy::overwrite:
			// "The arrival wins", across the indefinite sentinel both ways, so no expiry_outlasts here. The
			// magnitude is already floored (spells.md 4.78).
			overwrite_active_status(live, magnitude, expires_at, tick_seconds, source, now);
			return true;
		case game::reapply_policy::stack:
			return stack_active_status(live, status.max_stacks, expires_at);
		case game::reapply_policy::strongest:
			// The worse of the two for the carrier, each half on its own (spells.md 4.81).
			return strongest_active_status(live, magnitude, expires_at, tick_seconds, source, now);
		}
		return false;
	}

	bool world_runtime::refresh_active_status(active_status& live, double expires_at)
	{
		// Keep the magnitude, extend the clock, never shorten it (expiry_outlasts handles the sentinel).
		if (!expiry_outlasts(expires_at, live.expires_at))
		{
			return false;
		}
		live.expires_at = expires_at;
		return true;
	}

	bool world_runtime::stack_active_status(active_status& live, int max_stacks, double expires_at)
	{
		bool changed = false;
		if (live.stacks < max_stacks)
		{
			++live.stacks;
			changed = true;
		}
		// the same never-shorten rule refresh states, and the same sentinel-aware comparison
		return refresh_active_status(live, expires_at) || changed;
	}

	status_source world_runtime::cast_status_source(const pending_cast& pending)
	{
		// A cast applies directly: no field in the chain.
		return status_source{pending.caster_id, pending.spell.id, pending.cast_id, 0};
	}

	status_source world_runtime::field_status_source(const ground_field& field)
	{
		// spell_id is the field's own snapshot, never re-read from the catalog.
		return status_source{field.caster_id, field.spell_id, field.cast_id, field.field_id};
	}

	std::string world_runtime::describe_status_source(const status_source& source)
	{
		return std::format("caster {} spell {} cast {} field {}", source.caster_id, source.spell_id, source.cast_id,
		                   source.field_id);
	}

	const status_effect_definition* world_runtime::live_exclusive_rival(
		const std::vector<active_status>& statuses, const status_effect_definition& status) const
	{
		if (status.exclusive_group == 0)
		{
			// exclusive_group 0 shares the slot with nothing (freeze keeps stacking).
			return nullptr;
		}
		for (const active_status& live : statuses)
		{
			const status_effect_definition* other = m_spells.status_of(live.status_effect_id);
			// A different status only: re-applying the SAME one is reapply_policy's decision.
			if (other != nullptr && other->id != status.id && other->exclusive_group == status.exclusive_group)
			{
				return other;
			}
		}
		return nullptr;
	}

	bool world_runtime::exclusive_ward_blocked(client_session& caster, const spell_definition& spell,
	                                           int aim_x, int aim_y, bool safe_attack, bool force_held, double now,
	                                           std::string& why)
	{
		namespace game = hb::shared::game;

		// The 4.46 gate, before the mana (1999 charged it and did nothing, Game.cpp:19327). It relies on the
		// caller resolving named ids to the entity's tile (4.56); ground-aimed wards would otherwise miss.
		why.clear();
		std::vector<game::tile_coord> tiles;
		// Filled by the collector and unread: this gate asks only how big the footprint is.
		std::vector<tile_source> sources;
		std::vector<tile_occupancy> occupants;
		for (const spell_outcome_def& outcome : spell.outcomes)
		{
			if (static_cast<game::outcome_kind>(outcome.kind) != game::outcome_kind::apply_status)
			{
				continue;
			}
			if (outcome.roll_group != 0)
			{
				// A grouped outcome is a maybe (drawn after this gate); only certainties refuse.
				continue;
			}
			const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
			if (status == nullptr || status->exclusive_group == 0)
			{
				continue; // an unknown row applies nothing, and an ungrouped status shares its slot with nobody
			}
			if (is_multi_strike(outcome))
			{
				// A volley names nobody (spells.md 4.48 vs 4.46): strikes scatter at resolve, so it is never gated.
				continue;
			}
			tiles.clear();
			sources.clear();
			collect_outcome_tiles({caster.entity.tile_x(), caster.entity.tile_y()}, spell, outcome, aim_x, aim_y, tiles,
			                      sources);
			if (tiles.size() != determinate_footprint_tiles)
			{
				// A multi-tile footprint is not gated: the caster picked no one target (the four wards are single-tile,
				// migration 0064).
				continue;
			}
			occupants.clear();
			collect_tile_occupants(caster.map_id, tiles.front().x, tiles.front().y, now, occupants);

			// Refused only when EVERY reachable occupant is blocked: an empty tile is a legal cast (0064), and one
			// unwarded occupant of a straddled tile (4.4b) still gives the cast somewhere to land.
			int reachable = 0;
			int blocked = 0;
			const status_effect_definition* first_rival = nullptr;
			std::uint32_t first_blocked_id = 0;
			for (const tile_occupancy& who : occupants)
			{
				const std::uint32_t victim_id =
					who.player != nullptr ? who.player->entity.id() : who.creature->entity.id();
				// Mirrors the resolver's skips, so the gate only judges entities the cast would reach.
				const bool offensive = spell.category == static_cast<int>(game::spell_category::offensive);
				// The resolver's self-skip: here only affliction statuses harm, and a ward is not one.
				if (victim_id == caster.entity.id() &&
				    (!spell.can_target_self ||
				     (safe_attack && outcome_harms_subject(outcome.kind, !status->positive))))
				{
					continue;
				}
				if (offensive && victim_id != caster.entity.id())
				{
					const game::attack_permission permission = game::attack_permission_of(
						game::identity_of_player(caster.entity),
						who.player != nullptr ? game::identity_of_player(who.player->entity)
						                      : game::identity_of_creature(who.creature->entity),
						m_combat.pvp);
					if (!spell_may_strike(permission, safe_attack, force_held, spell.can_target_friendly))
					{
						continue;
					}
				}
				// HB-0638: an invulnerable creature is skipped here as the resolver skips it, so no mana is spent on one.
				if (who.creature != nullptr && !status->positive && refuses_harm(*who.creature))
				{
					continue;
				}
				++reachable;

				const std::vector<active_status>& live =
					who.player != nullptr ? who.player->statuses : who.creature->statuses;
				const status_effect_definition* rival = live_exclusive_rival(live, *status);
				if (rival == nullptr && static_cast<game::reapply_policy>(status->reapply_policy) ==
				                            game::reapply_policy::refuse)
				{
					// The same status re-cast is reapply_policy's call (migration 0061: the wards refresh); a `refuse`
					// row is refused here, before the mana.
					const auto same = std::find_if(live.begin(), live.end(),
					                               [status](const active_status& carried)
					                               { return carried.status_effect_id == status->id; });
					if (same != live.end())
					{
						rival = status;
					}
				}
				if (rival != nullptr)
				{
					++blocked;
					if (first_rival == nullptr)
					{
						first_rival = rival;
						first_blocked_id = victim_id;
					}
				}
			}
			if (reachable > 0 && blocked == reachable && first_rival != nullptr)
			{
				why = std::format("'{}' would ward entity {} at ({}, {}), which already carries '{}' from "
				                  "exclusive group {}",
				                  status->internal_name, first_blocked_id, tiles.front().x, tiles.front().y,
				                  first_rival->internal_name, status->exclusive_group);
				return true;
			}
		}
		return false;
	}

	hb::shared::net::entity_status_effects world_runtime::build_status_effects(
		std::uint32_t object_id, const std::vector<active_status>& statuses, double now)
	{
		hb::shared::net::entity_status_effects message;
		message.object_id = object_id;
		message.statuses.reserve(std::min(statuses.size(), hb::shared::net::max_active_statuses));
		for (const active_status& live : statuses)
		{
			if (message.statuses.size() >= hb::shared::net::max_active_statuses)
			{
				break;
			}
			hb::shared::net::active_status_entry entry;
			entry.status_effect_id = static_cast<std::uint16_t>(live.status_effect_id);
			// remaining_ms is 64-bit (spells.md 4.41). An indefinite status reports 0, which the client reads as
			// untimed (no countdown pie); stated explicitly rather than reached by arithmetic.
			const double remaining = live.expires_at <= status_indefinite_expiry
			                             ? 0.0
			                             : std::max(0.0, live.expires_at - now) * units::milliseconds_per_second;
			entry.remaining_ms = static_cast<std::uint64_t>(remaining);
			entry.stacks = static_cast<std::uint8_t>(std::clamp(live.stacks, 1, max_wire_stacks));
			// The live magnitude each tick rolls against (spells.md 4.78), fixed at landing; 0 is "none".
			entry.magnitude = static_cast<std::int32_t>(live.magnitude);
			// The interval via status_tick_wire_ms, the exact inverse of apply_status; 0 is "not periodic".
			entry.tick_ms = status_tick_wire_ms(live.tick_interval);
			message.statuses.push_back(entry);
		}
		return message;
	}

	void world_runtime::broadcast_status_effects(std::uint32_t object_id,
	                                             const std::vector<active_status>& statuses, double now)
	{
		// Concealment is reconciled here, where every status change funnels, and before the broadcast so a
		// viewer who lost sight is dropped from known_ids first.
		refresh_concealment(object_id, statuses);
		mark_combat_profile_stale(object_id); // HB-0770: a status may carry physical absorb
		// The complete set, always: the client replaces wholesale, so an empty list announces an expiry.
		broadcast_to_observers_of(object_id, build_status_effects(object_id, statuses, now).serialize(), true);
	}

	hb::shared::net::spell_hit world_runtime::make_status_tick_hit(std::uint32_t victim_id,
	                                                               std::uint32_t source_id, int applied,
	                                                               bool killed)
	{
		namespace game = hb::shared::game;

		hb::shared::net::spell_hit hit;
		hit.cast_id = 0; // there is no cast; 0 is already this project's word for that
		hit.caster_id = source_id;
		hit.target_id = victim_id;
		hit.spell_id = 0; // a status is not a spell
		// Element 0 is Magic (spells.md 4.73b), how the wards judge a tick; the client keys on spell_id 0.
		hit.element = static_cast<std::uint8_t>(game::damage_element::magic);
		hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
		hit.killed = killed ? 1 : 0;
		hit.splash = 0; // a tick has no footprint, so it is never the splashed part of one
		hit.amount = applied;
		return hit;
	}

	hb::shared::net::spell_hit world_runtime::status_tick_evaded_hit(std::uint32_t victim_id,
	                                                                 std::uint32_t source_id)
	{
		hb::shared::net::spell_hit hit = make_status_tick_hit(victim_id, source_id, 0, false);
		hit.result = static_cast<std::uint8_t>(hb::shared::game::spell_hit_result::evaded);
		return hit;
	}

	std::optional<hb::shared::net::spell_hit> world_runtime::status_tick_announcement(std::uint32_t victim_id,
	                                                                                 std::uint32_t source_id,
	                                                                                 int applied, bool killed)
	{
		// A tick that took nothing says nothing; note_tick still logs it.
		if (applied <= 0)
		{
			return std::nullopt;
		}
		return make_status_tick_hit(victim_id, source_id, applied, killed);
	}

	int world_runtime::status_tick_payable(int amount, int floor_hp, int current_hp)
	{
		// damage_floor_hp above 0 is poison's (never below it); 0 is burn's (kills). Asked of the warded amount.
		return floor_hp > 0 ? std::min(amount, std::max(0, current_hp - floor_hp)) : amount;
	}

	bool world_runtime::status_tick_comes_due(active_status& live, double now)
	{
		if (live.tick_interval <= 0.0 || live.next_tick_at <= 0.0 || now < live.next_tick_at)
		{
			return false; // not periodic, or not yet
		}
		live.next_tick_at = now + live.tick_interval;
		return true;
	}

	bool world_runtime::creature_takes_status_ticks(const npc& subject)
	{
		// Alive is the whole test: every living state ticks alike (see the declaration).
		return !subject.dead;
	}

	bool world_runtime::player_takes_status_ticks(const client_session& session)
	{
		// The player half: alive is the whole of it (spells.md 4.79); a tick on a body would be a second kill.
		return !session.dead;
	}

	void world_runtime::tick_status_effects(double now)
	{
		// One sweep over entities that carry a status. Due ticks are gathered, then applied: a killing tick
		// sheds the vector being walked (burn has no floor, legacy world 0088).
		std::vector<due_status_tick> due;

		// A periodic tick announces itself (user, 2026-09-07: poison damage was invisible) as a landed spell_hit
		// with cast_id 0, spell_id 0 and element 0 (magic); a tick that took nothing sends nothing (4.68).
		const auto announce_status_tick = [this](std::uint32_t victim_id, std::uint32_t source_id, int applied,
		                                         bool killed)
		{
			// status_tick_announcement owns the "nothing for nothing" rule, so the self-test pins it.
			if (const std::optional<hb::shared::net::spell_hit> hit =
			        status_tick_announcement(victim_id, source_id, applied, killed))
			{
				broadcast_spell_hit(*hit);
			}
		};

		// One debug line per due tick, even a nullified one, since the client hears nothing for those.
		const auto note_tick = [](std::string_view kind, std::uint32_t victim_id, std::string_view status_name,
		                          int rolled, double magic_scale, int applied, int hp_before, int hp_after,
		                          bool killed, const status_source& source)
		{
			// The chain of command on every tick (spells.md 4.74).
			log::debug("status tick: {} {} '{}' rolled {} magic x{:.2f} paid {} hp {}->{}{}{} [{}]", kind, victim_id,
			           status_name, rolled, magic_scale, applied, hp_before, hp_after,
			           applied == 0 && magic_scale <= 0.0 ? " NULLIFIED" : "", killed ? " KILLED" : "",
			           describe_status_source(source));
		};

		// takes_ticks is the carrier's own gate, and damage answers whether it killed (spells.md 4.79): a status
		// can outlive its carrier's death.
		// worn_scale_of answers a player's worn Magic-element absorb remainder (HB-0488), asked only when a tick is due.
		const auto sweep = [&](std::vector<active_status>& statuses, status_carrier carrier, bool takes_ticks,
		                       auto&& worn_scale_of, auto&& damage)
		{
			if (statuses.empty())
			{
				return;
			}
			due.clear();
			std::vector<int> shaken; // G.5: weapon poisons shaken off on this sweep's ticks, ended with the expired
			// The victim's wards scale a tick (spells.md 4.68; user, 2026-09-08: "absolute means absolute"): scaled,
			// not dispelled, judged as magic_pass_aspects (0112). Computed once, lazily.
			std::optional<double> magic_scale;
			for (active_status& live : statuses)
			{
				// Roll [magnitude_min, magnitude] (status_tick_roll_min unless a Poisonous weapon set it), floored at
				// damage_floor_hp (poison 1: "should not kill", user 2026-09-10; burn 0). The carrier's movement is
				// never asked.
				if (!status_tick_comes_due(live, now))
				{
					continue;
				}
				// A corpse takes no tick but its clock runs (spells.md 4.79), so a revived body gets no backlog.
				if (!takes_ticks)
				{
					continue;
				}
				if (live.magnitude > 0)
				{
					const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
					if (!magic_scale.has_value())
					{
						magic_scale =
							catalog_protection_scale(m_spells, statuses, hb::shared::game::magic_pass_aspects()) *
							worn_scale_of();
					}
					const int rolled = m_roll.range(std::min(live.magnitude_min, live.magnitude), live.magnitude);
					due.push_back({rolled, protection_scaled_damage(rolled, *magic_scale),
					               def != nullptr ? def->damage_floor_hp : 0, live.source,
					               def != nullptr ? std::string_view(def->internal_name)
					                              : std::string_view("(unknown)")});
					// G.5 (1999): after its tick, a weapon poison is shaken off at its landing's chance
					constexpr int lowest_percent_draw = 1; // the shake draw is a d100, [1, 100]
					if (live.shake_pct > 0 &&
					    m_roll.range(lowest_percent_draw, hb::shared::game::percent_whole) <= live.shake_pct)
					{
						shaken.push_back(live.status_effect_id);
					}
				}
			}
			for (const due_status_tick& tick : due)
			{
				// The remainder is handed down, so the log prints the scale the amount used; always set by now.
				if (damage(tick, magic_scale.value_or(1.0)))
				{
					// The tick killed: the rest are not paid to the corpse, and expiry waits for the next sweep
					// (a status can survive the death, spells.md 4.79).
					return;
				}
			}
			// Through status_expired, never `expires_at <= now`, which is true for an indefinite status.
			const auto expire = [now, &shaken](std::vector<active_status>& list)
			{
				return std::erase_if(list, [now, &shaken](const active_status& live)
				                     {
					                     return status_expired(live.expires_at, now) ||
					                            std::ranges::find(shaken, live.status_effect_id) != shaken.end();
				                     }) > 0;
			};
			if (end_statuses(carrier, statuses, status_end_reason::expired, expire))
			{
				// the complete set; an empty list announces the expiry
				broadcast_status_effects(carrier.id, statuses, now);
			}
		};

		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			// A graced arrival takes no tick, as a corpse does not: the clocks run, so no backlog lands after.
			sweep(session.statuses, carrier_of(session),
			      player_takes_status_ticks(session) && !arrival_protected(session, now),
			      [&] { return worn_element_scale(session, hb::shared::game::magic_pass_aspects()); },
			      [&](const due_status_tick& tick, double magic_scale)
			      {
				      // The floor is asked of the warded amount.
				      const int applied = status_tick_payable(tick.amount, tick.floor_hp, session.current_hp);
				      // Read before the health call: a kill retires the body (kill_player only marks dead).
				      const std::uint32_t victim_id = session.entity.id();
				      const int hp_before = session.current_hp;
				      health_outcome outcome;
				      if (applied > 0)
				      {
					      // A tick kill of a player is judged like a spell kill (spells.md 4.74), through the source's
					      // live session; a logged-out source or the victim's own fire judges nobody.
					      outcome = apply_health_delta(session, -applied,
					                                   health_source{find_session(tick.source.caster_id),
					                                                 tick.source.caster_id},
					                                   nullptr, now, damage_delivery::status_tick);
				      }
				      // Gain 4 (HB-0490): a poison tick that took HP is +1. A resisted tick (+2) needs a per-tick resist
				      // roll, which does not exist; it would sit before apply_health_delta above.
				      if (outcome.damage > 0 && tick.status_name == cure_poison_status_name)
				      {
					      static_cast<void>(raise_mastery(session, mastery_for_gain(mastery_gain_type::poison),
					                                      mastery_units_attempt));
				      }
				      // After the health call: bar first, number second (the funnel's), as every damage site.
				      announce_status_tick(victim_id, tick.source.caster_id, outcome.damage, outcome.killed);
				      note_tick("player", victim_id, tick.status_name, tick.rolled, magic_scale, outcome.damage,
				                hp_before, session.current_hp, outcome.killed, tick.source);
				      return outcome.killed;
			      });
		}
		// A status keeps its carrier awake, so the awake list and the corpses hold every creature that has one.
		m_status_ids.assign(m_activity.awake().begin(), m_activity.awake().end());
		m_status_ids.insert(m_status_ids.end(), m_activity.corpses().begin(), m_activity.corpses().end());
		constexpr double creature_worn_scale = 1.0; // creatures wear no absorb gear
		for (const std::uint32_t status_id : m_status_ids)
		{
			npc* listed = find_npc(status_id);
			if (listed == nullptr)
			{
				continue;
			}
			npc& subject = *listed;
			// creature_takes_status_ticks gates the ticks, not the walk (spells.md 4.79), and ignores movement.
			sweep(subject.statuses, carrier_of(subject), creature_takes_status_ticks(subject),
			      [] { return creature_worn_scale; },
			      [&](const due_status_tick& tick, double magic_scale)
			      {
				      const int applied = status_tick_payable(tick.amount, tick.floor_hp, subject.current_hp);
				      const std::uint32_t victim_id = subject.entity.id();
				      const int hp_before = subject.current_hp;
				      // A leash-pulled creature evades a tick whose source is outside its spawn leash (HB-0272).
				      if (applied > 0 && strike_evaded(subject, tick.source.caster_id))
				      {
					      broadcast_spell_hit(status_tick_evaded_hit(victim_id, tick.source.caster_id));
					      log::debug("status tick: npc {} '{}' EVADED - leash pull [{}]", victim_id, tick.status_name,
					                 describe_status_source(tick.source));
					      return false;
				      }
				      health_outcome outcome;
				      if (applied > 0)
				      {
					      // No session for a creature victim: a status kill grants no experience (the user's ruling);
					      // the id still drives retaliation.
					      outcome = apply_health_delta(subject, -applied, health_source{nullptr, tick.source.caster_id},
					                                   nullptr, now, damage_delivery::status_tick);
				      }
				      announce_status_tick(victim_id, tick.source.caster_id, outcome.damage, outcome.killed);
				      note_tick("npc", victim_id, tick.status_name, tick.rolled, magic_scale, outcome.damage, hp_before,
				                subject.current_hp, outcome.killed, tick.source);
				      return outcome.killed;
			      });
		}
	}
#ifdef DEF_CLAUDE_TESTING
	void world_runtime::handle_debug_status(client_session& session, const hb::shared::net::debug_status_request& request,
	                                        double)
	{
		using hb::shared::net::debug_status_request;

		const std::uint32_t requester_id = session.entity.id();
		const std::uint32_t target_id =
			request.target_object_id == debug_status_request::target_self ? requester_id : request.target_object_id;
		const status_effect_definition* status = m_spells.status_of(request.status_effect_id);
		// Itself, or a creature this player's client knows (the view the client can point at); nothing else.
		const bool in_view = target_id == requester_id || (find_npc(target_id) != nullptr && known_contains(session.known_ids, target_id));
		if (status == nullptr || session.dead || !in_view)
		{
			log::debug("testing status {} on {} refused for player {} - {}", request.status_effect_id, target_id,
			           requester_id, status == nullptr ? "no such status" : (session.dead ? "the requester is dead" : "not itself or a creature in view"));
			return;
		}
		const bool landed = status->is_visual_only()
		                        ? m_script_bridge.set_aura(target_id, status->internal_name)
		                        : m_script_bridge.set_status_effect(target_id, status->internal_name, 0,
		                                                            static_cast<int>(request.duration_ms), requester_id);
		log::debug("testing status '{}' on {} for player {} {}", status->internal_name, target_id, requester_id,
		           landed ? "honoured" : "did not land");
	}
#endif

} // namespace hb::server
