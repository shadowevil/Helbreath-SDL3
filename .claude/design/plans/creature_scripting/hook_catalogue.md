# Hook catalogue (HB-0395)

**Built (phase 1 and HB-0405, 2026-10-07):** every MUST and SHOULD hook is installed and fires, under the names
below; COULD hooks wait until asked for. The definitions are `src/server/scripts/*_hooks.h` (one header per family) and
the ids `src/server/scripts/hook_id.h`.
The user's rule: "All hooks should be put in place first before any script takes hold. So we need to clearly identify
what hooks we want." Tiers: **MUST** (needed by the planned caster, Explosive and Abaddon scripts), **SHOULD**,
**COULD**. Every hook also carries `const hook_context& context`.

**Hooks are named plainly and do one thing** (user rule, 2026-10-07): "The hooks and general usability of the hooks
need to be very plainly put" / "It's descriptive enough to tell a story without the user having to maybe guess what it
means" / "A hook should do one specific thing, and should either pass a struct or plainly named reference/const values
as variables." A hook's name says the moment it fires, and the creature family reads as a story in order (target
acquired, attack ready, attack, attack landed, took damage...). One hook covers one moment. Its fields are named for
what they hold. The naming audit and rename is HB-0405.
The user's grammar (2026-10-07): hooks are actions, not choices ("the creature never really chose anything, it
was more of an action"), in three states: "Before it happens, while it's happening, after it happens" -
`creature_before_<action>` (change or cancel the plan), `creature_on_<action>` (change its numbers; user: "`on_` is
the most widely used version"), `creature_after_<action>` (react; it carries the outcome). Only the states an action really has exist.

## The rules every hook follows (HB-0405, built 2026-10-07)

- **Names.** `<family>_<before|on|after>_<action>`, plus a few past-tense outcomes (`creature_cast_refused`,
  `creature_attack_dodged`). `before_` may change or cancel the plan, `on_` changes the numbers while it happens,
  `after_` reacts and carries the outcome. Pure events use `after_` too (`creature_after_spawn`). The struct is
  `hook_<name>` (`scripts::hook_creature_on_hit`), its id `hook_id::<name>`, and a handler is named
  `handle_<name without the family>` (`handle_on_hit`).
- **Flow.** A handler returns `hook_flow::continue_chain` or `hook_flow::end_chain`. `end_chain` only skips the scripts
  after it in this firing; it never changes what the game does. Every game effect is a named field (`cancel`,
  `apply_effect`, `use_up`, `retaliate`, the edited number), read after the chain as it stands.
- **Each hook has its own id.** No two hooks share an id or a struct, so a script subscribed to one never hears
  another.
- **Order.** A creature: entity script, then behavior scripts, then the modifiers. A player: the world script, the map
  of the player's map, then each worn item. An item: that instance's scripts. A map: the world script, then the map's.
- **Firing.** The game fires through one `fire_hook<T>(subject, ...)` per family; `has_listener<T>(subject)` says
  whether anything would hear it, so a hook whose inputs cost something to build is skipped cheaply.
- **Refused answers.** A value the game cannot honour (a target that is not prey, a reach past the creature's sight) is
  clamped or dropped and counted per hook (`script_host::refused_answers`), never logged per tick.
- **Stacking.** Every edited number carries its read-only base beside it (`base_damage`, `base_experience`, ...), so a
  multiplier applies to the base and stacking stays predictable.

## Declared attacks (HB-0405, reworked HB-0413 2026-10-08)

A creature's attacks are data, not a hook answer. An entity or behavior script may declare them:

```cpp
scripts::attack_list attacks() const; // up to attack_list::capacity (6) attack_option entries
```

An `attack_option` is `{kind (swing | spell), spell_id, reach {min_tiles, max_tiles}, critical, critical_bonus,
cast_with_swing, cooldown_ms, chance_percent, aim (at_target | exactly | up_to), aim_past_tiles}`. The active entity
script's declaration wins, else the first active behavior script's; modifiers never declare. With none, the creature has
one swing out to its template's attack reach. Reaches are soft limits the script chooses: the framework keeps a swing's
band to 1..`spell_view_range_tiles` (13) and a spell's band to that spell's `cast_range_tiles`, the rule a player's cast
uses. A creature's `sight_range` governs only acquiring a target (the nearest-prey search); once it has a target, sight
limits nothing (user, 2026-10-08: "Aggro range is specifically for looking for enemies"). The framework then:

- **picks** by the cast-first rule among the attacks it can use now (a swing always; a spell when
  `script_world::can_cast` says so - mana and cooldown) whose band holds the gap. One roll over 0..99 walks the usable
  spells in order, each taking `chance_percent` of all attacks (default 100). A roll past them picks one of the swings
  holding the gap, evenly. If a spell held the gap but the roll missed and no swing holds it, the creature spends the
  beat and **closes in**: its chase targets its farthest swing reach until an attack is picked;
- **chases** until it stands at the farthest reach among the attacks it can use now (swings only while closing in), and
  never drops its target for being past its sight - only past the leash, which is at least that reach;
- **asks** `creature_before_attack`, handing it the pick to edit or cancel;
- **acts**: a swing (`critical` lands as attack_type 2, adding the flat critical bonus only when `critical_bonus` is
  true), a plain cast, or a cast carried by a swing (`cast_with_swing`: the swing's motion with no blow, then the spell).
  A spell's aim is the target's tile, or `aim_past_tiles` past it on the line caster -> target (`exactly`) or a random
  0..N past (`up_to`), kept to the map and the cast range. `cooldown_ms` is the framework-held cast cooldown per creature
  and spell.

Entity scripts compose the physical-attack and spellcasting modules (`scripts/entity/attack_modules/`,
`combat_script.h`); the physical module's `critical_adds_bonus_damage` flag defaults to false.

## 1. Creature (22). Heard by the creature's own scripts.

| Hook | Fires | A script may change |
|---|---|---|
| `creature_after_spawn` | `add_npc`, before the first appear packet; `cause` (`spawn_cause`) | - (a subtitle set here is in the appear) |
| `creature_after_wake` | `start_awake`; `cause` (`wake_cause`) | - |
| `creature_after_reload` | its template was hot-reloaded | - |
| `creature_before_despawn` | `remove_npc`; `reason` | - (its state is saved after) |
| `creature_before_engage` | each decision, before the nearest-first search; `current_target_id` | `target_id` (must be prey; replaces the search), `cancel` (no search this decision) |
| `creature_after_engage` | a target was taken; `target_id`, `cause` (`engage_cause`) | - |
| `creature_before_chase` | the replan; `target_id`, `distance_tiles` | `stop_at_tiles` (clamped to 1..sight), `cancel` (no chase step this decision) |
| `creature_after_disengage` | a target was dropped; `reason`, `target_id`, `heading_home` | - |
| `creature_before_attack` | the attack gate, after the pick; `target_id`, `distance_tiles` | `attack` (the picked `attack_option`), `cancel` |
| `creature_on_cast` | the cast is charged; `spell_id`, `base_mana_cost` | `mana_cost` (not below 0) |
| `creature_after_cast` | the cast went out; `spell_id`, `aim_tile` | - |
| `creature_cast_refused` | a picked cast could not go; `spell_id`, `reason` (`cast_refusal`) | - |
| `creature_on_attack` | its damage, any delivery (swing, arrow, spell, status tick, field), after the victim's armour; `victim`, `victim_id`, `delivery`, `critical`, `base_damage` | `damage` |
| `creature_after_attack` | its damage landed; `victim`, `victim_id`, `delivery`, `damage`, `killed` | - |
| `creature_attack_dodged` | its swing was evaded; `victim_id` | - |
| `creature_before_block` | a melee swing or an arrow passed its hit roll and may be blocked (HB-0770; not fired without a listener, nor for a blow from behind unless `combat.block.from_behind`); `attacker_id`, `delivery` (melee / arrow) | `block_chance_pct` (starts 0, the creature has no block of its own; clamped to 0..`combat.block.hard_cap_pct`) |
| `creature_on_hit` | damage reaching it, after the attacker's buff; `attacker_id`, `delivery`, `hp_before`, `base_damage` | `damage` |
| `creature_after_hit` | the damage landed (the killing blow too); `attacker_id`, `delivery`, `damage`, `hp_left`, `killed` | - |
| `creature_before_retaliate` | it was struck, lives, and may turn on the attacker; `attacker_id`. Also fires for a dodged or blocked swing or arrow (HB-0770), with no `creature_after_hit` before it. The default `retaliate` is computed after `creature_after_hit` has run. Known edges: a blow an `on_hit` script cuts to 0 does no harm, so it neither provokes nor fires this; summons engage a target only on a landed blow, never on a miss | `retaliate` |
| `creature_before_death` | `kill_creature`, before `mark_dead`; `killer_id` | `death_spell_id`, `death_spell_hits` (`enemies_only` / `everyone`) |
| `creature_on_death` | the kill credit, before the award; `killer_id`, `base_experience` | `experience` (0 = no award) |
| `creature_on_regen` | a creature regen tick at the gain; `pool` (hp / mp), `base_amount` | `amount` (0 = no gain) |

## 2. Item (5). Heard by that item instance's scripts.

| Hook | Fires | A script may change |
|---|---|---|
| `item_before_equip` | `handle_equip`; `player_id`, `item_guid`, `item_type_id` | `cancel` (refuse the equip) |
| `item_before_use` | `handle_use_item`, before the effect | `apply_effect`, `use_up`, `cooldown_ms` |
| `item_on_lose_durability` | `wear_item`; `base_wear` | `wear` (0 = no wear) |
| `item_after_break` | its durability reached 0 (it is unequipped as broken next) | - |
| `item_after_unequip` | the one unequip funnel; `reason` (`unequip_reason`) | - |

## 3. Map (2). Heard by the world script, then the map's.

| Hook | Fires | A script may change |
|---|---|---|
| `map_after_player_enter` | login and warp; `reason` (`map_change_reason`) | - |
| `map_after_player_leave` | warp, logout and shutdown; `reason` | - |

## 4. World (3). Heard by the world script.

| Hook | Fires | A script may change |
|---|---|---|
| `world_after_boot` | before the main loop | - |
| `world_every_second` | once a second; `unix_seconds` | - |
| `world_before_shutdown` | before `save_world` (script state is saved after) | - |

## 5. Player (8). Heard by the world script, the player's map, then each worn item.

| Hook | Fires | A script may change |
|---|---|---|
| `player_on_attack` | the player's damage, any delivery, after the victim's armour; `victim`, `victim_id`, `delivery`, `base_damage` | `damage` |
| `player_on_hit` | damage reaching the player, after the attacker's buff and the arrival grace; `attacker_id`, `delivery`, `hp_before`, `base_damage` | `damage` |
| `player_after_kill` | after the kill's experience is granted; `killed_creature_id`, `killed_creature_type_id` | - |
| `player_before_death` | before `kill_player` (every player death) | - |
| `player_on_gain_experience` | `grant_experience`; `source`, `base_experience` | `experience` (0 = nothing granted) |
| `player_on_gain_gold` | sell and gold pickup; `source`, `base_gold` | `gold` (0 = refused; a raise past the purse is refused) |
| `player_on_cast` | once at the arm; `spell_id`, `base_mana_cost` | `mana_cost` (stored on the pending cast) |
| `player_on_regen` | `regen_pool`, at the gain; `pool`, `base_amount` | `amount` (0 = no gain) |

The damage order for one blow: the attacker's `*_on_attack`, then the victim's `*_on_hit`, then the HP lands, then
`creature_after_attack` / `creature_after_hit` / `creature_before_retaliate`.

## Not built (COULD, waiting until asked for)

Creature: sleeping, changed map, step, wander goal, return to post, swing cadence, healed, status applied / ended,
pool changed, cast begin / resolved. Item: equipped, on cast, on hit / struck, dropped / picked up / repaired. Map:
player entering (refuse a warp), spawn due, weather changed, map tick. World: day phase changed, config / content
reloaded. Player: revived. With the loot system, not before: `player_on_roll_loot`. Retired by HB-0405:
`creature_decide` (it changed nothing a script could see), a target redirect at the attack gate, and the shared
damage and regen ids.

## Gaps the hooks inherit

- The killer's session is often missing (status ticks, splash, fields whose caster logged out): kill and damage hooks
  look the player up by source id, and a logged-out caster's field gets no buff. Fields and status ticks snapshot the
  caster's stats when placed but still pass the health funnel, so an after-armour buff reaches them while the caster
  is online.
- A timed event (double experience) needs only `world_every_second` to start and end it, `world_after_boot` /
  `world_before_shutdown` to save it, and one compare-and-multiply in `player_on_gain_experience`.

## Keeping hot paths cheap

No hook table = one null check; a per-instance bitmask of subscribed hooks = one bit test; hook structs on the stack
with no strings; regen hooks only at the gain; the world hook at 1 Hz; `has_listener<T>` before building a costly
input.
