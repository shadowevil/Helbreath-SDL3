## Server settings can be changed while the world is running, wounded creatures heal when left alone, and the bag limit counts stacks

### SQL

**Added**
- `hb_world.items.max_stack` carries `CHECK (max_stack = -1 OR max_stack BETWEEN 1 AND 32767)`: -1 is unlimited (gold), the upper bound is the client cache's int16 (HB-0282).

**Changed**
- World model fingerprint is now `18106a970521bced` (was `4eb3e75c35c4f54a`); an existing `hb_world` takes the CHECK as one additive statement on an ordinary boot, with no data migration and no destructive opt-in.

### Server (login/world)

**Fixed**
- A syntax error in `worldserver.json` no longer makes the world run on all defaults: the file is refused with the file and line named.
- A wrong-typed config value no longer throws out of the parsers; it is reported by key and the whole config is refused.
- Unknown config keys now warn in every block, not only `combat`.
- A shop buy, buy-back or pickup no longer mints one row over the item's `max_stack`; `grant_item` fills under-max stacks first and splits the leftover into rows of at most `max_stack`, and pickup now goes through it (HB-0282).
- New bag rows wrap the placement fan every 25 rows (`next_bag_slot`) instead of walking off the chest.
- A bag larger than the inventory snapshot's 256-row bound logs an error naming the character and the rows dropped, instead of clamping silently.

**Added**
- One key table (`world_key_table()` in `src/server/world_config.h/.cpp`, mechanism in `src/shared/util/config.h/.cpp`) holds every key's default, unit, range, reload class and description, and drives validation, the diff log and the generated comments.
- Hot reload of `worldserver.json`: a 2 s time/size poll with a one-poll debounce and content hash, a tick-boundary swap, and one `config: key: old -> new [class]` line per changed key; a bad file is refused whole and the running config kept.
- An untracked `worldserver.local.json` / `loginserver.local.json` override layered over the tracked file (`bin/server/*.local.json` in `.gitignore`).
- `--write-default-config <file>` on both servers writes the commented template.
- A refused config at boot exits with code 78.
- Keys `creatures.attack_min_seconds`, `attack_variance_ms`, `wander_stay_chance`, `sleep_grace_seconds`, `activation_view_percent`, `respawn_jitter_ms`, `players.arrival_grace_seconds`, `combat.durability.weapon_wear_per_hit`, `armor_wear_per_hit`, `combat.death.revive_hp_fraction`, `experience.creature_defense_softness`, `experience.level_up_full_heal`, `chat.rate_period_seconds`, `chat.rate_burst` and `sim_report_seconds`, each seeded with the constant it replaces.
- Global creature factors `creatures.damage_factor` (live), `creatures.health_factor` and `creatures.respawn_rate_factor` (new spawns and new countdowns only), 1.0 being the authored value.
- Creature HP regeneration from the template's `regen_time` / `regen_percent` / `regen_tick`, behind the live switch `creatures.regen_enabled`; summons and corpses never regenerate (rule choices open on HB-0283).
- Lowering `combat.stat_caps.per_stat`, `.total` or `experience.max_level` below what a character holds is refused per key on reload.
- `bag_intake_of`, `bag_slots_used`, `row_slots`, `stack_cap` and `self_grant_slots_wanted`: the one slot rule every way into the bag asks, with `bag_tops_up_at` as the single switch for topping up a stack while at or over the limit.
- Partial pickup: what fits is taken and the ground stack keeps its instance id with a reduced quantity (`ground_row_update`, re-streamed as vanish + appear).
- `log_bags_over_limit`: lowering the bag limit is accepted and logs each entered character over it.
- `self_test_bag_slots` (27 checks) and a bag-limit range/reload check in `self_test_world_config`.

**Changed**
- `bin/server/worldserver.json` and `loginserver.json` are generated, `//`-commented, all-defaults files; the dev values moved to `worldserver.local.json`.
- `world_runtime` takes one `world_config`; the tuning constants it replaced are gone from the header.
- The login server validates its config against a key table (all restart class) and refuses a file with no `password_pepper`.
- The 19 client-mirrored keys are logged as needing a restart on reload and are not applied until the client push message exists.
- `ground_items.inventory_item_max` counts slots, not quantity: a stack is one slot up to `max_stack`, worn pieces count, gold takes none; range 1..1800, still live.
- The self-grant spell gate, the impact grant, shop buy and buy-back refuse whole when the grant does not fit in slots.

**Removed**
- `default_config()` in both servers, and `unknown_combat_keys` with its `combat`-only warning (the key table supersedes them).
- `bag_item_load` (the quantity sum).

### Project

**Added**
- `src/tools/scripts/server_config.ps1`, the comment-tolerant, override-aware config reader for the PowerShell tools, with a `-SelfTest`.

**Changed**
- `dev_servers.ps1` logs `CONFIG REFUSED` on exit code 78 and exits without restarting the pair.
- `db_schemas.ps1`, `dev_servers.ps1`, `extract_world_seed.py` and `hb_driver` (`common.py` `read_server_config`, `player_db.py`) read the layered, commented config.
- `server-tuning.md`, `environment.md` sect. 3 and `worldserver_config_audit.md` describe the two-file layout, the reload classes and exit 78.
- `decisions/item-systems.md`, `worldserver_config_audit.md` and two dev fixture comments describe the slot rule; `plans/inventory_limit.md` is the HB-0282 plan.

Summary: the world config is now a validated key table with layered files and hot reload (`world_config`, `shared/util/config`), fifteen former constants and three creature factors became keys, creature HP regeneration is built behind a switch, and the bag limit is a slot count enforced through one rule with `max_stack` checked in the schema. (2026-10-01)
