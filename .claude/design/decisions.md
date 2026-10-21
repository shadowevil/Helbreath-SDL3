# helbreath remake - decisions & design directions

*Index (assessed 2026-10-20, HB-0705): read for one fact, so each entry is path + what it covers + WHEN to read it. A decision's status (SETTLED / BUILT / PLAN / RETIRED) and date live in the target file, not here; update a decision where its detail lives.*

Living ledger of every decision made for the ground-up remake. **This file is the INDEX.** Each
decision lives in its own file under `.claude/design/decisions/`, so looking one up costs that one small
file instead of the whole ledger. Add a line here when a new one lands. Read the entry you need, never all of them.

## foundations and project-wide rules

- **mission** - the ground-up mandate: the 1999 source is a correctness oracle, never a base to modify. Read before proposing to reuse or modify original code. -> [`decisions/foundations.md`](decisions/foundations.md)
- **repository layout** - per-directory purpose table (`src/`, `stage/`, `bin/`, `build/`, `external/`, `working/reference/`, `working/`) and the root-hygiene rule. Read before adding a top-level file or directory. -> [`decisions/foundations.md`](decisions/foundations.md)
- **toolchain & stack** - C++20, MSBuild/.slnx on VS2026 v145 x64, SDL3, miniaudio, nlohmann/json, stb_image, our TCP wrapper, MySQL 8.4 + Schemata (SQLite removed). Read before adding a dependency or changing the build stack. -> [`decisions/foundations.md`](decisions/foundations.md)
- **hard rules** - the eight numbered project rules (no magic numbers, shared logic in `shared/`, localization splits by ORIGIN, lowercase names, runtime asset paths, opt-in dependencies, `hb::log`, coding standards). Read when a rule's origin or exact wording is in question. -> [`decisions/hard-rules.md`](decisions/hard-rules.md)
- **documentation structure** - docs are an index plus a sidecar directory; size only prompts a review. Read before adding or restructuring a doc (how to comply: `.claude/docs/documentation_standards.md`). -> [`decisions/documentation-structure.md`](decisions/documentation-structure.md)
- **scope: fork features and modernized systems** + **fidelity strategy** - what is cut as fork addition, what is replaced with a modern system, where bug-for-bug fidelity applies. Read before porting or cutting a 1999 feature. -> [`decisions/scope-and-fidelity.md`](decisions/scope-and-fidelity.md)

## client architecture and rendering

