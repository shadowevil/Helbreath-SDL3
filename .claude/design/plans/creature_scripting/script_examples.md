# Script examples (HB-0395), one per script type

Illustrative only: nothing here is built, and every id, spell number and value is made up. The framework names
(`hook_flow`, `script_flags`, `creature_ref`, the hook structs) follow the plan (`../creature_scripting.md`) and the
hook catalogue (`hook_catalogue.md`); the real signatures are settled in phase 1.

## The shape every script shares

One class per script. **Static members are the script's shared side** - its name, its filter step, its settings and
their defaults - and exist once. **Non-static members are one creature's (or one item's, one map's) instance** - its
hook subscribers and its own state. The registry calls the static side; the factory builds one instance per spawned
entity, which subscribes into that entity's own hook table.

| Piece | Who calls it | When |
|---|---|---|
| `script_name` | framework | names the settings and state files: `<script_type>_<script_name>.json` |
| `targets(...)` (static) | registry | once at boot and after a content reload; builds the lookup by id |
| `accepts(...)` (modifiers) | framework | per spawn, before the weighted pick |
| `settings_type` (a struct with `fields`) | framework | read at boot and on a changed file (2-4 s poll); written from `settings_type{}` when missing |
| `initialize(...)` | factory | once, after the constructor, when the instance is built for an entity |
| `on_<hook>(...)` | game code firing the hook | per entity, per action |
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
#include "scripts/entity_script.h"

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
		static bool targets(const creature_template& creature)
		{
			return creature.id == abaddon.id;
		}

		// Instance side: this Abaddon.
		explicit entity_abaddon(const abaddon_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<creature_spawned>(this, &entity_abaddon::on_spawned);
			hooks.subscribe<creature_hit>(this, &entity_abaddon::on_hit);
			hooks.subscribe<creature_choose_target>(this, &entity_abaddon::on_choose_target);
			hooks.subscribe<creature_damage_outgoing>(this, &entity_abaddon::on_damage_outgoing);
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

		hook_flow on_spawned(creature_spawned& hook);
		hook_flow on_hit(creature_hit& hook);
		hook_flow on_choose_target(creature_choose_target& hook);
		hook_flow on_damage_outgoing(creature_damage_outgoing& hook);

		const abaddon_settings& m_settings;
		bool m_enraged = false;
		std::int64_t m_next_retarget_ms = 0;
	};
}
```

```cpp
hook_flow entity_abaddon::on_spawned(creature_spawned& hook)
{
	if (m_enraged) // restored from the state file after a reboot
	{
		hook.context.set_subtitle("enraged", enraged_red);
	}
	return hook_flow::proceed;
}

hook_flow entity_abaddon::on_hit(creature_hit& hook)
{
	const bool below_threshold = hook.hp_after * percent_whole < hook.context.self().hp_max * m_settings.enrage_below_percent;
	if (!m_enraged && below_threshold)
	{
		m_enraged = true;
		hook.context.set_subtitle("enraged", enraged_red);
	}
	return hook_flow::proceed; // default retaliation still runs
}

hook_flow entity_abaddon::on_choose_target(creature_choose_target& hook)
{
	const std::int64_t now_ms = hook.context.now_ms();
	if (now_ms < m_next_retarget_ms)
	{
		return hook_flow::proceed;
	}
	m_next_retarget_ms = now_ms + m_settings.retarget_seconds * milliseconds_per_second;
	const std::optional<std::uint32_t> weakest = hook.context.world().weakest_prey_player();
	if (weakest)
	{
		hook.target_id = *weakest; // validated by the game; a leash-keeping switch, not take_target
		return hook_flow::stop;
	}
	return hook_flow::proceed;
}

