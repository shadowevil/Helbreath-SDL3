# plans (index)

*One line per plan: path, status (date, ticket) and WHEN to read. The folder states how far the work got
(`.claude/docs/documentation_standards.md` sect. 7); sort by the code, never by a status line inside a file.
Index created 2026-10-29 (HB-0773). The decisions ledger is `.claude/design/decisions.md`.*

## completed/ (the work shipped; the file is the record of how it was built)

- `plans/completed/agent_bridge_streaming.md` - journal, `wait_for`, MCP notifications; still the live wire contract for the bridge (2026-09-05). Read before changing the bridge's streaming surface.
- `plans/completed/bows_and_arrows.md` - ranged weapons, HB-0375..0378, hand-tested 2026-10-06. Read before touching bows, arrows or the safe-mode / Ctrl gate.
- `plans/completed/chat_system.md` - faction log, say bubbles, emoji, moderation (commit 2427f2f). Read before changing chat rules.
- `plans/completed/creature_scripting.md` (+ `creature_scripting/hook_catalogue.md`, `script_examples.md`) - per-creature scripts and shared behaviours, HB-0395 phase 1. Read before adding a hook or a script.
- `plans/completed/database_reliance_survey.md` - what still lived outside the database; closed as answered, HB-0247. Read before moving a tunable into the database.
- `plans/completed/db_off_tick.md` - world-server DB work off the game loop, P0-P5 built 2026-09-29. Read before touching `persistence_*`.
- `plans/completed/demo_self_contained.md` - the offline demo, completed 2026-10-16, now its own repo. History only.
- `plans/completed/fishing_profession.md` - the fishing loop (HB-0715, HB-0730). Read before touching fishing.
- `plans/completed/font_overhaul.md` - every text display mapped to the locked lineup, HB-0275 (2026-10-04). Read with `decisions/fonts-and-text.md`.
- `plans/completed/ground_fields.md` - the six persistent ground-field spells (migrations 0093/0094). Mechanics: `decisions/ground-field-mechanics.md`.
- `plans/completed/inventory_limit.md` - inventory slot / weight limit, HB-0282 (2026-10-14).
- `plans/completed/magic-shop.md`, `plans/completed/shop-dialog.md` - the Wizard Tower shop (2026-09-15) and the shop dialog. Landed constraints: `decisions/spell-book-and-shop-windows.md`.
- `plans/completed/mysql_transition.md` (+ `mysql_transition/schemata_requirements.md`, `mysql_transition/schemata_reports/`) - SQLite -> MySQL 8.4, all six phases built (P6 2026-09-30); sect. 11 is what the layer does and why. Read before touching `src/shared/db/`.
- `plans/completed/object_footprints.md` - per-object tile layout, objects block from footprint data, HB-0321. Read before touching object blocking.
- `plans/completed/player_interaction.md`, `plans/completed/player_interaction_client.md` - server and client halves of the 2026-09-04 review (commit ce87667). Landed behaviour: `decisions/creatures-and-npcs.md`.
- `plans/completed/tile_lighting.md` - authored light fixtures and the light painter, HB-0720. Read before touching placed lights.
- `plans/completed/water_and_fish.md` - water shader and ambient fish, HB-0714. Read before touching the water pass.
- `plans/completed/worldserver_config_audit.md` - `worldserver.json` audit, closed HB-0262. Read before adding a world tunable.

## partial/ (some phases shipped, some open)

- `plans/partial/spells.md` - the spell system plan and its decisions 4.x (catalogue complete at 64 spells; aspect forest 4.63 and presentation still open). The decisions index is at the top of the file. Read before any spell, status or cast change. Evidence beside it: `plans/partial/spell_system.md` (cast pipeline), `plans/partial/spell_effects.md` (outcome vocabulary), `plans/partial/spell_rendering.md` (client draw contract) - built 2026-09-06..08, the plan wins.
- `plans/partial/skills.md` - the 1999 skill system read (sects. 3-5, durable) and the plan; mastery and professions built, the rest open. Read before touching skills, mastery or professions.
- `plans/partial/cache-system.md` - the client content cache, v1 built. Read before touching the cache.
- `plans/partial/lighting-rework.md` - lighting field rework: current state, open work, performance. Design record: `plans/partial/lighting-rework-design.md` (cited by numbered section).
- `plans/partial/cleanup_backlog.md` - 2026-09-08 whole-project review, wave 1 shipped; every open finding is a ticket (HB-0100..HB-0150).

## plans root (designed, not built, or built but its ticket is still in review)

- `plans/combat_stats.md`, `plans/combat_stats_contract.md` - hit ratio, dodge, armour, critical damage, HB-0770: BUILT 2026-10-28, ticket in review. Both move to `completed/` when HB-0770 closes.
- `plans/grass_look_menu.md` - the Debug grass look menu and its shared presets file `dev/grass_look.local.json`, HB-0823: client built 2026-11-01, in review; the painter side and the PM merge script are open. Read before the painter reads or writes that file.
- `plans/snow.md` - seasonal snow following the grass, footprints, trails and painted snow caps, HB-0905: designed 2026-12-08, painter preview first. Read before any snow work.
- `plans/chat_lock.md` - the chat-log padlock; designed 2026-09-05, nothing built. Read before touching the chat overlay's input handling.
- `plans/network-dual-connection.md` - world traffic on two connections; QUEUED, no code. Read before changing how server and client exchange messages.
- `plans/shapes_and_icons.md` - Material icon / shape plan; designed 2026-09-04, not built (kit pieces landed: `decisions/ui-palette.md`). Evidence: `plans/icon_audit.md` (a review, not a plan).
- `plans/next_patch.md` - retired pointer to the ticket system; kept because its path is cited.

## not plans

- `bugs/README.md` - the 2026-09 bug log (superseded by tickets; each file carries its status line).