- **client architecture** - application / window / game / renderer layers, fixed-timestep loop, screen-fade rule, the main.cpp rule. Read before changing the main loop or layering. -> [`decisions/client-architecture.md`](decisions/client-architecture.md)
- **rendering & engine direction** - 640x480 origin view, loop and interpolation policy, tile-atlas map drawing, HUD/shadow clipping, the 1999 transparency and blend semantics. Read before changing how the world is drawn. -> [`decisions/rendering.md`](decisions/rendering.md)
- **the renderer contract** - blend vocabulary, light layers, depth stamp, presentation and mouse mapping, backend and vsync findings, compiled-shader tables and build commands. Read before adding a renderer method, blend or light layer, or regenerating a shader blob. -> [`decisions/renderer-contract.md`](decisions/renderer-contract.md)
- **fonts and text** - glyph atlases, pixel-snapped placement, drop shadow and wrap, `font_cache`'s six faces, emoji atlas, shipped faces and licences, measured emoji pin cost. Read before touching fonts, text drawing or the emoji data. -> [`decisions/fonts-and-text.md`](decisions/fonts-and-text.md)
- **front-end screens** - backdrop/glow rules, character creation, the login -> character-select cache handshake, character select. Read before editing any pre-game screen. -> [`decisions/front-end-screens.md`](decisions/front-end-screens.md)
- **in-game screen** - the clock, casting, warp, spell wire, input, Illusion client half, sound, draw list, remote entity record, dev instruments. Read before touching `in_game_screen.*` or any `in_game_screen_*.cpp` topic file. -> [`decisions/in-game-screen.md`](decisions/in-game-screen.md)
- **the dialog base** - why the base window behaves as it does: scale scope, drag floor, chrome, input routing, tooltips, small fixed windows, `content_box` compositing. Read before changing `dialog.cpp` routing, `content_box.*`, a window's scale handling or a confirm/notice window (the registry and drag broker are `ui-window-system.md`). -> [`decisions/dialog-base-and-routing.md`](decisions/dialog-base-and-routing.md)
- **spell book and shop windows** - constraints and incidents behind `spell_book_dialog` and `shop_dialog`, plus the `spell_text` tooltip helpers. Read before editing either window or a tooltip's text. -> [`decisions/spell-book-and-shop-windows.md`](decisions/spell-book-and-shop-windows.md)
- **settings window and catalog** - the in-game Settings window's rules (staged display rows, keep-or-revert, hint pipeline) and the catalog's binding rules. Read before editing `settings_dialog.*` or `settings_catalog.*` (why the catalog exists: `ui-window-system.md`). -> [`decisions/settings-window.md`](decisions/settings-window.md)
- **map windows** - the big map's camera and overlay, screen-density drawing, the corner minimap's corner snap, the engine's level choice. Read before editing `bigmap_dialog.*`, `minimap_dialog.*` or `minimap.*` (the pyramid pak is `decisions/tile-registry/minimap.md`). -> [`decisions/map-windows.md`](decisions/map-windows.md)
- **HUD bar** - geometry, fill easing, number-atlas density, the stance toggle, the status row. Read before editing the HUD bar. -> [`decisions/hud-bar.md`](decisions/hud-bar.md)
- **overhead say bubbles and cast announcements** - the cast line's own slot and clock, plate and tail crispness, single density, stacking. Read before editing `say_bubbles.*` (design record: `plans/completed/chat_system.md`; tuning history: `display-scaling.md`). -> [`decisions/say-bubbles.md`](decisions/say-bubbles.md)
- **chat overlay** - what the log deliberately does not do, input line, emoji picker, sizing, drawing, testing surface, known drift. Read before editing the chat overlay (server side: `chat-mechanics.md`). -> [`decisions/chat-overlay.md`](decisions/chat-overlay.md)
- **display scaling, upscaling, and the graphics settings object** - two-pass composite, sharp-bilinear default, letterbox/stretch policy, crisp TTF, `graphics_settings`, scale sliders, how `client.json` is read and written. Read before changing scaling, presentation or a scale setting. -> [`decisions/display-scaling.md`](decisions/display-scaling.md)
- **camera zoom** - quarter-step zoom-out, world layer compositing, mouse mapping under zoom, the server AOI raise it forced. Read before touching zoom or AOI size. -> [`decisions/camera-zoom.md`](decisions/camera-zoom.md)
- **window-resolution UI** + **in-game window system: registry + drag broker** - UI anchors to the window, menus stay centred 640; the `dialog` base with id->factory registry and drag broker. Read before adding a window or anchoring UI. -> [`decisions/ui-window-system.md`](decisions/ui-window-system.md)
- **object & entity shadows** - the projected-shadow port, contact-hardening modes, which categories cast; also indexes the world light and day cycle, retired placed lights, sky/weather/ambient life, and the debug shadow editor (`shadows/casting.md`). Read before touching shadows, lighting or weather. -> [`decisions/shadows.md`](decisions/shadows.md)
- **the camera transform** - the world<->screen transform and the render-slide clock (follow policy: `decisions/world-objects/movement-and-pathfinding.md`). Read before touching camera math. -> [`decisions/camera.md`](decisions/camera.md)
- **pixel-perfect hit-testing** - `entity_hitmask` / `item_hitmask` alpha masks and the `display_id = 0` sentinel-collision fix. Read before changing picking. -> [`decisions/hit-testing.md`](decisions/hit-testing.md)
- **ambient audio** - day/night ambiance bed and weather-driven layers; the >= 1 s crossfade user rule. Read before touching ambient sound. -> [`decisions/ambient-audio.md`](decisions/ambient-audio.md)

## assets and the data pipeline