hook_flow entity_abaddon::on_damage_outgoing(creature_damage_outgoing& hook)
{
	if (m_enraged)
	{
		hook.damage = hook.damage * m_settings.enraged_damage_percent / percent_whole;
	}
	return hook_flow::proceed;
}
```

`bin/server/scripts/entity_abaddon.json` (written by the script when missing; kept locally):

```jsonc
// entity_abaddon - Abaddon's boss behaviour. Delete a key to return to the code default.
{
	"enrage_below_percent": 50,     // 1-99: enrages when HP falls below this share
	"enraged_damage_percent": 130,  // 100-500: melee damage while enraged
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
		std::vector<caster_spell> ladder; // first affordable, in-range spell wins (1999 ladder)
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

		static bool targets(const entry& caster, const creature_template& creature)
		{
			return std::ranges::any_of(caster.creatures, [&](const creature_ref& listed) { return listed.id == creature.id; });
		}
		using settings_type = caster_settings;

		explicit behavior_caster(const caster_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<creature_choose_action>(this, &behavior_caster::on_choose_action);
		}

	private:
		hook_flow on_choose_action(creature_choose_action& hook);

		const caster_settings& m_settings;
		std::int64_t m_pause_until_ms = 0;
	};

	// behavior_scripts.h - the registration list.
	inline constexpr std::array orc_mage_creatures = {creature_ref{.id = 23, .internal_name = "orc_mage"}};
	inline constexpr std::array liche_creatures = {creature_ref{.id = 60, .internal_name = "liche"}};
}
```

```cpp
hook_flow behavior_caster::on_choose_action(creature_choose_action& hook)
{
	const creature_view& self = hook.context.self();
	const std::int64_t now_ms = hook.context.now_ms();
	if (now_ms < m_pause_until_ms || !hook.context.world().roll_percent(m_settings.cast_chance_percent))
	{
		return hook_flow::proceed; // the default melee decides
	}
	const int distance = hook.context.world().distance_to(hook.target_id);
	for (const caster_spell& spell : m_settings.ladder)
	{
		const bool in_range = distance >= spell.min_range_tiles && distance <= spell.max_range_tiles;
		if (in_range && hook.context.world().can_cast(hook.context.self().guid(), spell.spell_id))
		{
			hook.spell_id = spell.spell_id; // charged through creature_spell_cost, hits by faction
			m_pause_until_ms = now_ms + m_settings.cast_pause_ms;
			return hook_flow::stop;
		}
	}
	return hook_flow::proceed;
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

		static bool targets(const creature_template& creature)
		{
			return creature.faction == enemy_faction && creature.is_aggressive && creature.id != abaddon.id;
		}
		static bool accepts(const creature_view& creature)
		{
			return creature.map_id != aresden.id && creature.map_id != elvine.id;
		}
		using settings_type = explosive_settings;

		explicit modifier_explosive(const explosive_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<creature_spawned>(this, &modifier_explosive::on_spawned);
			hooks.subscribe<creature_death>(this, &modifier_explosive::on_death);
		}

	private:
		static constexpr int enemy_faction = 2;
		static constexpr creature_ref abaddon = {.id = 81, .internal_name = "abaddon"};
		static constexpr map_ref aresden = {.id = 1, .internal_name = "aresden"};
		static constexpr map_ref elvine = {.id = 2, .internal_name = "elvine"};

		hook_flow on_spawned(creature_spawned& hook)
		{
			hook.context.set_subtitle("explosive"); // no colour: the client draws the 1999 gold
			return hook_flow::proceed;
		}
		hook_flow on_death(creature_death& hook)
		{
			hook.death_spell_id = m_settings.blast_spell_id;
			hook.target_rule = cast_target_rule::everyone; // the explosion hits every entity
			return hook_flow::proceed;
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

		static bool targets(const item_template& item)
		{
			return item.id == soul_blade.id;
		}
		using settings_type = soul_blade_settings;

		explicit item_soul_blade(const soul_blade_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			// Player hooks reach the item tables of the items the player has equipped.
			hooks.subscribe<player_killed_creature>(this, &item_soul_blade::on_kill);
			hooks.subscribe<player_damage_dealing>(this, &item_soul_blade::on_damage_dealing);
		}
		nlohmann::json save_state() const override
		{
			return {{"kills", m_kills}};
		}
		bool load_state(const nlohmann::json& state) override;

	private:
		static constexpr item_ref soul_blade = {.id = 120, .internal_name = "soul_blade"};
		static constexpr int percent_whole = 100;

		hook_flow on_kill(player_killed_creature& hook)
		{
			++m_kills;
			return hook_flow::proceed;
		}
		hook_flow on_damage_dealing(player_damage_dealing& hook)
		{
			const int steps = m_kills / m_settings.kills_per_step;
			const int bonus = std::min(steps * m_settings.percent_per_step, m_settings.max_bonus_percent);
			hook.amount = hook.amount * (percent_whole + bonus) / percent_whole; // after armour
			return hook_flow::proceed;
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

		static bool targets(const map_definition& map)
		{
			return map.id == training_grounds.id;
		}

		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<map_player_entered>(this, &map_training_grounds::on_entered);
			hooks.subscribe<player_damage_taking>(this, &map_training_grounds::on_damage_taking);
			hooks.subscribe<player_experience_gaining>(this, &map_training_grounds::on_experience);
		}

	private:
		static constexpr map_ref training_grounds = {.id = 40, .internal_name = "training_grounds"};
		static constexpr int minimum_hp = 1;

		hook_flow on_entered(map_player_entered& hook)
		{
			hook.context.notify(hook.player_id, "welcome"); // text from this script's localization
			return hook_flow::proceed;
		}
		hook_flow on_damage_taking(player_damage_taking& hook)
		{
			hook.amount = std::min(hook.amount, hook.victim_hp - minimum_hp);
			return hook_flow::proceed;
		}
		hook_flow on_experience(player_experience_gaining& hook)
		{
			hook.amount = 0;
			return hook_flow::stop;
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

## 6. Global event script - Double Experience Weekend (no entity)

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

	class global_double_experience final : public global_event_script
	{
	public:
		static constexpr std::string_view script_name = "double_experience";
		using settings_type = double_experience_settings;

		explicit global_double_experience(const double_experience_settings& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<global_tick>(this, &global_double_experience::on_tick);
			hooks.subscribe<player_experience_gaining>(this, &global_double_experience::on_experience);
		}
		nlohmann::json save_state() const override
		{
			return {{"active", m_active}};
		}
		bool load_state(const nlohmann::json& state) override;

	private:
		static constexpr int percent_whole = 100;

		hook_flow on_tick(global_tick& hook) // 1 Hz
		{
			const bool should_be_active = in_any_window(m_settings.windows, hook.server_time);
			if (should_be_active != m_active)
			{
				m_active = should_be_active;
				hook.context.announce(m_active ? "started" : "ended");
			}
			return hook_flow::proceed;
		}
		hook_flow on_experience(player_experience_gaining& hook)
		{
			if (m_active)
			{
				hook.amount = hook.amount * m_settings.multiplier_percent / percent_whole;
			}
			return hook_flow::proceed;
		}

		const double_experience_settings& m_settings;
		bool m_active = false;
	};
}
```

`bin/server/scripts/global_event_double_experience.json`:

```jsonc
// global_event_double_experience - a weekly experience event.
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

`bin/server/scripts/metadata/global_event_double_experience.state.json`:

```json
{ "shared": { "active": true } }
```

---

## What the examples surfaced

- Hooks needed beyond the catalogue's MUST and SHOULD set: none, but the framework needs a few context helpers -
  `notify` (one player), `announce` (everyone), `weakest_prey_player`, `can_cast` (spell set, mana and its cooldown over), `roll_percent`, `distance_to`.
  Each is a phase 1 item.
- Item and map scripts filter on `item_template` / `map_definition`, so `item_ref` and `map_ref` join `creature_ref`
  as framework types.
- A global event script has no entity, so its state is `shared` only; entity, item and map scripts keep per-instance
  entries keyed by guid or id.
