#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE CREATURE HOOKS (HB-0395, hook_catalogue.md sect. 1-4, every MUST and SHOULD). Fired into one creature's own
// table: entity script, then modifier, then behavior script, then the default code. `const` fields are inputs; a
// reference field is the value the game uses as it stands after the last subscriber. A `base_` field is the value
// before any subscriber touched it, so stacking buffs can multiply from it. "stop:" says what a stop skips beyond
// the later subscribers. Decision and combat hooks never fire while the creature sleeps; lifecycle hooks do.

namespace hb::server::scripts
{

	// --- lifecycle ---

	// add_npc, before the first appear packet (a subtitle set here is in it); fires for a whole boot, asleep.
	struct creature_spawned
	{
		static constexpr hook_id id = hook_id::creature_spawned;
		const hook_context& context;
		const spawn_cause cause = spawn_cause::placed;
	};

	struct creature_woke
	{
		static constexpr hook_id id = hook_id::creature_woke;
		const hook_context& context;
		const wake_cause cause = wake_cause::player_near;
	};

	// remove_npc, before its instances are torn down.
	struct creature_despawned
	{
		static constexpr hook_id id = hook_id::creature_despawned;
		const hook_context& context;
		const despawn_reason reason = despawn_reason::corpse_reaped;
	};

	// A creatures reload re-applied the template to this live creature.
	struct creature_template_reloaded
	{
		static constexpr hook_id id = hook_id::creature_template_reloaded;
		const hook_context& context;
	};

	// --- decisions ---

	// Who to hunt, every decision beat of a wanderer, a heeling summon or a chaser. stop: the nearest-first search is
	// skipped. A new target is kept only if it passes the prey rules (else counted, and the current one stands); a
	// switch keeps the leash anchor. 0 or the current target changes nothing: the drop rules alone end a chase.
	struct creature_choose_target
	{
		static constexpr hook_id id = hook_id::creature_choose_target;
		const hook_context& context;
		const std::uint32_t current_target_id = 0;
		std::uint32_t& target_id;
	};

	// What to do at the attack gate: spell 0 is melee. stop: the default choice is skipped and the fields act as
	// they stand (spell 0 after a stop with nothing in reach: no action this beat). A cast must be in range and
	// affordable, or it is refused (creature_cast_refused) and the default applies. A swing lands only within
	// reach_tiles (it starts at the creature's attack reach; clamped to 1..its sight), and the chase closes to the
	// reach last chosen; a critical swing goes out as one and adds the critical's flat bonus, as a player's does.
	// spell_as_swing: the spell rides a swing (HB-0401) - the attack motion goes out with no blow (attack_delivery
	// spell) and the spell's damage is what lands; a refused one is no action this beat, never a fallback swing.
	// cast_cooldown_ms (HB-0404): how long before this creature may cast that spell again (script_world::can_cast). It
	// starts when the cast goes out, or at an out_of_range refusal when none is running; other refusals start nothing.
	struct creature_choose_action
	{
		static constexpr hook_id id = hook_id::creature_choose_action;
		const hook_context& context;
		std::int32_t& spell_id;
		std::uint32_t& target_id;
		bool& critical;
		int& reach_tiles;
		bool& spell_as_swing;
		int& cast_cooldown_ms;
	};

	// A decision beat, after the chase-drop and leash checks. stop: acquisition and the replan are skipped.
	struct creature_decide
	{
		static constexpr hook_id id = hook_id::creature_decide;
		const hook_context& context;
	};

	struct creature_target_lost
	{
		static constexpr hook_id id = hook_id::creature_target_lost;
		const hook_context& context;
		const target_lost_reason reason = target_lost_reason::target_lost;
		const std::uint32_t lost_target_id = 0;
		const bool leash_pulled = false;
	};

	// --- combat ---

	// After the health funnel landed a blow on it.
	struct creature_hit
	{
		static constexpr hook_id id = hook_id::creature_hit;
		const hook_context& context;
		const std::uint32_t attacker_id = 0;
		const damage_kind delivery = damage_kind::other;
		const int damage = 0;
		const int hp_after = 0;
		bool& retaliate;
	};

	// Before it is marked dead. A death spell casts on its own tile under target_rule, paid like any creature cast
	// (creature_spell_cost); one that cannot go fires creature_cast_refused.
	struct creature_death
	{
		static constexpr hook_id id = hook_id::creature_death;
		const hook_context& context;
		const std::uint32_t killer_id = 0;
		std::int32_t& death_spell_id;
		cast_target_rule& target_rule;
	};

	// The health funnel, after evade or arrival grace, before HP lands: creature_damage_incoming for a creature
	// victim (its own table), player_damage_taking for a player (global, map, equipped items). The attacker's buff
	// (player_damage_dealing, creature_damage_outgoing) has already run, so base_amount is the blow after it. An
	// amount cut to 0 lands as a zero blow: announced, with no harm, stagger, retaliation or kill.
	struct damage_taking
	{
		static constexpr hook_id id = hook_id::damage_taking;
		const hook_context& context;
		const victim_kind victim = victim_kind::creature;
		const std::uint32_t victim_id = 0;
		const std::uint32_t attacker_id = 0;
		const damage_kind delivery = damage_kind::other;
		const int victim_hp = 0;
		const int base_amount = 0;
		int& amount;
	};
	using creature_damage_incoming = damage_taking;

	// One creature strike, either victim kind, after the victim's armour. stop: no blow (no wear, no damage).
	struct creature_damage_outgoing
	{
		static constexpr hook_id id = hook_id::creature_damage_outgoing;
		const hook_context& context;
		const victim_kind victim = victim_kind::player;
		const std::uint32_t victim_id = 0;
		const bool critical = false; // the swing is a critical (its flat bonus is already in base_damage)
		const int base_damage = 0;
		int& damage;
	};

	// --- resources ---

	// Its own 5-10 s timer. stop: no regen this time.
	struct creature_mana_regen
	{
		static constexpr hook_id id = hook_id::creature_mana_regen;
		const hook_context& context;
		const int base_amount = 0;
		int& amount;
	};

	// resolve_creature_cast; the cost charged is mana_cost as it stands, never below 0.
	struct creature_spell_cost
	{
		static constexpr hook_id id = hook_id::creature_spell_cost;
		const hook_context& context;
		const std::int32_t spell_id = 0;
		const int base_cost = 0;
		int& mana_cost;
	};

	// The heal line of its HP regen. stop: no heal this tick.
	struct creature_hp_regen
	{
		static constexpr hook_id id = hook_id::creature_hp_regen;
		const hook_context& context;
		const int base_amount = 0;
		int& amount;
	};

	struct creature_cast_refused
	{
		static constexpr hook_id id = hook_id::creature_cast_refused;
		const hook_context& context;
		const std::int32_t spell_id = 0;
		const cast_refusal reason = cast_refusal::unknown_spell;
	};

} // namespace hb::server::scripts
