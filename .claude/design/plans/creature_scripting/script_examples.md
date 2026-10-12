# Script examples (HB-0395), one per script type

Illustrative scripts against the built framework: the framework names (`hook_flow`, `script_flags`, `creature_ref`,
`attack_list`, the `hook_` structs, `hook_context`, `script_world`) are the real ones (`src/server/scripts/`, hook list
`hook_catalogue.md`), while these scripts, and every id, spell number and value in them, are made up. The shipped
scripts to read beside them are the guards' and the roster's declared attacks (`scripts/entity/attack_modules/`, `scripts/entity/roster/`) and the faction
enforcer (`scripts/behavior/behavior_faction_enforcer.*`).

## The shape every script shares

One class per script. **Static members are the script's shared side** - its name, its filter step, its settings and
their defaults - and exist once. **Non-static members are one creature's (or one item's, one map's) instance** - its
hook subscribers and its own state. The registry calls the static side; the factory builds one instance per spawned
entity, which subscribes into that entity's own hook table.

| Piece | Who calls it | When |
|---|---|---|
| `script_name` | framework | names the settings and state files: `<script_type>_<script_name>.json` |
| `applies_to(...)` (static) | registry | once at boot and after a content reload; builds the lookup by id |
| `accepts_spawn(...)` (modifiers, optional) | framework | per spawn, before the weighted pick |
| `attacks()` (entity, behavior, optional) | framework | at the attack gate and the chase: the declared attacks |
| `settings_type` (a struct with `fields`) | framework | read at boot and on a changed file (2-4 s poll); written from `settings_type{}` when missing |
| `initialize(...)` | factory | once, after the constructor, when the instance is built for an entity |
| `handle_<hook without its family>(...)` | game code firing the hook | per entity, per action |
| `save_state` / `load_state` | framework | periodically, at shutdown, and at boot for a saved entity |

House rules apply as in all our code: snake_case, tabs, Allman braces, the true path on its own line, every literal a
named constant, ids named inside the script (never a shared header), and subscribers are **not** `noexcept` - a throw
disables the script with one message instead of ending the server.

---

## 1. Entity script - Abaddon (one creature type)

A boss that never sleeps once woken, enrages below half health (a red "Enraged" line, more damage), and switches to
the weakest player in reach every few seconds. It keeps "enraged" through a reboot.

```cpp
#pragma once
#include "server/scripts/script_api.h"

namespace hb::server::scripts
{
	// The initializers are the defaults; `fields` is every key the framework reads and writes.
	struct abaddon_settings
	{
		int enrage_below_percent = default_enrage_below_percent;
		int enraged_damage_percent = default_enraged_damage_percent;
		int retarget_seconds = default_retarget_seconds;

		static constexpr auto fields = std::tuple{
			whole_number("enrage_below_percent", &abaddon_settings::enrage_below_percent, 1, 99),
			whole_number("enraged_damage_percent", &abaddon_settings::enraged_damage_percent, 100, 500),
			whole_number("retarget_seconds", &abaddon_settings::retarget_seconds, 1, 60)};
	};

	class entity_abaddon final : public entity_script
	{
	public:
		static constexpr std::string_view script_name = "abaddon";
		static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};

		// Shared side: which creature, and the tunables.
		using settings_type = abaddon_settings;
		static bool applies_to(const creature_template& creature)
		{
			return creature.id == abaddon.id;
		}

		// Instance side: this Abaddon.
		explicit entity_abaddon(const abaddon_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<hook_creature_after_spawn>(this, &entity_abaddon::handle_after_spawn);
			hooks.subscribe<hook_creature_after_hit>(this, &entity_abaddon::handle_after_hit);
			hooks.subscribe<hook_creature_before_engage>(this, &entity_abaddon::handle_before_engage);
			hooks.subscribe<hook_creature_on_attack>(this, &entity_abaddon::handle_on_attack);
		}
		nlohmann::json save_state() const override
		{
			return {{"enraged", m_enraged}};
		}
		bool load_state(const nlohmann::json& state) override;

	private:
		static constexpr creature_ref abaddon = {.id = 81, .internal_name = "abaddon"};
		static constexpr int default_enrage_below_percent = 50;
		static constexpr int default_enraged_damage_percent = 130;
		static constexpr int default_retarget_seconds = 6;
		static constexpr int percent_whole = 100;
		static constexpr std::int64_t milliseconds_per_second = 1000;
		static constexpr subtitle_colour enraged_red = {.r = 230, .g = 40, .b = 40};

		hook_flow handle_after_spawn(hook_creature_after_spawn& hook);
		hook_flow handle_after_hit(hook_creature_after_hit& hook);
		hook_flow handle_before_engage(hook_creature_before_engage& hook);
		hook_flow handle_on_attack(hook_creature_on_attack& hook);

		const abaddon_settings& m_settings;
		bool m_enraged = false;
		std::int64_t m_next_retarget_ms = 0;
	};
}
```

