#pragma once

#include "server/scripts/attack_options.h"
#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE CREATURE HOOKS (HB-0395, named by HB-0405; hook_catalogue.md). Fired into one creature's own table: entity
// script, then modifier, then behavior script. `const` fields are read only; a reference field is what the game
// uses as it stands after the last subscriber. A `base_` field is the value before any subscriber touched it, so
// stacking buffs can multiply from it. end_chain only skips the later scripts: every effect is a named field.
// Hunting and combat hooks never fire while the creature sleeps; lifecycle hooks do.

namespace hb::server::scripts
{

	// --- lifecycle ---

	// add_npc, before the first appear packet (a subtitle set here is in it); fires for a whole boot, asleep.
	struct hook_creature_after_spawn
	{
		static constexpr hook_id id = hook_id::creature_after_spawn;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const spawn_cause cause = spawn_cause::placed_by_test;
	};

	struct hook_creature_after_wake
	{
		static constexpr hook_id id = hook_id::creature_after_wake;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const wake_cause cause = wake_cause::player_near;
	};

	// A creatures reload re-applied its row to this live creature.
	struct hook_creature_after_reload
	{
		static constexpr hook_id id = hook_id::creature_after_reload;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
	};

	// remove_npc, before its scripts are torn down.
	struct hook_creature_before_despawn
	{
		static constexpr hook_id id = hook_id::creature_before_despawn;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const despawn_reason reason = despawn_reason::corpse_reaped;
	};

	// --- hunting ---

	// Every decision beat of a wanderer, a heeling summon or a chaser, before the nearest-first search. A target_id
	// that passes the prey rules replaces the search (a chaser's switch keeps its leash anchor); one that does not is
	// counted and the search runs. 0 or the current target changes nothing. cancel: no new target this beat.
	struct hook_creature_before_engage
	{
		static constexpr hook_id id = hook_id::creature_before_engage;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t current_target_id = 0;
		std::uint32_t& target_id;
		bool& cancel;
	};

	// It took a new target, however it came to it.
	struct hook_creature_after_engage
	{
		static constexpr hook_id id = hook_id::creature_after_engage;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t target_id = 0;
		const engage_cause cause = engage_cause::found_by_search;
	};

	// Every decision beat while it chases, before the path is planned. stop_at_tiles starts at the farthest reach of
	// the attacks it can use now; it is clamped to 1..its sight. cancel: no plan this beat (it walks the path it has).
	struct hook_creature_before_chase
	{
		static constexpr hook_id id = hook_id::creature_before_chase;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t target_id = 0;
		const int distance_tiles = 0;
		int& stop_at_tiles;
		bool& cancel;
	};

	// The chase drop: it let its target go.
	struct hook_creature_after_disengage
	{
		static constexpr hook_id id = hook_id::creature_after_disengage;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const disengage_reason reason = disengage_reason::gone;
		const std::uint32_t target_id = 0;
		const bool heading_home = false; // a leash pull: it ignores every target until it is back in its range
	};

	// --- attacking (its own side) ---

	// Its attack beat, both sides settled, and an attack it can use holds the gap: `attack` starts as the framework's
	// cast-first pick among such ones (attack_options.h). A script may pick another (a swing whose reach does not hold the gap, or one clamped past its
	// sight, is counted and does nothing) or cancel. A spell must be in range and affordable, else it is refused
	// (creature_cast_refused): carried by a swing it is no action this beat, otherwise its first usable swing goes.
	struct hook_creature_before_attack
	{
		static constexpr hook_id id = hook_id::creature_before_attack;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t target_id = 0;
		const int distance_tiles = 0;
		attack_option& attack;
		bool& cancel;
	};

	// A cast it makes (an attack or a death spell), after the range check: the mana it costs, never below 0.
	struct hook_creature_on_cast
	{
		static constexpr hook_id id = hook_id::creature_on_cast;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::int32_t spell_id = 0;
		const int base_mana_cost = 0;
		int& mana_cost;
	};

	// The cast went out: mana paid, the spell launched at aim_tile.
	struct hook_creature_after_cast
	{
		static constexpr hook_id id = hook_id::creature_after_cast;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::int32_t spell_id = 0;
		const hb::shared::game::tile_coord aim_tile{};
	};

