# Creature scripting: per-creature scripts and shared behaviours (HB-0395)

Status: phase 1 is built - every MUST and SHOULD hook, the framework, creature mana and casting - and the first
scripts ship (the guards' declared attacks, the faction enforcer). The hooks were renamed to the before / on /
after grammar by HB-0405; the built hook list is `creature_scripting/hook_catalogue.md`.

## The user's direction (2026-10-07)

- "We also want to build a script system for entities. Such as entities that cast magic or have combat logic. ... I
  usually recommend either an external script per entity or an internal cpp and/or header file per entity."
- "I would say that per creature offers more granularity - however a behavior system would also be beneficial if we
  have multiple types of entities that are different but handle the same... Maybe allow both?"
- "For scripts, I would say that the data and logic should live inside the code itself, and maybe very little tunable
  in the database. Because it would be difficult to capture the unknowns"
- "Scripts would be the exception to data and logic. IF we want tunables we can create a scripts directory which can
  hold json settings which make it tunable via file and loaded at first load and per change on a cycle."
- "Each script would have to handle it's own json structure though." / "The entity script or behavior script will
  also need to build it's own json file in that directory"
- "Each script would need to be classified by a class... Script - base / EntityScript - derived / BehaviorScript -
  derived"
- "We should do callback a subscription hook base system, hooks are defined throughout the game code. A script
  subscribes to it via "*.subscribe<THookType>(...)" (only a suggestion) We would need to be able to handle return
  values, passing reference variables so that edits within the script change the value when finalized."
- Settings file name: "<script_type>_<name> - The user sets the name, script_type gets appended."
- Mana: "Yes creatures should regen mana at about 1%-5% rolls of max mana. Spell costs should be able overridden in
  the hook call..."
- Answers to the open questions (2026-10-07):
  - Spell power: "Creatures will use base spell damage type for spells".
  - Hit chance: "This will come when we add resistance and magic damage reduction stats."
  - Fleeing: "Creatures shouldn't flee outside of the already set parameters."
  - Bosses: "Yes this can be an opt in i.e. "BossMode = true;""
  - Summons: "another flag stating whether or not the behavior or entity script is used by summons. "SummonUse =
    false;" false by default."
  - Death casting: "Yes. We should also be able to set a creatures sub-text below their name and above their faction."
    (Slime / Explosive <- set by script / Enemy)
  - Settings files: "Kept locally".
  - "Hooks should be per entity and per action always. So the logic stays unified but the hook instance is per
    spawned entity in the world."
  - Other script types: "Yes that would be an "ItemScript", "MapScript", "GlobalEventScript" (handles non entity
    specific events that are global, such as a timed buff."
  - "All scripts, if it must hold values through reboots, should also have a state file in a metadata directory in
    scripts. This will be like the gamedata database but for scripts to reload after a reboot. So they need to be
    saved before shutdown if possible and periodically written to."
  - Mana regen: "A range from 5-10s based on when the entity was spawned, so each entity gets their own next regen
    timestamp and is checked by the game-loop or another thread."
  - Bad settings file at boot: "It should append the settings file with .bad and raise a warning on the server. One
    .bad file per script config, overwriting."
  - Folder: "I would leave it as scripts/ and scripts/metadata or something catching like that"
  - Hooks: "All hooks should be put in place first before any script takes hold. So we need to clearly identify what
    hooks we want."
  - Subtitle text: "Delivered through a cache but localization should live in the scripts settings file under a
    localization and sent via that way. Nothing stops a scripter from setting a raw value, but that is a choice rather
    than an enforceable step, since it's technically user generated code."
  - Bad settings file while running: "Script should be disabled with a single message identifying which script, and a
    message of what went bad."
  - Review answers (2026-10-07): take every MUST and SHOULD hook; "All hooks working on phase 1 - Phase 1 becomes the
    hook installation" (item and map hooks included); seed the modifier chances from 1999 "but we're holding off on
    any scripts until we thoroughly test everything"; a saved modifier goes in the metadata ("the metadata can hold
    entity information by entity spawn GUID right? Might as well put it in the metadata"); "Subtitles should be one
    line per modifier, and color set by the script"; "Scripts should list their creatures... Because I want scripts to
    be able to be ripped out as needed, adding things to the database except for "modifier chance" makes it difficult
    to not to rely on the script"; no family or level column for now ("Which can be another change later").
  - Second review answers (2026-10-07): a throwing script is disabled ("we will have to trade off on the endless loop
    gap"); player hooks "Yes"; towns: "the script can filter by map id"; "A behavior script should be single per
    entity id. Same with an Entity Script - Behavior targets one to many. Entity targets one to one, and modifiers
    target many to many."; creature spells: "It should be faction based. If the creatures wouldn't attack the
    potentially hit creature, then the damage should be limited to what it would normally attack."
  - Third review answers (2026-10-07): "Map ID's and Creature ID's should be script specific, not a shared header. If
    no scripts, no header to load. Also one less thing to keep up-to-date."; "An explosive creature would deal damage
    to all entities, because the explosion would become the worlds. So that would be an exception to the rule.";
    subtitles confirmed, "a script sets it's subtitle and subtitle color, but it is not required. If the user sets a
    subtitle but no color, then it defaults to the original 1999 gold color."; player hooks "Yes"; player damage buffs
    apply "After armor"; the loot hook is installed "with the loot system later".
  - Modifier roll: a per-creature `modifier_chance_percent` column decides whether to roll at all; the modifiers'
    relative weights split the hits.
  - Modifiers: "we will want another script type... Specifically for Explosive, Berserked and other entity modifiers.
    EntityModifierScript. This will require a chance value and always hooks into the spawning of an entity. ... right
    before the entity spawns, it should pass through this script and roll the chance to see if the entity gets it. IF
    the EntityModifierScript rolls successfully, we only take the first successful roll. i.e. a flag stating whether
    or not a modifier has been set." / "Unless you have a better idea"

## Shape

- C++, not an external VM. The game code **fires typed hooks** at the points where a creature decides or something
  happens to it. A script **subscribes** to the hooks it cares about; everything it does not subscribe to runs the
  default code untouched.
- A hook carries its inputs plus **reference fields** for the values the game will use. Subscribers edit those in
  place; the game reads them after the last subscriber, so the edited values are final.
- **Per entity, per action** (user, 2026-10-07). The logic is one class; each spawned creature gets **its own script
  instance**, which subscribes into **that creature's own hook table**. A hook fires for one creature and one action,
  and only that creature's instances hear it. Per-creature state is plain members of the instance.
- Two kinds of script per creature, asked in order: its **entity script** (this one creature type), then its
  **behavior script** (shared by many types), then the default code.
- **Scripts list their own creatures in code** (their filter step, section 2c). The database holds nothing about
  scripts except `creatures.modifier_chance_percent`, so a script can be ripped out and leave no trace to clean up
  (user, 2026-10-07).
- Each script carries its data as named `constexpr` values in its own code. Tunables live in a per-script JSON file
  the script defines, parses and writes itself (section 5).
- **What changes live and what needs a rebuild**: settings files (numbers, weights, localization) reload live on the
  2-4 s poll; `modifier_chance_percent` reloads with the `creatures` content reload; a script's
  logic, a new script or a new hook is C++ and needs a rebuild and a restart.
- Naming: `script`, `entity_script`, `behavior_script`; hooks are `hook_<family>_<before|on|after>_<action>` structs
  (HB-0405). Nothing is called a bare
  `behaviour`, since `spell_definition::behaviour` already means a spell resolver.

## 1. Hook catalogue (phase 1)

The hooks as built - creature, item, map, world and player, with where each fires and what a script may change - are
`creature_scripting/hook_catalogue.md`.

Each hook is a plain struct. `const` fields are inputs; `&` fields are what the subscriber may change. **Phase 1 installs
every MUST and SHOULD hook in the catalogue - creature, item, map, world and player - and each one works** (user,
2026-10-07). The MUST set: `creature_after_spawn` (in `add_npc`), `creature_before_engage`, `creature_before_attack`
(the attack the framework picked from the creature's declared attacks - HB-0405), `creature_after_hit`,
`creature_before_death`, `creature_on_regen`, `creature_on_cast`. Modifier selection at spawn is not a hook (section
2c).

**Groundwork phase 1 must do first** (from the catalogue's findings): one fire point where today's logic is written
twice (creature damage, the attack-gate reach test, status removal, item unequip); a target switch that keeps the
leash anchor, because `take_target` re-anchors the leash (`world_runtime_creature_ai.cpp:46-60`) and a script that
re-targets mid-chase would otherwise drag a boss off its post; and the health funnel returning the damage it applied,
because spells, arrows and status ticks show their number before the funnel runs, so a changed number would be wrong
on screen.

Untouched: the leash and tether rules, evade, path planning, return-to-post, HP regen. A script moves a creature only
through the values it hands back. There is no flee hook: creatures flee only under the rules they already have (user,
2026-10-07).

**Who a creature's spell can hit (user, 2026-10-07): faction based.** An area spell cast by a creature damages only
what that creature would attack - the same prey rules its targeting uses (`player_is_prey` / `creature_is_prey`) - so
a pack caster's fireball spares its own kind. **The exception is an explosion** (user, 2026-10-07: "An explosive
creature would deal damage to all entities, because the explosion would become the worlds."): a cast intent carries a
target rule, `faction` by default or `everyone`, and a death blast asks for `everyone` - it hits players, summons and
other creatures alike. Invulnerable NPCs (shopkeepers) stay undamaged as they are today.

**Spell power and hit chance (user, 2026-10-07).** A creature's spell deals the spell's base damage for its damage
type, with no caster stat scaling. There is no creature hit roll for now; it arrives with the resistance and magic
damage reduction stats.

## 2. The subscription model

**Class hierarchy (user, 2026-10-07).** In house snake_case:

```cpp
class script                              // base: initialize(), settings and state contracts, name and id
class entity_script : public script       // its filter matches exactly one creature type
class behavior_script : public script     // its filter matches many; one registered entry per config
class entity_modifier_script : public script // Explosive, Berserk...; picked per spawn by weight (section 2c)
// later, same framework (user, 2026-10-07):
class item_script : public script         // one item type; its hooks fire per item instance
class map_script : public script          // one map
class world_script : public script       // events tied to no entity, e.g. a timed world buff; world_ and player_ hooks
```

A concrete script derives from one of the derived classes, never from `script` directly. The registry holds one
**factory** per id; when a creature spawns, the factory builds that creature's instance and the instance subscribes
into the creature's hook table from `initialize` (user, 2026-10-07: renamed from `subscribe`, which read like the constructor):

```cpp
class behavior_caster final : public behavior_script
{
public:
	void initialize(hook_subscriptions& hooks) override
	{
		hooks.subscribe<hook_creature_before_attack>(this, &behavior_caster::handle_before_attack);
		hooks.subscribe<hook_creature_on_cast>(this, &behavior_caster::handle_on_cast);
	}
	attack_list attacks() const;              // its spells and its swing, as data (HB-0405)
private:
	hook_flow handle_before_attack(hook_creature_before_attack& hook); // edit or cancel the picked attack
	hook_flow handle_on_cast(hook_creature_on_cast& hook);             // e.g. hook.mana_cost = hook.base_mana_cost / 2

	const caster_config& m_config;            // shared, from the registered entry
};
```

A hook as the game code defines and fires it:

```cpp
struct hook_creature_on_cast
{
	static constexpr hook_family family = hook_family::creature;
	static constexpr hook_id id = hook_id::creature_on_cast;
	const hook_context& context;  // the creature's view and world queries
	const std::int32_t spell_id = 0;
	const int base_mana_cost = 0; // the spell's cost, for a multiplier that should not stack
	int& mana_cost;               // charged as it stands after the last subscriber
};

int mana_cost = spell.mana_cost;
static_cast<void>(fire_hook<scripts::hook_creature_on_cast>(creature, now,
	[&](const scripts::hook_context& context)
	{
		return scripts::hook_creature_on_cast{.context = context, .spell_id = spell.id,
		                                      .base_mana_cost = spell.mana_cost, .mana_cost = mana_cost};
	}));
charge_creature_mana(creature, std::max(0, mana_cost));
```

- **Return value.** A subscriber returns `hook_flow::continue_chain` or `hook_flow::end_chain` (HB-0405). `end_chain`
  only skips the scripts after it in this firing; it never changes what the game does. Every game effect is a named
  field (`cancel`, `apply_effect`, `use_up`, `retaliate`, the edited number), read after the chain as it stands.
- **Order.** The entity script's subscriber, then the behavior script's, then the default code. One subscription per
  script per hook.
- **The default code stays where it is.** The game reads the hook's fields after the chain and the existing body runs
  with them, so phase 1 moved no AI code. A creature's attacks are the exception: they are declared data
  (`attack_list attacks() const`, HB-0405), picked by the framework by the gap, and the chase stops at the farthest
  one it can use.
- **Fast path.** A creature with no scripts has no hook table, and firing is one null check; a table with no
  subscriber for this hook is one lookup. Firing allocates nothing; instances and their subscriptions are built once
  at spawn and destroyed with the creature.
- **Context.** `hook_context` holds the clock (`clock_seconds`, `clock_ms`), a read-only `creature_view` for a
  creature hook (`self()`: id, type id, map, tile, hp / mp and their max, awake, dead, summon, survives reboot,
  target, statuses, its template), the script's own lines and notices (`set_subtitle`, `clear_subtitle`,
  `tell_player`, `tell_everyone`), and a `script_world&` query interface (`roll_percent`, `roll_between`,
  `distance_tiles`, `weakest_prey` / `nearest_prey` through the existing prey filters, `is_player`, `can_cast`). The
  instance's own members are its state.
- **A script that throws is disabled** (user, 2026-10-07): the framework calls each subscriber inside a try/catch (free
  unless something throws); an exception disables that script with one message naming it and the fault, the same as a
  bad settings file. A crash or an endless loop cannot be caught - an accepted gap - but a subscriber that runs over a
  time budget logs once per script.
- **Validation.** The game checks what comes back: a target must pass the prey rules, a cast must be in range and
  affordable, a cost may not go below 0. A refused value is counted, never logged per tick, and the default applies.

## 2a. Script flags

Each script sets two opt-in flags in its own code (the user's `BossMode` / `SummonUse`, in house case):

```cpp
class entity_abaddon final : public entity_script
{
	static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};
};
```

- **`boss_mode`** (default `false`): once woken, the creature does not fall asleep while it has no player near. It
  still obeys every world rule (leash, tether, death). Applies to the creature whose entity or behavior script sets it.
- **`summon_use`** (default `false`): a summoned copy of the creature runs this script. When `false`, a summon skips
  this script and runs the next one down, or the default code.

## 2b. Creature subtitles

Scripts can add lines drawn **under the creature's name and above its faction**, **one line per script that sets
one**, each **in a colour the script chooses** (user, 2026-10-07: "Subtitles should be one line per modifier, and
color set by the script"):

```
Slime
Enraged     <- the entity script's line, in its colour
Explosive   <- the modifier's line, in its colour
Enemy
```

- A creature runs at most three scripts (entity, modifier, behavior), so at most three lines, stacked in that order.
- **Colour is optional** (user, 2026-10-07): a line set without a colour draws in the original 1999 gold (the 1999
  client drew ability text in RGB 240, 240, 70 - `Client/Game.cpp` `DrawNpcName`, :29161), added to `ui_colors.h` as
  the named default. The default is the client's: a line with no colour carries a "no colour" flag on the wire, not
  the gold value.
- A script sets or clears its own line through `hook_context::set_subtitle(key, colour)` (colour optional), usually at
  `creature_after_spawn`, and may change it at any time (for example `Enraged` below 50% HP). It cannot touch another
  script's line.
- **The text lives in the script's own settings file**, under a `localization` block keyed by locale then string key
  (user, 2026-10-07). The server reads it with the settings and ships every script's localization through the cache;
  a settings change reaches clients through the cache refresh. The default colour is a `constexpr` in the script,
  tunable in the same file.
- Raw text is allowed: a scripter may set a literal instead of a key. That is the scripter's choice, not something the
  framework enforces, since scripts are user-written code.
- Wire: the creature appear packet gains up to three `{u16 subtitle_id, u8 has_colour, u8 r, u8 g, u8 b}` lines (an id indexes the
  cached script strings, 0 = no line), and a small change notice carries one line's new value to every client that
  sees the creature. Client and server agree the packet shape before either side is written.
- **Ids are stable**: an id is assigned once per (script, key) for the server's lifetime and never reused, so a
  settings reload that adds or edits text cannot make a creature already on screen point at the wrong line.
- **Raw text uses the same path**: the server interns a raw string into the same table the first time it is set and
  the cache delivers the new entry, so the wire carries only ids and a creature walking into view later still shows
  it.
- Client: the nameplate draws the lines between name and faction, in the nameplate's font and each line's colour; an
  id the cache does not hold draws nothing.

## 2c. Entity modifiers (user, 2026-10-07)

An `entity_modifier_script` (Explosive, Berserk, ...) is not linked from a table: it carries a **weight** and a
filter step, and the framework picks **at most one** for a creature **right before it spawns**. Selection is the
framework's job, not a subscriber chain: the modifiers never see each other.

- **The roll: the creature's modifier chance, then the modifiers' weights** (user, 2026-10-07: "This can also be a
  new column on the entities anyway... i.e. "modifier chance" 100% is leaving it up to the modifier(s) script(s) to
  weight distribute. 50% would be only 50% of the time will we roll for a modifier"). Per spawn:
  1. Roll the creature type's **`creatures.modifier_chance_percent`**. A miss spawns it plain.
  2. On a hit, pick one eligible modifier **in proportion to the modifiers' relative weights**. No scripter has to
     know about any other script.

  Example: chance 20, modifiers weighted 100 / 100 / 25 -> 8.9% / 8.9% / 2.2%, and 80% spawn plain. At 100 every
  eligible creature gets one, split by weight. Adding a modifier never changes how many creatures get one, only how
  that share is split. If no modifier accepts the creature, it spawns plain. This is the 1999 shape (`iProbSA` per
  creature type, then a pick within the allowed abilities).
- **The column**: `creatures.modifier_chance_percent` (INTEGER NOT NULL DEFAULT 0, CHECK 0..100), 0 = never modified.
  Proposed seed: the 1999 per-type `iProbSA` values from `MobGenerator` (mostly 20, range 5-35), 0 for town animals,
  fixed NPCs and anything 1999 never rolled.
- **Target creatures and maps by named id, inside the script** (user, 2026-10-07: "Best practice would be to create
  constexpr values naming the creature so when used it's easy to read." / "Map ID's and Creature ID's should be script
  specific, not a shared header. If no scripts, no header to load."). Each script names the ids it uses as its own
  `private static constexpr` values, never bare numbers and never in a shared header; two scripts naming the same
  creature each carry their own copy:

  ```cpp
  class explosive_modifier final : public entity_modifier_script
  {
  	struct creature_ref { std::int32_t id = 0; std::string_view internal_name; };
  	struct map_ref { std::int32_t id = 0; std::string_view internal_name; };
  	static constexpr creature_ref abaddon = {.id = 81, .internal_name = "abaddon"}; // illustrative ids
  	static constexpr map_ref aresden = {.id = 1, .internal_name = "aresden"};
  };
  ```

  `creature_ref` / `map_ref` themselves are framework types. Each named id carries the `internal_name`, and the boot
  check compares both against the catalogs, so a renumbered or renamed creature or map is a load fault naming the
  script, not a silent mis-target; that check is what keeps per-script copies honest.
- **Targets are queryable, so nobody searches or hand-lists** (user, 2026-10-07: "This list of creatures should be
  queriable some how to avoid mass searching or pre-populating."):
  - **The script does the selecting: a filter step** (user, 2026-10-07: "Or we rely on the script to manage the
    entity searching. i.e. a filter step"). Each script implements one predicate over a creature template, written
    however it likes - named ids, fields, any logic:

    ```cpp
    bool explosive_modifier::targets(const creature_template& creature)
    {
    	return creature.faction == enemy_faction && creature.is_aggressive && creature.id != abaddon.id;
    }
    ```
  - **Resolved once, then indexed.** At boot, after a `creatures` reload, and after a modifier's settings change (its
    weight, or targets its filter reads from settings) the registry runs the filter steps over the catalog once and builds a lookup by creature id: `registry.modifiers_for(creature_id)` returns that
    creature's eligible modifiers with their weights, so a spawn reads one list and never scans scripts or creatures.
  - **Queryable from outside.** `worldserver --list-script-targets` prints, per script, the creatures its filter
    matched (and per creature, the scripts that apply), so a scripter can check a filter without a running server; the
    self-test asserts every filter matches at least one creature.
  - Creatures have no level or family today (`creature_template`, `creature_service.h:19`); a filter step can still
    say "undead" by naming ids. A family system is a possible later change (user, 2026-10-07).
- **Two checks**: `targets(const creature_template&)` is static and indexed (which creature types); `accepts(const
  creature_view&)` is optional and asked per spawn (this map, this spawn kind - for example no Explosive slime in a
  town, no modifier on a `boss_mode` creature). Towns are excluded by map id in `accepts` (user, 2026-10-07), using
  the script's own named map ids; no map column. Only modifiers passing both share the weighted pick. Summons consider
  only modifiers that set `summon_use`.
- **Once applied**, the modifier is a per-creature instance like any script: it subscribes to that creature's hooks
  (Explosive to `creature_before_death` for its blast, Berserk to `creature_on_attack` and a cadence hook not built yet) and sets
  the subtitle (`Explosive`, `Berserk`) from its own settings localization, so the first appear packet already
  carries it.
- **Order with the other scripts**: entity script, then the modifier, then the behavior script, then the default code.
- **Pick point**: the modifier pick (`accepts_spawn`, then the weights) runs at the **end of `roll_creature`** (`world_runtime_spawns.cpp:438`), which
  every new creature goes through (boot fresh :187, respawn :487, random :646, summon `world_runtime_summons.cpp:354`).
  It cannot wait for `add_npc`: boot fresh and respawn save the creature's row before `add_npc`. At that point the
  creature is a local value - not listed, not on a tile, not awake - and no appear packet has gone out, so a subtitle
  set there is in the first one. `roll_creature` gains a spawn-kind input (fixed / respawn / random / summon). The
  framework rolls the creature's chance, reads `modifiers_for(creature_id)`, asks `accepts`, picks by weight, and
  builds the winner's instance, which subscribes to the creature's own hooks.
- **Persisted creatures keep their modifier through the metadata** (user, 2026-10-07: "Might as well put it in the
  metadata"). Each modifier's state file (section 5a) lists the spawn guids it is on. At boot the framework reads the
  modifier state files once into a guid -> modifier lookup, and `resume_creature` rebuilds that modifier instead of
  rolling. A modifier ripped out of the code leaves an orphan file: one warning, and its creatures come back plain.
  Because a creature's row is saved the moment it spawns but the state file only periodically, **assigning a modifier
  queues an immediate (debounced) state write**, so a crash can only lose an assignment made in the last moment.
  Random spawns and summons are never saved and roll again each boot (as in 1999). A respawn rolls fresh.
- **Modifiers act through hooks, not by writing stats**: a `creatures` reload re-applies the template and clamps the
  creature's stats (`world_runtime_content.cpp:417-422`), which would wipe a direct stat change. Berserk changes damage
  through `creature_on_attack`; its cadence needs a COULD hook (`creature_swing_cadence`) built first.
- **1999 precedent** (`working/reference/original/HGServer/Game.cpp`): only mob generators rolled, once per creature,
  with a chance set per creature type (`iProbSA`, 5-35%, most at 20%) and then an even pick within that type's
  ability group (`_cGetSpecialAbility` :40837, a 2004 community table). One ability per creature: Clairvoyant,
  Destruction of Magic Protection, Anti-Physical, Anti-Magic, Poisonous, Critical Poisonous, Explosive (casts spell 30
  on its own tile at death, :11221) and Critical Explosive (spell 61). Fixed map NPCs and player summons got none.
  Berserk was a separate 1-in-3 roll on some maps, so a 1999 creature could be Berserk and Explosive at once; the
  at-most-one rule here is a deliberate change. The client drew the ability text in yellow under the name from a
  status code, with client-owned strings.
- **Explosive needs creature casting** (phase 2's `resolve_creature_cast`), and its cast fires as the creature dies,
  so that cast must not be abandoned by its caster's death.
- **Settings**: the weight lives in the modifier's code as a `constexpr` default and is tunable in its settings file
  (`entity_modifier_explosive.json`).

## 3. Registry and linking

- Ids are explicit, never-reused enums per type (`entity_script_id`, `behavior_script_id`, `entity_modifier_id`, ...;
  `none = 0`), used in code and logs; files are named by the script's name. Every value goes to the wiki agent in the
  same wave.
- One aggregate header per type (`scripts/entity_scripts.h`, `scripts/behavior_scripts.h`,
  `scripts/entity_modifiers.h`, ...), each declaring one `register_all(...)` written as a plain list (no
  self-registration, no static-init-order trap). Ripping a script out is deleting its files and its line there.
- **Script files are scoped by type** (user, 2026-10-07: "I would also like to scope scripts by type i.e. behavior,
  and entity/<entityname>/*(cpp/h)"): `scripts/behavior/<script>.*`, `scripts/entity/<entityname>/*` (one folder
  per creature family sharing a script base - the three guards live in `scripts/entity/guard/`), and later
  `scripts/modifier/`, `scripts/item/`, `scripts/map/`, `scripts/world/`. The VS filters mirror the folders,
  one sub-filter per type and per entity even when it holds a single unit.
- `script_registry` is owned by `world_runtime` and filled once at boot. It owns one entry per id: the shared logic's
  config, its settings, its filter step and a factory. A duplicate id or name throws at boot.
- **Linking is the filter steps**: at boot and after a `creatures` reload the registry runs every filter step and
  builds the lookup by creature id - which entity script, which behavior script, which modifiers.
- **How many each may match** (user, 2026-10-07):

  | Type | Script -> creature types | Per creature type |
  |---|---|---|
  | entity script | exactly one | at most one |
  | behavior script | one or many | at most one |
  | entity modifier | many | many (one picked per spawn) |

  A second entity or behavior script matching the same creature type, or an entity script matching none or more than
  one, is a boot fault naming the scripts; the creature type runs without the conflicting scripts until it is fixed.
- Each creature's instances and hook table live in a `creature_scripts` side table keyed by guid (beside `npc`, since
  self-tests copy `npc` by value), built at spawn and erased in `remove_npc`; creatures with no scripts get no entry.
- A `creatures` reload that changes which scripts match a creature rebuilds that creature's instances.

## 4. Data in code

A behavior id selects a registered **entry**: the logic plus a `constexpr` config, so many creatures share one class
with their own numbers:

```cpp
struct caster_spell { int spell_id = 0; int min_range_tiles = 0; int max_range_tiles = 0; int cooldown_ms = 0; };
struct caster_config
{
	std::span<const caster_spell> ladder; // first affordable, ready, in-range spell wins (1999 ladder)
	int cast_chance_percent = 0;          // per cadence (1999 iDice(1,2))
	int cast_pause_ms = 0;                // rest after a cast (1999: 2000)
	bool casts_when_adjacent = false;
	bool skips_magic_protected = false;   // 1999 AI level >= 2
};
registry.add(behavior_script_id::caster_orc_mage, "caster_orc_mage", std::make_unique<behavior_caster>(orc_mage_caster));
```

Spell ids referenced from code are checked against the spell catalog at boot and on a spells reload (refused if a
caster's spell would vanish).

## 5. Per-script JSON settings

- Source: `src/server/scripts/` (the framework at its root; `entity/`, `behavior/`, later `item/`, `map/`,
  `world/`). Runtime: `bin/server/scripts/` for settings, `bin/server/scripts/metadata/` for state.
- Directory: `bin/server/scripts/`. File name: **`<script_type>_<name>.json`**. The script supplies `name()`; the
  framework prepends its type (`entity`, `behavior`, later `item`, `map`, `world`), so `entity_abaddon.json`,
  `behavior_caster_orc_mage.json`. Names are unique within a type.
- Settings belong to the script, not the instance: every creature running it reads the same settings.
- **A script declares a settings struct; the framework populates it or fails** (HB-0403, user 2026-10-07: "Some
  auto-magic such as defining a struct which gets populated by the framework or fails"). The struct's member
  initializers are the defaults, its `fields` table names each key, member and bounds (`script_setting_fields.h`:
  `whole_number`, `whole_number_list`), and an optional `check(fault)` holds a rule across fields. The framework reads
  onto a fresh `settings_type{}` (a missing key keeps its default), writes and resets from the same table, and no
  script writes a reader, a writer or a defaults function.
- **A missing file** is written by the framework from `settings_type{}`, with a header comment naming the script. An
  existing file is never rewritten.
- The framework finds and reads the files (comments allowed, the server config's reader), polls them on the config's
  cycle (2-4 s), and applies all-or-nothing. A change takes effect on the creature's next hook.
- **A bad file** (user, 2026-10-07): the framework renames it to `<script_type>_<name>.json.bad`, overwriting any
  earlier `.bad` for that script (one per script), raises a warning on the server, and the script runs on its code
  defaults and writes a fresh default file. At boot the server keeps starting.
- **A file that goes bad while running** (user, 2026-10-07: "Script should be disabled with a single message
  identifying which script, and a message of what went bad."): the script is **disabled** - its creatures fall through
  to the next script down or the default code - and the server logs one line naming the script and the fault. The
  file stays where it is for fixing; the next good save on the poll re-enables the script with the new settings.
- The files are **kept locally** (user, 2026-10-07): `bin/server/scripts/` is gitignored.

## 5a. Script state through reboots (user, 2026-10-07)

- Opt-in: a script that must keep values through a reboot implements `save_state() -> nlohmann::json` and
  `load_state(const nlohmann::json&) -> bool`; the default saves nothing.
- File: `bin/server/scripts/metadata/<script_type>_<name>.state.json` (kept locally, like the settings), holding the
  script's own shared state plus one entry per instance keyed by its **durable id** (a fixed-spawn creature's guid,
  later an item's id). Random spawns and summons are never persisted (`npc::is_persisted()`), so they keep no state.
- **Written periodically** (`scripts.state_save_seconds`, 60 proposed) **and at a clean shutdown**. The sim thread only
  serializes; a worker thread writes, to a temporary file renamed over the old one, so a crash mid-write leaves the
  last good file.
- In DEV the supervisor force-kills the servers on restart, so the clean-shutdown save rarely runs there; the periodic
  save is what DEV relies on.
- **Read at boot**: an instance whose creature spawns with a saved entry gets `load_state`; a refused entry or a broken
  file logs one line and the instance starts fresh. Entries whose creature no longer exists are dropped on the next
  write.

## 6. Creature mana

- Creatures regenerate mana on **their own timer** (user, 2026-10-07): at spawn each creature rolls an interval in
  **5-10 s** (`creatures.mana_regen_min_seconds` 5, `creatures.mana_regen_max_seconds` 10) and keeps it, so its
  next-regen timestamp is staggered from its spawn time. Each regen adds a roll of **1-5% of max MP**
  (`creatures.mana_regen_min_percent` 1, `creatures.mana_regen_max_percent` 5), capped at max.
- The sim tick checks the due timestamps beside the existing HP regen, only for awake creatures; a creature waking
  from sleep resumes its timer rather than catching up.
- The roll passes through `creature_on_regen`, so a script can change it.
- A creature cast is charged through `creature_on_cast`, so a script can override any spell's cost (user,
  2026-10-07).

## 7. Threading and budget

- Subscribers run on the sim thread inside the 20 Hz tick; no DB, file, network or blocking. Subscribers
  are NOT `noexcept`: a throw must reach the framework's catch, which disables the script (section 2), where
  `noexcept` would end the server.
  JSON reads happen on the config poll, never inside a hook.
- Decision hooks fire at most once per `npc_decision_interval_seconds` (0.5 s); cast and attack hooks only when the
  attack cadence allows; at most 2 prey queries per subscriber call.
- Each fire is timed into `creature_ai_cost`; the bench measures Debug and Release. **Decision and combat hooks never
  fire while a creature is asleep** (a hit wakes it first). **Lifecycle hooks fire regardless**: `creature_after_spawn`
  (in `add_npc`, so a boot fires it for the whole population, asleep), `creature_before_despawn`,
  `creature_after_reload`.

## 8. Testing (all `DEF_CLAUDE_TESTING`)

- Pure subscriber tests against a fake `script_world` and a seeded roll.
- A chain test with probe scripts in a reserved id range: order, `continue_chain` vs `end_chain`, reference edits seen by the next
  subscriber and by the game, nothing fired while asleep, the fast path.
- Registry test: unique ids and names, every enum registered, every code spell id present.
- Faults: a probe subscriber that throws disables only its script, with one message; two behavior scripts on one
  creature type, or an entity script matching zero or two types, is a boot fault naming them.
- Creature area spells: a `faction` cast hits only what the caster would attack; an `everyone` blast hits every
  damageable entity in its area.
- Instances: two creatures on one script keep separate state; a hook fired for one is not heard by the other; a
  despawn destroys its instances.
- State: save, reboot and load round-trips an instance's state; a broken state file starts fresh; random spawns write
  nothing.
- JSON: a script writes its default file under the `<script_type>_<name>` name, reads it back identically, refuses a
  bad file at boot (`.bad`, warning, defaults), disables the script on a bad live save and re-enables it on the next
  good one, and picks up a change on the poll.
- Mana: each creature's interval sits in 5-10 s and stays put, each regen inside 1-5% and the cap; a `creature_on_cast` override is what gets charged.
- Modifiers: over many seeded spawns a creature's chance decides how many get one and the weights split them
  (chance 20, weights 100/100/25 -> 8.9/8.9/2.2%), never two at once; an ineligible
  creature never gets one; a persisted creature restores its modifier through a reboot.
- Flags: a `boss_mode` creature stays awake with no player near and a plain one sleeps; a summon runs a script only
  when `summon_use` is set.
- Subtitle: a set id reaches the appear packet and a change reaches watching clients; on the client the line draws
  between name and faction (bridge check by the test agent).
- Integration through `self_test_rig`: an orc mage casts at range for the spell's base damage, melees adjacent, spends
  and regains MP; an explosive creature casts its death spell at its own tile.

## 9. Phases

1. **Hook installation** (server, sql, client) - every MUST and SHOULD hook in the catalogue, creature, item, map,
   world and player (the loot hook waits for the loot system), **installed and working** (user, 2026-10-07):
   - the groundwork: one fire point where logic is written twice today, the leash-keeping target switch, the health
     funnel returning applied damage, the item instance lifecycle and one unequip funnel;
   - creature mana regen (a behaviour change, accepted) and the caster-free spell core with `resolve_creature_cast`,
     so `creature_on_cast` and the cast path have real fire points;
   - the framework: `script` and its derived types, the two flags, the registry and filter-step linking, per-creature
     instances, settings, localization and state files, `bin/server/scripts/` gitignored;
   - `creatures.modifier_chance_percent` seeded from the 1999 per-type values; the subtitle lines on the wire and the
     nameplate;
   - acceptance: every hook proven by test-only probe scripts (fires, order, `end_chain`, reference edits), every existing
     self-test passing, and the AI bench within noise in Debug and Release.

   **No real script ships until phase 1 is thoroughly tested** (user, 2026-10-07).
2. **First caster** (server, client): `behavior_caster` with orc mage and liche entries and their settings files. The
   client must show a creature as a spell's caster (packet contract first).
3. **First per-creature scripts and modifiers** (server): the `Explosive` modifier (its blast through
   `creature_before_death`, its subtitle line); Abaddon (`boss_mode`) subscribing to `creature_after_hit` (enrage below 50% HP,
   line `Enraged`) and `creature_before_engage` (lowest-HP target every 6 s), with its caster behavior casting.

## 10. Open questions for the user

None open. Phase 1 is built; HB-0405 settled the hook names and the declared attacks.