```cpp
hook_flow entity_abaddon::handle_after_spawn(hook_creature_after_spawn& hook)
{
	if (m_enraged) // restored from the state file after a reboot
	{
		hook.context.set_subtitle("enraged", enraged_red);
	}
	return hook_flow::continue_chain;
}

hook_flow entity_abaddon::handle_after_hit(hook_creature_after_hit& hook)
{
	const bool below_threshold = hook.hp_left * percent_whole < hook.context.self().hp_max() * m_settings.enrage_below_percent;
	if (!hook.killed && !m_enraged && below_threshold)
	{
		m_enraged = true;
		hook.context.set_subtitle("enraged", enraged_red);
	}
	return hook_flow::continue_chain; // the retaliation is creature_before_retaliate's, untouched
}

hook_flow entity_abaddon::handle_before_engage(hook_creature_before_engage& hook)
{
	const std::int64_t now_ms = hook.context.clock_ms();
	if (now_ms < m_next_retarget_ms)
	{
		return hook_flow::continue_chain;
	}
	m_next_retarget_ms = now_ms + m_settings.retarget_seconds * milliseconds_per_second;
	const std::optional<std::uint32_t> weakest =
		hook.context.world().weakest_prey(hook.context.self().id(), prey_scope::players);
	if (weakest)
	{
		hook.target_id = *weakest; // must be prey; replaces the nearest-first search, and keeps the leash anchor
	}
	return hook_flow::continue_chain;
}

hook_flow entity_abaddon::handle_on_attack(hook_creature_on_attack& hook)
{
	if (m_enraged)
	{
		hook.damage = hook.damage * m_settings.enraged_damage_percent / percent_whole;
	}
	return hook_flow::continue_chain;
}
```

`bin/server/scripts/entity_abaddon.json` (written by the script when missing; kept locally):

```jsonc
// entity_abaddon - Abaddon's boss behaviour. Delete a key to return to the code default.
{
	"enrage_below_percent": 50,     // 1-99: enrages when HP falls below this share
	"enraged_damage_percent": 130,  // 100-500: its damage while enraged, any delivery
	"retarget_seconds": 6,          // 1-60: how often it switches to the weakest player
	"localization": {
		"enUS": { "enraged": "Enraged" }
	}
}
```

`bin/server/scripts/metadata/entity_abaddon.state.json` (written by the framework):

```json
{ "instances": { "536871193": { "enraged": true } } }
```

---

## 2. Behavior script - caster (one class, many creature types)

One class, registered once per caster kind; each registration is its own entry with its own targets, spell ladder
and settings file (`behavior_caster_orc_mage.json`, `behavior_caster_liche.json`).

