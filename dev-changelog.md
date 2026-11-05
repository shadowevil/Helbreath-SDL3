## Creatures drop items and gold, every kill counts, and spell damage pays experience

### SQL

**Added**
- World model (HB-0875): tables `drop_lists` and `drop_list_entries`; creature reward columns `primary_drop_list_id`, `secondary_drop_list_id`, `drop_passes_min/max`, `gold_drop_chance` DECIMAL(5,4), `gold_drop_min/max` and `drops_nothing`. `gold_min` / `gold_max` stay, unread, because the 0110 / 0120 / 0162 / 0201 baselines still write them.
- hb_world `0207_creature_drop_flags.sql` (0.4.5-alpha): `drops_nothing` on creatures 7, 8, 49, 56, 57, 58, 101, 102, 103, guarded by (id, internal_name); `gold_drop_chance` 0.21 elsewhere.
- hb_world `0208_creature_gold_drops.sql` (0.4.5-alpha): gold ranges for 53 creatures, slime 1-4 up to Abaddon about 400-1600 per pass (k = 0.8974).
- hb_world `0209_creature_drop_lists.sql` (0.4.5-alpha): 80 drop lists, 1262 entries, authored from the helbreath.net item-to-creature lists for items we have. Creature parts are in the primary list of the creature that naturally drops them; recipes are secondary drops by their reagents' region at 1-2% per kill, scaled per pass on multi-pass creatures.
- `stage/server/db/dev/affix_drop_test_fixture.sql`: a hand-run DEV fixture that gives hatchet, short sword and rapier affix store 1 and the wooden, leather and targe shields store 2; its revert block sets them back to NULL.
- Per-id changed-checksum accept (HB-0879): `side_options::accept_changed_migrations` (a list of migration ids) maps to Schemata's `MigrateOptions::accept_changed`. It is DEV only (refused by `policy_admitted` elsewhere), and each schema receives only the ids in its own listing. The live `apply_pending_data_migrations` call passes an explicitly empty list.

**Changed**
- Schemata re-vendored from rc.24 to v0.1.0-rc.27 (`030da394`). `MigrateOptions` and `StartupOptions` grew, so everything is rebuilt; rc.25 and rc.26 had no API change. A CHECK on a new column with a numeric default now applies in one ensure (SCH-0058, SCH-0063).

**Changed**
- hb_world `0210_spell_damage_grants_experience.sql` (0.4.5-alpha; HB-0881): `grants_experience` = 1 on every non-field spell damage outcome, Blizzard's included; 0 on the field outcome sets 41-46.

### Server (login/world)

**Added (HB-0879)**
- World server flag `--accept-changed-migration <id>` (repeatable, DEV only). A missing id, or one that starts with `--`, is a fatal usage error.

**Added (HB-0875)**
- Drop catalogue (`drop_lists.{h,cpp}`, loaded with content and on a content reload, lists also by name) and `roll_creature_drops` (`world_runtime_drops.cpp`). Each pass rolls primary, secondary and gold. Entries roll rarest first, each against its own chance; ties go to the higher `items.value`, then id; 1.0 entries form one pool rolled last. Drops are placed on the 1999 clockwise spiral (`ITEMSPREAD_FIEXD_COORD`); the cursor advances only when something lands, tiles are tested with `is_passable`, and loot is open. A stack above `max_stack` lands as full stacks plus the remainder.
- Only a kill that resolves to a player drops (`source.player`, else `find_session(source.id)`); summon, dummy and status-tick kills drop nothing.
- Secondary drops land as one batch 1-2 s after death on the same spiral, with blocked tiles rechecked at landing. The corpse is not reaped until they land. If the killer leaves first, they still land; if the map unloads or the server stops in between, they are lost.
- Config `combat.drops.gold_chance_multiplier`, `item_chance_multiplier`, `spiral_ring_limit` (4), `secondary_delay_min_ms` (1000), `secondary_delay_max_ms` (2000), all live. `bin/server/worldserver.json` regenerated.
- Drops use their own `m_drop_roll`, so they never shift the replay seeds. A grant's copies are capped at the spiral's tile count. A lost drop logs a warning.
- Self-tests: a statistical check of 100,000 seeded rolls per list against each entry's rarest-first effective chance (|z| < 4), gold rate and spread, stack splitting, the 9-pass spiral layout, the delay range, and the corpse held past its linger until the secondary lands.

**Changed**
- Kill statistics (HB-0880): every kill a player makes counts once in `creature_kills` and `kills_by_creature`, including status-tick, splash, field and no-experience spell kills. The count moved from `credit_creature_kill` into the damage funnel's kill block; summoned creatures do not count.
- Spell experience (HB-0881): `spell_outcomes.grants_experience` alone decides whether the caster is credited, splash included. The `takes_full_payload` gate and the function are removed. Field ticks pay nothing because migration 0210 sets their flag to 0. A self-test kills a 1-hp victim with every Blizzard damage outcome, direct and splashed, and checks that each pays.

**Fixed**
- A creature that is already dead ignores further health deltas, and the death path finds the creature again by id before rolling drops, so no reference is read after the hooks.

### Project

**Added**
- `gen_creature_tier_migration.py --gold / --gold-out`: generates the gold ranges (slime 1-4 base, Abaddon 1600 top) and refuses to overwrite an existing migration.
- `dev_servers.py --accept-changed-migration ID` (repeatable): passed to the world server's first start only.
- Plans `.claude/design/plans/creature_drops.md` and `.claude/design/plans/blizzard_impacts.md` (HB-0883, the Blizzard rework spec).
- `environment/5.2-database-contents-and-rebuild.md`: how to accept a changed migration checksum for one DEV boot, and the per-id route, and the CHECK-on-a-new-column rule as of rc.27.