- **asset pipeline** - PNG runtime format, three sprite processing classes, colorkey/alpha handling, review gates, known art gaps, NPC portrait authoring. Read before converting or reviewing art. -> [`decisions/asset-pipeline.md`](decisions/asset-pipeline.md)
- **.hba asset archive format + toolkit** - the archive that replaced `.pak`, the hba-lib / hba-workshop split into their own repos, spanning, client VFS, pak-toolchain retirement. Read before changing archive handling. -> [`decisions/hba-archives.md`](decisions/hba-archives.md)
- **prior work** + **verification state** - what earlier remake artifacts and ConvertPAK2 settings are good for, and the 326-pak sweep results. Reference only; read before reusing old artifacts. -> [`decisions/prior-work.md`](decisions/prior-work.md)

## world data: maps, tiles and objects

- **map data & .map format** - the compiled `HBM1` format, object/teleport sidecars going server-side, identity by internal name, retired world-composition trial and `mapedit`. Read before touching the map format or loader. -> [`decisions/map-format.md`](decisions/map-format.md)
- **map tile registry + single tile_id encoding** - stable tile_id registry, runtime tile pak, per-map GPU atlas; also indexes the minimap (pyramid pak + LOD viewer) and map object art, render and streaming. Read before touching tile ids, the tile pak or the minimap. -> [`decisions/tile-registry.md`](decisions/tile-registry.md)
- **game objects in world.db + client/server asset split** - static world objects as world.db rows, the 100% client/server split of `stage/`; also indexes player movement, camera, AOI streaming, pathfinding and teleportation. Read before touching world objects, movement or teleports. -> [`decisions/world-objects.md`](decisions/world-objects.md)
- **enter-game handoff, db roles, and map pipeline** - the single-use login-to-world ticket, the three-database roles, the versioned `.sql` schema convention. Read before changing login handoff or db roles. -> [`decisions/enter-game-handoff.md`](decisions/enter-game-handoff.md)
- **server data architecture** - the three databases and who writes each, schema versioning, no-raw-SQL access layer, password hashing cost, no artificial delays, JSON config. Read before changing persistence (the file's current-state note carries the MySQL change). -> [`decisions/server-data.md`](decisions/server-data.md)

## entities, creatures and combat

- **entity architecture** - shared simulation core, one action enum, appearance as semantic data, optimistic actions, client/server rendering split. Read before changing the entity model. -> [`decisions/entity-architecture.md`](decisions/entity-architecture.md)
- **polymorphic entity kinds + entity art pipeline** - the generic base entity with per-kind action sets and the recipe-to-action-sheet art pipeline. Read before adding an entity kind or its art. -> [`decisions/entity-kinds-and-art.md`](decisions/entity-kinds-and-art.md)
- **creature / npc data + server-side entity systems** - its own index: creature data model, spawning, wander, PvE melee, combat timing and reach, dash and criticals, regen and safe zones, combat UI, factions and retaliation. Read its index, then the one phase you need (canonical plan: [`combat_design.md`](combat_design.md)). -> [`decisions/creatures-and-npcs.md`](decisions/creatures-and-npcs.md)
- **status effect mechanics** - the runtime composition rules behind the status catalogue (gates OR, speed multiply, defense sum, protection, damage output, break/survive/expire). Read before changing how statuses combine (the design decisions are in `plans/spells.md`). -> [`decisions/status-effect-mechanics.md`](decisions/status-effect-mechanics.md)
- **spell resolution mechanics** - gate ordering in `handle_spell_arm` / `handle_spell_release`, line/splash/scatter/strike geometry, the self-tests pinning them. Read before editing spell resolution (companion to `plans/spells.md`). -> [`decisions/spell-resolution-mechanics.md`](decisions/spell-resolution-mechanics.md)
- **ground field mechanics** - `place_field` geometry and per-cell gates, field identity and ownership, tick timing and resolution. Read before editing ground fields (companion to `plans/ground_fields.md`). -> [`decisions/ground-field-mechanics.md`](decisions/ground-field-mechanics.md)
- **chat mechanics** - why moderation-log and wire refusal vocabularies are separate, say vs faction delivery scope, Confuse Language scrambling. Read before editing server chat (design: `plans/completed/chat_system.md`). -> [`decisions/chat-mechanics.md`](decisions/chat-mechanics.md)

## items, inventory and equipment

- **item system direction** - the item system, split by concern; read the one file for your concern:
  - item art: per-item pak design, atlas trimming, source-frame remap, wearer-driven gender views, the 24-sprite convention, icon-only shared-model variants. Read before changing item art. -> [`decisions/item-art-and-atlases.md`](decisions/item-art-and-atlases.md)
  - item data model: definitions in world.db, instances in player.db, boot cache, login load, full-snapshot inventory push. Read before changing item tables or the inventory push. -> [`decisions/item-data-model.md`](decisions/item-data-model.md)
  - inventory interaction: hit-testing, grab-raises-to-front, hold-to-inspect tooltip, drag persistence, chest badge and drag traps. Read before editing the inventory window. -> [`decisions/inventory-interaction.md`](decisions/inventory-interaction.md)
  - Character window and equip path: the dialog-system window, equip/unequip, live HUD portrait. Read before editing the Character window. -> [`decisions/character-window-and-equip.md`](decisions/character-window-and-equip.md)
  - worn equipment: drawn on the in-world character as part of the player visual. Read before changing how worn gear is drawn or streamed. -> [`decisions/worn-equipment.md`](decisions/worn-equipment.md)
- **item systems roadmap** - ground-item / localization-audit / effects order of operations, the origin-based localization split, the item-effects system. Read before planning item work. -> [`decisions/item-systems.md`](decisions/item-systems.md)
- **art derivations** - measurements behind baked art and placement values named in code (status icon bake, mailbox pivots, hair and skin tints, UI widget bake density). Read when a code comment cites a baked value. -> [`decisions/art-derivations.md`](decisions/art-derivations.md)
- **server tuning values** - incidents and rulings behind the world server's named constants (movement token bucket, crowd-entry radius, spell aim tolerance). Read before changing one. -> [`decisions/server-tuning.md`](decisions/server-tuning.md)
- **server main loop cadence** - what runs on the 2 ms poll vs the 20 Hz tick and why, stop signal, animation clock, cache-recheck slicing, hitch-report clocks. Read before adding per-tick or per-poll work. -> [`decisions/server-loop-cadence.md`](decisions/server-loop-cadence.md)
- **spell catalog loader** - what the boot validator tolerates, repairs, clamps or drops, damage-type forest gating, spell column notes. Read before editing spell load/validate or adding a column. -> [`decisions/spell-catalog-loader.md`](decisions/spell-catalog-loader.md)
- **the wire protocol** - what `protocol.h` ids, cache rows and codes mean: dead and inter-server ids, stable-code policy, cache-blob widening, spell tooltip bands, refusal codes. Read before changing `protocol.h`, a cache row or a `notice_code`. -> [`decisions/wire-protocol.md`](decisions/wire-protocol.md)
- **the UI palette** - why each `ui_colors.h` ink is its colour (chat channels, scrollbars, pill states, Magic violet, disabled-spell mix, countdown veil). Read before adding or changing an ink. -> [`decisions/ui-palette.md`](decisions/ui-palette.md)
- **status display** - status icon bar layout, countdowns, pie, capacity and tooltip tokens, symbol mapping, body tints. Read before editing the status bar. -> [`decisions/status-display.md`](decisions/status-display.md)
- **the status presentation record** - what a `statuses.json` record is and the loader's report-and-drop policy. Read before authoring or loading a status treatment. -> [`decisions/status-record.md`](decisions/status-record.md)
- **world self-test** - why each spawn / reservation / spell / summon / death self-test check exists. Read when one fails or before changing one. -> [`decisions/world-self-test.md`](decisions/world-self-test.md)
- **world runtime self-tests** - what each pure check in `world_runtime_self_test.cpp` pins, with the incident behind it. Read when one fails or before changing one. -> [`decisions/world-runtime-self-tests.md`](decisions/world-runtime-self-tests.md)
- **the boot reference sweep** - retired (MySQL P5 replaced it with foreign keys and CHECKs); the old cross-file reference pass and its policy table. Read only for history. -> [`decisions/reference-sweep.md`](decisions/reference-sweep.md)

## game systems

- **progression & stat system** - seven primary stats, server-config tunables at world-enter, creation validation, the allocate/push wire, point reconciliation. Read before touching stats or leveling. -> [`decisions/progression-and-stats.md`](decisions/progression-and-stats.md)
- **npc dialogue, slice 1** - server-owned conversation, ids-only wire, text via the content cache, the dialogue bar. Read before editing NPC dialogue. -> [`decisions/npc-dialogue.md`](decisions/npc-dialogue.md)
- **sound system** - miniaudio engine, OGG, four channels plus master, voice budget, the 1999 positional model, everything as data. Read before touching audio. -> [`decisions/sound-system.md`](decisions/sound-system.md)
- **GM tools are self-contained** - a GM command never depends on spells, items or player content; its duplication is deliberate. Read before adding or "cleaning up" a GM command. -> [`decisions/gm-tools.md`](decisions/gm-tools.md)

## tooling and testing

- **agent test harness** - the MCP agent bridge is the only client testing surface, inside `DEF_CLAUDE_TESTING`; what it can drive, the server's self-test entry points. Read before adding testing capability (how to drive it: [`.claude/docs/agent_bridge_playbook.md`](../docs/agent_bridge_playbook.md); the journal / `wait_for` wire contract: [`plans/completed/agent_bridge_streaming.md`](plans/completed/agent_bridge_streaming.md)). -> [`decisions/agent-test-harness.md`](decisions/agent-test-harness.md)
- **agent messaging** - agents reach each other through `SendMessage` (agents to `main`, PM to an agent id, via the PM between agents); the retired mailbox. Read before changing how agents are dispatched or reached mid-task. -> [`decisions/agent-messaging.md`](decisions/agent-messaging.md)
- **verification probes** - why `handoff_probe` takes its login port as an argument and `load_probe`'s worker design. Read before changing either probe. -> [`decisions/verification-probes.md`](decisions/verification-probes.md)

## open questions

- Assets tracking strategy: LFS vs untracked, still not formally decided. (git init is done;
  `stage/` is currently committed as plain git blobs, LFS installed but unused; heavy `working/reference/`
  items - `png_sprites.7z`, `sprites_final/` - remain gitignored pending this decision.)
- `stage/` starting state: in practice converted-only (no raw `.bmp`/`.amd` present; only compiled
  paks, maps, and authored data) - confirm and record this as the decision.
- Tests project (yes/no/when).
- Wyvern's 64 missing frames: recover from original or accept.
- Diagnose the 4 invalid-signature paks (`MHelm3`, `NWHelm2`, `NWHelm4`, `WFireBow`, in
  `working/reference/original/Helbreath/SPRITES/`, flagged in `decisions/prior-work.md`).

Resolved (was an open question): PNG decoder = stb_image (vendored at `external/stb`; used by client,
assetc, mapedit; SDL3_image not used).

## live plans (not decisions yet)

Agreed work in flight lives in `.claude/design/plans/`, one file per effort; status is in each file:

- [`plans/partial/cache-system.md`](plans/partial/cache-system.md) - the client content cache. Read before touching the cache.
- [`plans/partial/lighting-rework.md`](plans/partial/lighting-rework.md) - the lighting field rework: current state, open work, measured performance. Read before touching lighting.
- [`plans/partial/lighting-rework-design.md`](plans/partial/lighting-rework-design.md) - that rework's design record, sects. 1 through 10b (where a citation to a numbered lighting section resolves).
- [`effects.md`](effects.md) - the effect and spell authoring index. Read before authoring an effect or spell.
- [`plans/mysql_transition.md`](plans/mysql_transition.md) - moving world/player/gamedata to three MySQL 8.4 schemas, real cross-schema foreign keys; sect. 11 is what the built layer does and why. Read before touching `src/shared/db/`, a model's references, a data migration or a verify script's database setup.
- [`plans/cleanup_backlog.md`](plans/cleanup_backlog.md) - the 2026-09-08 whole-project review's deliberately-not-acted findings (every open one is a ticket, HB-0100..HB-0150); the file is the history and reasoning. Read sect. 1 before any `world.db` rebuild (four Blizzard values exist only on live rows, in no migration), and for why verification scripts can PASS having proved nothing.