```cpp
namespace hb::server::scripts
{
	struct caster_spell
	{
		std::int32_t spell_id = 0;
		int min_range_tiles = 0;
		int max_range_tiles = 0;
	};

	struct caster_settings
	{
		int cast_chance_percent = 0;
		int cast_pause_ms = 0;
		std::vector<caster_spell> ladder; // first usable, in-range spell wins (1999 ladder); at most 3
	};

	class behavior_caster final : public behavior_script
	{
	public:
		// One entry per caster kind; the entry's creature list is its filter step.
		struct entry
		{
			std::string_view script_name;
			std::span<const creature_ref> creatures;
			caster_settings defaults;
		};

		static bool applies_to(const entry& caster, const creature_template& creature)
		{
			return std::ranges::any_of(caster.creatures, [&](const creature_ref& listed) { return listed.id == creature.id; });
		}
		using settings_type = caster_settings;

		explicit behavior_caster(const caster_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<hook_creature_before_attack>(this, &behavior_caster::handle_before_attack);
		}
		// The declaration: the ladder's spells, then its own swing. The framework picks the first it can use now
		// (mana, the cast pause) whose reach holds the gap, and the chase stops at the farthest of those.
		attack_list attacks() const
		{
			attack_list attacks;
			for (const caster_spell& spell : m_settings.ladder)
			{
				attacks.add({.kind = attack_kind::spell,
				             .spell_id = spell.spell_id,
				             .reach = {.min_tiles = spell.min_range_tiles, .max_tiles = spell.max_range_tiles},
				             .cooldown_ms = m_settings.cast_pause_ms});
			}
			attacks.add({.kind = attack_kind::swing});
			return attacks;
		}

	private:
		hook_flow handle_before_attack(hook_creature_before_attack& hook);

		const caster_settings& m_settings;
	};

	// behavior_scripts.h - the registration list.
	inline constexpr std::array orc_mage_creatures = {creature_ref{.id = 23, .internal_name = "orc_mage"}};
	inline constexpr std::array liche_creatures = {creature_ref{.id = 60, .internal_name = "liche"}};
}
```

```cpp
// The 1999 one-in-two: a cast that loses the roll is no action this beat (the next beat picks again).
hook_flow behavior_caster::handle_before_attack(hook_creature_before_attack& hook)
{
	if (hook.attack.kind == attack_kind::spell && !hook.context.world().roll_percent(m_settings.cast_chance_percent))
	{
		hook.cancel = true;
	}
	return hook_flow::continue_chain; // a cast is charged through creature_on_cast and hits by faction
}
```

`bin/server/scripts/behavior_caster_orc_mage.json`:

```jsonc
// behavior_caster_orc_mage - spells an orc mage casts, in priority order.
{
	"cast_chance_percent": 50,   // 0-100: per attack beat (1999: one in two)
	"cast_pause_ms": 2000,       // 0-30000: rest after a cast (1999: 2 s)
	"ladder": [
		{ "spell_id": 12, "min_range_tiles": 2, "max_range_tiles": 8 },
		{ "spell_id": 3, "min_range_tiles": 2, "max_range_tiles": 8 }
	]
}
```

No state file: nothing here needs to survive a reboot.

---

## 3. Entity modifier - Explosive (many creature types, picked per spawn)

Offered to every aggressive enemy except Abaddon, never in a town. When picked, the creature shows "Explosive" in the
default 1999 gold and blasts everything around it when it dies.

```cpp
namespace hb::server::scripts
{
	struct explosive_settings
	{
		int weight = 0;
		std::int32_t blast_spell_id = 0;
	};

	class modifier_explosive final : public entity_modifier_script
	{
	public:
		static constexpr std::string_view script_name = "explosive";
		static constexpr script_flags flags = {.boss_mode = false, .summon_use = false};

		static bool applies_to(const creature_template& creature)
		{
			return creature.faction == enemy_faction && creature.is_aggressive && creature.id != abaddon.id;
		}
		static bool accepts_spawn(const creature_view& creature)
		{
			return creature.map_id() != aresden.id && creature.map_id() != elvine.id;
		}
		using settings_type = explosive_settings;

		explicit modifier_explosive(const explosive_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<hook_creature_after_spawn>(this, &modifier_explosive::handle_after_spawn);
			hooks.subscribe<hook_creature_before_death>(this, &modifier_explosive::handle_before_death);
		}

	private:
		static constexpr int enemy_faction = 2;
		static constexpr creature_ref abaddon = {.id = 81, .internal_name = "abaddon"};
		static constexpr map_ref aresden = {.id = 1, .internal_name = "aresden"};
		static constexpr map_ref elvine = {.id = 2, .internal_name = "elvine"};

		hook_flow handle_after_spawn(hook_creature_after_spawn& hook)
		{
			hook.context.set_subtitle("explosive"); // no colour: the client draws the 1999 gold
			return hook_flow::continue_chain;
		}
		hook_flow handle_before_death(hook_creature_before_death& hook)
		{
			hook.death_spell_id = m_settings.blast_spell_id;
			hook.death_spell_hits = spell_hits::everyone; // the explosion hits every entity
			return hook_flow::continue_chain;
		}

		const explosive_settings& m_settings;
	};
}
```