	// The game refused a cast a script asked for (an attack or a death spell).
	struct hook_creature_cast_refused
	{
		static constexpr hook_id id = hook_id::creature_cast_refused;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::int32_t spell_id = 0;
		const cast_refusal reason = cast_refusal::unknown_spell;
	};

	// Its harm is landing on a victim (a swing, its spell, its field), inside the victim's health funnel after
	// armour, before the victim's on_hit. Once per victim. A critical's flat bonus is already in base_damage.
	struct hook_creature_on_attack
	{
		static constexpr hook_id id = hook_id::creature_on_attack;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const victim_kind victim = victim_kind::player;
		const std::uint32_t victim_id = 0;
		const delivery_kind delivery = delivery_kind::melee;
		const bool critical = false;
		const int base_damage = 0;
		int& damage;
	};

	// It landed: the damage after every hook (0 when cut to nothing), once per victim.
	struct hook_creature_after_attack
	{
		static constexpr hook_id id = hook_id::creature_after_attack;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const victim_kind victim = victim_kind::player;
		const std::uint32_t victim_id = 0;
		const delivery_kind delivery = delivery_kind::melee;
		const int damage = 0;
		const bool killed = false;
	};

	// The victim evaded its swing (a creature heading home after a leash pull).
	struct hook_creature_attack_dodged
	{
		static constexpr hook_id id = hook_id::creature_attack_dodged;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t victim_id = 0;
	};

	// --- being attacked ---

	// HB-0770: a blow that passed its hit roll may be blocked. A creature has no block of its own: block_chance_pct
	// starts at 0 and what the script leaves is clamped to the hard cap. Fired only when something listens.
	struct hook_creature_before_block
	{
		static constexpr hook_id id = hook_id::creature_before_block;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t attacker_id = 0;
		const delivery_kind delivery = delivery_kind::melee;
		int& block_chance_pct;
	};

	// The health funnel, after evade, after the attacker's on_attack, before HP lands. A damage cut to 0 lands as a
	// zero blow: announced, with no harm, stagger, retaliation or kill.
	struct hook_creature_on_hit
	{
		static constexpr hook_id id = hook_id::creature_on_hit;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t attacker_id = 0;
		const delivery_kind delivery = delivery_kind::other;
		const int hp_before = 0;
		const int base_damage = 0;
		int& damage;
	};

	// HP landed (damage above 0), the killing blow included.
	struct hook_creature_after_hit
	{
		static constexpr hook_id id = hook_id::creature_after_hit;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t attacker_id = 0;
		const delivery_kind delivery = delivery_kind::other;
		const int damage = 0;
		const int hp_left = 0;
		const bool killed = false;
	};

	// It survived a blow from an attacker that is not its own summoner. retaliate starts at the game's verdict (true
	// when it is untargeted and wanders or is aggressive); true turns even a chaser, which keeps its leash anchor.
	struct hook_creature_before_retaliate
	{
		static constexpr hook_id id = hook_id::creature_before_retaliate;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t attacker_id = 0;
		bool& retaliate;
	};

	// --- dying and resources ---

	// Its HP reached 0, before it is marked dead; any killer (0 = none). Death cannot be cancelled. A death spell
	// casts on its own tile, paid like any creature cast (creature_on_cast); one that cannot go is refused.
	struct hook_creature_before_death
	{
		static constexpr hook_id id = hook_id::creature_before_death;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t killer_id = 0;
		std::int32_t& death_spell_id;
		spell_hits& death_spell_hits;
	};

	// A player killed it: the experience it awards, granted as it stands (0 grants nothing).
	struct hook_creature_on_death
	{
		static constexpr hook_id id = hook_id::creature_on_death;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const std::uint32_t killer_id = 0;
		const std::uint64_t base_experience = 0;
		std::uint64_t& experience;
	};

	// A regeneration gain: the HP heal line (the clock still advances at 0) or its own 5-10 s mana timer.
	struct hook_creature_on_regen
	{
		static constexpr hook_id id = hook_id::creature_on_regen;
		static constexpr hook_family family = hook_family::creature;
		const hook_context& context;
		const pool_kind pool = pool_kind::hp;
		const int base_amount = 0;
		int& amount;
	};

} // namespace hb::server::scripts