`bin/server/scripts/entity_modifier_explosive.json`:

```jsonc
// entity_modifier_explosive - a creature that blasts everything around it when it dies.
{
	"weight": 100,          // relative share among the modifiers a creature can take
	"blast_spell_id": 30,   // 1999 Explosive cast spell 30 at its own tile
	"localization": {
		"enUS": { "explosive": "Explosive" }
	}
}
```

`bin/server/scripts/metadata/entity_modifier_explosive.state.json` (framework-written; the saved creatures this
modifier is on, so they come back Explosive after a reboot):

```json
{ "instances": { "536871002": {}, "536871117": {} } }
```

---

## 4. Item script - Soul Blade (one item type, per item instance)

A sword that remembers its kills: +1% damage per 100 kills, up to +20%. The count is per sword, so it survives a
reboot through the state file, keyed by the item's guid.

```cpp
namespace hb::server::scripts
{
	struct soul_blade_settings
	{
		int kills_per_step = 0;
		int percent_per_step = 0;
		int max_bonus_percent = 0;
	};

	class item_soul_blade final : public item_script
	{
	public:
		static constexpr std::string_view script_name = "soul_blade";

		static bool applies_to(const item_definition& item)
		{
			return item.id == soul_blade.id;
		}
		using settings_type = soul_blade_settings;

		explicit item_soul_blade(const soul_blade_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			// Player hooks reach the item tables of the items the player has equipped.
			hooks.subscribe<hook_player_after_kill>(this, &item_soul_blade::handle_after_kill);
			hooks.subscribe<hook_player_on_attack>(this, &item_soul_blade::handle_on_attack);
		}
		nlohmann::json save_state() const override
		{
			return {{"kills", m_kills}};
		}
		bool load_state(const nlohmann::json& state) override;

	private:
		static constexpr item_ref soul_blade = {.id = 120, .internal_name = "soul_blade"};
		static constexpr int percent_whole = 100;

		hook_flow handle_after_kill(hook_player_after_kill& hook)
		{
			++m_kills;
			return hook_flow::continue_chain;
		}
		hook_flow handle_on_attack(hook_player_on_attack& hook)
		{
			const int steps = m_kills / m_settings.kills_per_step;
			const int bonus = std::min(steps * m_settings.percent_per_step, m_settings.max_bonus_percent);
			hook.damage += hook.base_damage * bonus / percent_whole; // after armour; stacks on the base
			return hook_flow::continue_chain;
		}

		const soul_blade_settings& m_settings;
		std::int64_t m_kills = 0;
	};
}
```

`bin/server/scripts/item_soul_blade.json`:

```jsonc
// item_soul_blade - a sword that grows stronger with its kills.
{
	"kills_per_step": 100,
	"percent_per_step": 1,
	"max_bonus_percent": 20
}
```

`bin/server/scripts/metadata/item_soul_blade.state.json`:

```json
{ "instances": { "90011823": { "kills": 4312 } } }
```

---

## 5. Map script - Training Grounds (one map)

A practice map: nobody dies there (damage stops at 1 HP) and no experience is earned. Player hooks reach the table
of the map the player stands on.

```cpp
namespace hb::server::scripts
{
	class map_training_grounds final : public map_script
	{
	public:
		static constexpr std::string_view script_name = "training_grounds";

		static bool applies_to(const map_identity& map)
		{
			return map.id == training_grounds.id;
		}

		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<hook_map_after_player_enter>(this, &map_training_grounds::handle_after_player_enter);
			hooks.subscribe<hook_player_on_hit>(this, &map_training_grounds::handle_on_hit);
			hooks.subscribe<hook_player_on_gain_experience>(this, &map_training_grounds::handle_on_gain_experience);
		}

	private:
		static constexpr map_ref training_grounds = {.id = 40, .internal_name = "training_grounds"};
		static constexpr int minimum_hp = 1;

		hook_flow handle_after_player_enter(hook_map_after_player_enter& hook)
		{
			hook.context.tell_player(hook.player_id, "welcome"); // text from this script's localization
			return hook_flow::continue_chain;
		}
		hook_flow handle_on_hit(hook_player_on_hit& hook)
		{
			hook.damage = std::min(hook.damage, hook.hp_before - minimum_hp);
			return hook_flow::continue_chain;
		}
		hook_flow handle_on_gain_experience(hook_player_on_gain_experience& hook)
		{
			hook.experience = 0;
			return hook_flow::end_chain; // the worn items after it need not hear a grant of 0
		}
	};
}
```

`bin/server/scripts/map_training_grounds.json` (no numbers to tune, only text):

```jsonc
{
	"localization": {
		"enUS": { "welcome": "Training Grounds: you cannot fall here, and you earn no experience." }
	}
}
```

---

## 6. World script - Double Experience Weekend (no entity)

Turns itself on and off from a schedule in its settings file; while on, every player's experience gain is doubled.
It announces the start and end once, and remembers whether it already announced across a reboot.

```cpp
namespace hb::server::scripts
{
	struct double_experience_settings
	{
		int multiplier_percent = 0;
		std::vector<weekly_window> windows; // day and hour ranges, server time
	};

	class world_double_experience final : public world_script
	{
	public:
		static constexpr std::string_view script_name = "double_experience";
		using settings_type = double_experience_settings;

		explicit world_double_experience(const double_experience_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<hook_world_every_second>(this, &world_double_experience::handle_every_second);
			hooks.subscribe<hook_player_on_gain_experience>(this, &world_double_experience::handle_on_gain_experience);
		}
		nlohmann::json save_state() const override
		{
			return {{"active", m_active}};
		}
		bool load_state(const nlohmann::json& state) override;

	private:
		static constexpr int percent_whole = 100;

		hook_flow handle_every_second(hook_world_every_second& hook)
		{
			const bool should_be_active = in_any_window(m_settings.windows, hook.unix_seconds);
			if (should_be_active != m_active)
			{
				m_active = should_be_active;
				hook.context.tell_everyone(m_active ? "started" : "ended");
			}
			return hook_flow::continue_chain;
		}
		hook_flow handle_on_gain_experience(hook_player_on_gain_experience& hook)
		{
			if (m_active)
			{
				hook.experience += hook.base_experience * (m_settings.multiplier_percent - percent_whole) / percent_whole;
			}
			return hook_flow::continue_chain;
		}

		const double_experience_settings& m_settings;
		bool m_active = false;
	};
}
```

`bin/server/scripts/world_double_experience.json`:

```jsonc
// world_double_experience - a weekly experience event.
{
	"multiplier_percent": 200,
	"windows": [
		{ "from": "saturday 00:00", "to": "sunday 23:59" }
	],
	"localization": {
		"enUS": {
			"started": "Double experience is on until Sunday night.",
			"ended": "Double experience has ended."
		}
	}
}
```

`bin/server/scripts/metadata/world_double_experience.state.json`:

```json
{ "shared": { "active": true } }
```

---

## What the examples surfaced

- Hooks needed beyond the catalogue's MUST and SHOULD set: none. The context helpers they use are built:
  `hook_context::tell_player` / `tell_everyone` / `set_subtitle` / `clock_ms`, and `script_world::weakest_prey`,
  `nearest_prey`, `can_cast` (spell set, mana and its cooldown over), `roll_percent`, `roll_between`,
  `distance_tiles`, `is_player`.
- Item and map scripts filter on `item_definition` / `map_identity`, so `item_ref` and `map_ref` join `creature_ref`
  as framework types.
- A world script has no entity, so its state is `shared` only; entity, item and map scripts keep per-instance
  entries keyed by guid or id.
