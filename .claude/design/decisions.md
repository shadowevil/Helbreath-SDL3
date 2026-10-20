# helbreath remake - decisions & design directions

Living ledger of every decision made for the ground-up remake. **This file is the INDEX.** Each
decision lives in its own file under `.claude/design/decisions/`, so looking one up costs that one small
file instead of the whole ledger. Update a decision where its detail lives, and add a line here
when a new one lands. Dates live on each decision, not on this file.

Status words: **SETTLED** = decided, not necessarily coded. **BUILT** = in the game today.
**PLAN** = agreed, not built. **RETIRED** = superseded, kept for the record.

## foundations and project-wide rules

- **mission** - SETTLED - the ground-up mandate: the 1999 source is a correctness oracle and an
  analysis target, never a base to modify. -> [`decisions/foundations.md`](decisions/foundations.md)
- **repository layout** - SETTLED - the per-directory purpose table (`src/`, `stage/`, `bin/`,
  `build/`, `external/`, `working/reference/`, `working/`) and the root-hygiene rule.
  -> [`decisions/foundations.md`](decisions/foundations.md)
- **toolchain & stack** - SETTLED - C++20, MSBuild/.slnx on VS2026 v145 x64, SDL3, miniaudio,
  nlohmann/json, vendored sqlite, stb_image, and our own TCP wrapper. (Since 2026-09-30 the database stack is the
  vendored MySQL 8.4 client plus our Schemata library - SQLite was removed in MySQL plan P6; `external/readme.md`.)
  -> [`decisions/foundations.md`](decisions/foundations.md)
- **hard rules** - SETTLED - the eight numbered project rules: no magic numbers, shared logic in
  `shared/`, **localization splits by ORIGIN** (client UI strings vs server-authored content, and
  the unified world.db `localization` table), lowercase names, runtime-resolved asset paths, opt-in
  dependencies, all output through `hb::log`, and the coding standards.
  -> [`decisions/hard-rules.md`](decisions/hard-rules.md)
- **documentation structure** - SETTLED 2026-09-03, user-directed - docs are an index file plus a
  sidecar directory (`topic.md` + `topic/`); the size threshold only prompts a review and the
  judgment is written into each file; binding rules stay in `CLAUDE.md` in full. How to comply:
  `.claude/docs/documentation_standards.md`.
  -> [`decisions/documentation-structure.md`](decisions/documentation-structure.md)
- **scope: fork features and modernized systems** + **fidelity strategy** - SETTLED - what is cut
  as fork addition, what is replaced with a modern system, and where bug-for-bug fidelity does and
  does not apply (core game logic yes; wire protocol is our own design).
  -> [`decisions/scope-and-fidelity.md`](decisions/scope-and-fidelity.md)

## client architecture and rendering

- **client architecture** - SETTLED 2026-06-10 - the application / window / game / renderer layers,
  the fixed-timestep loop, the screen-fade rule and the main.cpp rule.
  -> [`decisions/client-architecture.md`](decisions/client-architecture.md)
- **rendering & engine direction** - SETTLED - true 640x480 origin-(0,0) view, main-loop and
  interpolation policy, tile-atlas map drawing, HUD/shadow clipping, plus the original engine's
  transparency and blend semantics extracted from the 1999 source.
  -> [`decisions/rendering.md`](decisions/rendering.md)
- **the renderer contract** - BUILT - the blend vocabulary, the light layers and why they are shaped so,
  the depth stamp and its failure handling, presentation and mouse mapping, backend choice and the vsync
  present-mode finding, the compiled-shader tables and their build commands; read before adding a renderer
  method, blend or light layer, or before regenerating a shader blob.
  -> [`decisions/renderer-contract.md`](decisions/renderer-contract.md)
- **fonts and text** - BUILT - glyph atlases, pixel-snapped placement, drop shadow and wrap; `font_cache`'s
  six faces (pinned vs lazy, size keys), the emoji atlas, the text box, the shipped faces and licences
  (Tahoma replaced), the emoji data set's bake rules and the measured emoji pin cost. -> [`decisions/fonts-and-text.md`](decisions/fonts-and-text.md)
- **front-end screens** - BUILT - shared backdrop/glow rules, character creation rules, the login ->
  character-select cache handshake (login never stalls on the cache), and character select.
  -> [`decisions/front-end-screens.md`](decisions/front-end-screens.md)
- **in-game screen** - BUILT - the clock, casting, warp, the spell wire, input, the Illusion client half,
  sound, the draw list and remote entity record, and the dev instruments; read before touching
  `in_game_screen.*` (since split into the core `in_game_screen.cpp` plus 20 `in_game_screen_*.cpp` topic files). -> [`decisions/in-game-screen.md`](decisions/in-game-screen.md)
- **the dialog base** - BUILT - why the base window behaves as it does: the scale scope and its two coordinate spaces,
  the drag floor and drop ownership, chrome (the stretching title plate), input routing (wheel, release, raise,
  occluded hover), tooltips (their face density, clamp and whole-box enlargement) and the widget report, how the small
  fixed windows seat, fit and pick a tier (modal or normal), and why the kit's `content_box` compositing is shaped as it
  is (underlapped tiling, the inset label plate, the ornate header's band); read before changing `dialog.cpp` routing,
  `content_box.*`, a window's scale handling or a confirm/notice window. The registry and drag broker themselves are
  `ui-window-system.md`.
  -> [`decisions/dialog-base-and-routing.md`](decisions/dialog-base-and-routing.md)
- **spell book and shop windows** - BUILT - the constraints and incidents behind `spell_book_dialog` and
  `shop_dialog` that the spells and shop plans do not record, plus the `spell_text` tooltip helpers (durations, the
  emphasised woven values, the word wrap); read before editing either window or a tooltip's text.
  -> [`decisions/spell-book-and-shop-windows.md`](decisions/spell-book-and-shop-windows.md)
- **settings window and catalog** - BUILT - the IN-GAME Settings window's own rules (five staged display rows and the
  keep-or-revert confirm, the Refresh Rate revert bug HB-0187, externally flipped rows mirrored in, the hint pipeline,
  the footer-only widget report) and the catalog's binding rules (captureless lambdas, scales stored as values, "don't
  warn me" rows stored inverse, Debug last); read before editing `settings_dialog.*` or `settings_catalog.*`. Why the
  catalog exists and the front-end screen are `ui-window-system.md`.
  -> [`decisions/settings-window.md`](decisions/settings-window.md)
- **map windows** - BUILT - the big map's camera and non-blocking overlay, why it draws at screen density, the feather
  seam, the corner minimap dialog's live-metrics corner snap, and the engine's level choice and `draw_view`; read before
  editing `bigmap_dialog.*`, `minimap_dialog.*` or `minimap.*`. The pyramid pak is `decisions/tile-registry/minimap.md`.
  -> [`decisions/map-windows.md`](decisions/map-windows.md)
- **HUD bar** - BUILT - geometry, fill easing, number-atlas density, the stance toggle and the status row.
  -> [`decisions/hud-bar.md`](decisions/hud-bar.md)
- **overhead say bubbles and cast announcements** - BUILT - the cast line's own slot and clock beside the speech queue,
  the plate and tail crispness rules, the single density the block resolves at, and the stacking when both are up; read
  before editing `say_bubbles.*`. The design record is `plans/completed/chat_system.md`; the constants' tuning history is
  `display-scaling.md`. -> [`decisions/say-bubbles.md`](decisions/say-bubbles.md)
- **chat overlay** - BUILT - what the log deliberately does not do, the input line, the emoji picker,
  sizing and scale, drawing, the testing surface and known drift; the server side is `chat-mechanics.md`.
  -> [`decisions/chat-overlay.md`](decisions/chat-overlay.md)
- **display scaling, upscaling, and the graphics settings object** - BUILT 2026-06-15 - two-pass
  composite, sharp-bilinear default, letterbox/stretch policy, crisp TTF, and the persisted
  `graphics_settings` object; plus (2026-09-30) why each user-facing scale slider draws at value x a reference factor and
  how `client.json` is read and written. -> [`decisions/display-scaling.md`](decisions/display-scaling.md)
- **camera zoom** - BUILT 2026-06-15 - quarter-step zoom-out to 4x area, the world layer
  compositing at its own size, mouse mapping under zoom, and the server AOI raise it forced.
  -> [`decisions/camera-zoom.md`](decisions/camera-zoom.md)
- **window-resolution UI** + **in-game window system: registry + drag broker** - BUILT 2026-06-24 /
  2026-06-29 - the in-game UI anchors to the window while menus stay centred 640; every window
  derives from one `dialog` base with an id->factory registry and a cross-window drag broker.
  -> [`decisions/ui-window-system.md`](decisions/ui-window-system.md)
- **object & entity shadows** - BUILT 2026-06-15 - the projected-shadow port, contact-hardening
  modes, and which registry categories cast. That file also indexes the lighting that grew out of
  it: the world light and ambient day cycle, the RETIRED placed lights, and the sky, weather and
  ambient life (clouds, rain, lightning, tree sway, fireflies).
  (2026-10-20: per-object shadow knobs in `data/object_shadows.json` and the debug-only shadow editor, an allowed
  dev-tool exception, in `shadows/casting.md`.)
  -> [`decisions/shadows.md`](decisions/shadows.md)
- **the camera transform** - BUILT 2026-06-14 - the world<->screen transform (origin, subpixel,
  anchor) and the render-slide clock; the follow POLICY stays in
  `decisions/world-objects/movement-and-pathfinding.md`. -> [`decisions/camera.md`](decisions/camera.md)
- **pixel-perfect hit-testing** - BUILT - the CPU-side alpha masks `entity_hitmask` / `item_hitmask`
  build from the renderer's own archives, and the player `display_id = 0` sentinel-collision fix.
  -> [`decisions/hit-testing.md`](decisions/hit-testing.md)
- **ambient audio** - BUILT - the day/night ambiance bed and the weather-driven rain, storm and
  thunder layers; the >= 1 s crossfade is a user rule.
  -> [`decisions/ambient-audio.md`](decisions/ambient-audio.md)

## assets and the data pipeline

- **asset pipeline** - SETTLED (pak era) - PNG runtime format, the three sprite processing classes,
  colorkey/alpha handling, confidence and review gates, known art gaps, and the NPC portrait
  composite authoring (un-matte, crop-from-alpha-bbox).
  -> [`decisions/asset-pipeline.md`](decisions/asset-pipeline.md)
- **.hba asset archive format + toolkit** - BUILT 2026-07-08 - the path-addressed archive that
  replaced `.pak`, the decoupling of hba-lib/hba-workshop into their own repos, spanning, the
  client VFS, and the follow-on retirement of the pak toolchain and the root reorganization.
  -> [`decisions/hba-archives.md`](decisions/hba-archives.md)
- **prior work** + **verification state** - REFERENCE ONLY - what the earlier remake artifacts and
  ConvertPAK2 settings are good for, and the 326-pak sweep results (the 4 invalid-signature
  anomalies). -> [`decisions/prior-work.md`](decisions/prior-work.md)

## world data: maps, tiles and objects

- **map data & .map format** - SETTLED 2026-06-13 - the compiled `HBM1` format (planar deflate
  sections, tiles + attributes only), the object/teleport sidecars going server-side, identity by
  in-file internal name, and the retirement of the world-composition trial and `mapedit`.
  -> [`decisions/map-format.md`](decisions/map-format.md)
- **map tile registry + single tile_id encoding** - BUILT 2026-06-13 - the stable tile_id registry
  that decouples maps from the 1999 sprite load order, the runtime tile pak, and the per-map GPU
  atlas. That file also indexes two topics written into it: **the minimap** (the pyramid pak + LOD
  viewer) and **map object art, in-world render and streaming**.
  -> [`decisions/tile-registry.md`](decisions/tile-registry.md)
- **game objects in world.db + client/server asset split** - SETTLED 2026-06-14 - static world
  objects modeled as world.db rows exactly like tiles, and the 100% client/server split of
  `stage/`. That file also indexes two topics written into it: **player movement, the camera, AOI
  streaming and pathfinding**, and **teleportation**.
  -> [`decisions/world-objects.md`](decisions/world-objects.md)
- **enter-game handoff, db roles, and map pipeline** - SETTLED 2026-06-13 - the single-use ticket
  from login to world, the three-database roles, and the versioned `.sql` schema convention.
  -> [`decisions/enter-game-handoff.md`](decisions/enter-game-handoff.md)
- **server data architecture** - SETTLED 2026-06-11 (db roles corrected 2026-06-13) - the three
  databases and who writes each (SQLite files at the time; three MySQL 8.4 schemas since 2026-09-29, which the file's
  current-state note carries), schema versioning from day one, the no-raw-SQL access
  layer, password hashing and its cost, no artificial connection delays, and JSON config.
  -> [`decisions/server-data.md`](decisions/server-data.md)

## entities, creatures and combat

- **entity architecture** - SETTLED 2026-06-12 - the shared simulation core, one action enum
  replacing the original's per-action draw regions, **appearance is semantic data not bit-packed**,
  optimistic actions, and the client/server rendering split.
  -> [`decisions/entity-architecture.md`](decisions/entity-architecture.md)
- **polymorphic entity kinds + entity art pipeline** - SETTLED 2026-06-16 - the generic base entity
  with per-kind action sets, and the per-entity recipe to packed action-sheet art pipeline.
  -> [`decisions/entity-kinds-and-art.md`](decisions/entity-kinds-and-art.md)
- **creature / npc data + server-side entity systems** - PLAN + BUILT - the largest decision area,
  and an index of its own: the creature data model and phased plan, spawning and wander, the
  facing/clustering/animation fixes, the PvE melee core, combat timing and reach, dash and
  criticals, identity/relationship/regen/safe zones, the combat UI and Ctrl gate, and
  factions/retaliation/damage numbers. Read its index and take the one phase you need.
  -> [`decisions/creatures-and-npcs.md`](decisions/creatures-and-npcs.md)
  The canonical combat plan these implement is [`.claude/design/combat_design.md`](combat_design.md).
- **status effect mechanics** - BUILT, filed 2026-09-28 - the runtime composition rules behind the status
  catalogue: gates OR, speed factors multiply with a floor, defense bonuses sum, protection multiplies what
  it lets through, damage-output factors multiply what they deal, and the break/survive/expire rules. The
  design decisions this implements are numbered in `.claude/design/plans/spells.md`; this is the math.
  -> [`decisions/status-effect-mechanics.md`](decisions/status-effect-mechanics.md)
- **spell resolution mechanics** - BUILT, filed 2026-09-28 - the gate ordering inside `handle_spell_arm`/
  `handle_spell_release`, the line/splash/scatter/strike geometry, and the self-tests that pin them. An
  implementation companion to `.claude/design/plans/spells.md`'s numbered decisions, not a duplicate of them.
  -> [`decisions/spell-resolution-mechanics.md`](decisions/spell-resolution-mechanics.md)
- **ground field mechanics** - BUILT - `place_field`'s rect geometry and per-cell gates, a field's identity
  and ownership, tick timing, and how a tick resolves against an occupant; the implementation companion to
  `plans/ground_fields.md`. -> [`decisions/ground-field-mechanics.md`](decisions/ground-field-mechanics.md)
- **chat mechanics** - BUILT - why the moderation-log and wire refusal vocabularies are separate, say vs
  faction delivery scope, and how Confuse Language (#42) scrambles per recipient at delivery; the design
  is `plans/completed/chat_system.md`. -> [`decisions/chat-mechanics.md`](decisions/chat-mechanics.md)

## items, inventory and equipment

- **item system direction** - the item system, split by concern:
  - SETTLED 2026-06-26 - item art: the per-item pak design, atlas trimming, the source-frame
    deletion remap, wearer-driven gender views, the on-character 24-sprite convention, and
    icon-only shared-model variants.
    -> [`decisions/item-art-and-atlases.md`](decisions/item-art-and-atlases.md)
- **art derivations** - BUILT - the measurements behind baked art and placement values the code names
  in one line: the status icon bake (bounds, recipe, cost), the mailbox pivots and their table sizes, the 1999 hair tint
  shifts, the skin and underwear tints, and the UI widget bake density.
  -> [`decisions/art-derivations.md`](decisions/art-derivations.md)
- **server tuning values** - BUILT - the incidents and rulings behind the world server's named tuning
  constants: the movement token bucket, the crowd-entry search radius, the spell aim tolerance.
  -> [`decisions/server-tuning.md`](decisions/server-tuning.md)
- **server main loop cadence** - BUILT - what runs on the 2 ms poll vs the 20 Hz tick and why, the player
  stop signal, the animation clock, cache-recheck slicing and the hitch-report clocks; read before adding
  per-tick or per-poll work. -> [`decisions/server-loop-cadence.md`](decisions/server-loop-cadence.md)
- **spell catalog loader** - BUILT - what the boot validator tolerates, repairs, clamps or drops, the
  damage-type forest gating, and spell column notes; read before editing the spell load/validate path or
  adding a column. -> [`decisions/spell-catalog-loader.md`](decisions/spell-catalog-loader.md)
- **the wire protocol** - BUILT 2026-09-30 - what `protocol.h`'s ids, cache rows and codes mean: dead and
  inter-server ids, stable-code policy, the cache-blob widening rule, the spell tooltip bands, the status illusion
  flags, the cast refusal codes; read before changing `protocol.h`, a cache row or a `notice_code`.
  -> [`decisions/wire-protocol.md`](decisions/wire-protocol.md)
- **the UI palette** - BUILT - why each `ui_colors.h` ink is its colour: chat channels and faction red,
  the scrollbars and the pill's states, the measured violet for Magic, the disabled-spell mix, the countdown veil.
  -> [`decisions/ui-palette.md`](decisions/ui-palette.md)
- **status display** - BUILT - the status icon bar's layout, deadline countdowns, pie, capacity and tooltip tokens, why
  each status maps to its symbol, and the body tints' 1999 mechanisms and our magnitudes.
  -> [`decisions/status-display.md`](decisions/status-display.md)
- **the status presentation record** - BUILT 2026-09-30 - what a `statuses.json` record is (draw model, layer, priority,
  aura sheet and tint, light, ripple) and the loader's policy (report-and-drop never clamp, required keys, what counts
  as an empty record); read before authoring or loading a status treatment.
  -> [`decisions/status-record.md`](decisions/status-record.md)
- **world self-test** - BUILT - why each spawn/reservation/spell/summon/death self-test check exists: the incident or
  user report behind it.
  -> [`decisions/world-self-test.md`](decisions/world-self-test.md)
- **world runtime self-tests** - BUILT - what each pure check in `world_runtime_self_test.cpp` pins and the
  incident or user quote behind it; read when a self-test fails or before changing one.
  -> [`decisions/world-runtime-self-tests.md`](decisions/world-runtime-self-tests.md)
- **the boot reference sweep** - RETIRED 2026-09-29 (MySQL P5; real foreign keys and CHECKs replace it) - the one pass per boot that checks references crossing the three SQLite files,
  and the single-file rules a column type cannot state; its policy table.
  -> [`decisions/reference-sweep.md`](decisions/reference-sweep.md)
  - BUILT 2026-06-28 - the data model (definitions in world.db, instances in player.db, cross-db
    `item_id`) plus boot cache, login load and the full-snapshot inventory push.
    -> [`decisions/item-data-model.md`](decisions/item-data-model.md)
  - BUILT 2026-06-28 - inventory interaction: pixel-perfect hit-testing, grab-raises-to-front,
    hold-to-inspect tooltip, and free drag persisted only on release; plus (2026-09-30) the chest window's
    stack-count badge and drag lifecycle traps.
    -> [`decisions/inventory-interaction.md`](decisions/inventory-interaction.md)
  - BUILT 2026-06-28 - the Character window as a dialog-system window, the equip/unequip path, and
    the live HUD portrait with circle clipping.
    -> [`decisions/character-window-and-equip.md`](decisions/character-window-and-equip.md)
  - BUILT 2026-06-29 - worn equipment drawn on the in-world character, streamed as part of the
    player visual (never a separate item protocol).
    -> [`decisions/worn-equipment.md`](decisions/worn-equipment.md)
- **item systems roadmap** - PLAN 2026-06-30 - the ground-item / localization-audit / effects order
  of operations, the origin-based localization split, and the landed item-effects system.
  -> [`decisions/item-systems.md`](decisions/item-systems.md)

## game systems

- **progression & stat system** - BUILT 2026-07-01 - seven primary stats replacing the 1999 six,
  server-config tunables streamed at world-enter, rule-based creation validation, the allocate/push
  wire, and point reconciliation.
  -> [`decisions/progression-and-stats.md`](decisions/progression-and-stats.md)
- **npc dialogue, slice 1** - BUILT 2026-07-05 - the server-owned conversation, ids-only on the
  wire, all display text delivered through the content cache, and the client dialogue bar (2026-09-30: which
  offerings show, the contain-fit face, the bar's widget report).
  -> [`decisions/npc-dialogue.md`](decisions/npc-dialogue.md)
- **sound system** - BUILT 2026-07-07 - miniaudio engine, OGG as the one format, four channels plus
  master, the voice budget and per-sound cap, the ported 1999 positional model, and everything as
  data. -> [`decisions/sound-system.md`](decisions/sound-system.md)
- **GM tools are self-contained** - SETTLED 2026-10-19, user rule - a GM command never depends on spells, items
  or other player content, so its duplication of a player feature is deliberate and must not be merged back;
  GM click-teleport (HB-0678) is the first case. -> [`decisions/gm-tools.md`](decisions/gm-tools.md)

## tooling and testing

- **agent test harness** - BUILT (user rule 2026-07-10) - the MCP agent bridge is the ONLY client
  testing surface, wrapped in `DEF_CLAUDE_TESTING`; what it can drive, and the server's separate
  self-test entry points. -> [`decisions/agent-test-harness.md`](decisions/agent-test-harness.md)
  How to drive it: [`.claude/docs/agent_bridge_playbook.md`](../docs/agent_bridge_playbook.md).
  The journal / `wait_for` / notifications layer on top of it COMPLETED 2026-09-05 and its plan stays
  the live wire contract the client, the MCP server and the log sink must all match:
  [`plans/completed/agent_bridge_streaming.md`](plans/completed/agent_bridge_streaming.md).
- **agent messaging** - BUILT 2026-09-11 - the PM and the specialist agents reach each other with
  `SendMessage` (agents to `main`, the PM to an agent id, agent to agent through the PM), and the PM checks
  `ListAgents` before dispatching a role; the pull-based mailbox it replaced is RETIRED. Read before
  changing how agents are dispatched or reached mid-task.
  -> [`decisions/agent-messaging.md`](decisions/agent-messaging.md)
- **verification probes** - BUILT - why `handoff_probe` takes its login port as an argument and
  `load_probe`'s worker/shared-state/drain design; read before changing either probe.
  -> [`decisions/verification-probes.md`](decisions/verification-probes.md)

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

Agreed work in flight lives in `.claude/design/plans/`, one file per effort:
[`cache-system.md`](plans/partial/cache-system.md) (the client content cache),
[`lighting-rework.md`](plans/partial/lighting-rework.md) (the lighting field rework: current state, what is
still open, the measured performance figures) and
[`lighting-rework-design.md`](plans/partial/lighting-rework-design.md) (that rework's design record and
rationale, sections 1 through 10b - where a citation to a numbered lighting section resolves).
Effect and spell authoring has its own index: [`.claude/design/effects.md`](effects.md).

**[`mysql_transition.md`](plans/mysql_transition.md)** - BUILT 2026-09-29/30 (all six phases, P1-P6; SQLite
discarded in P6) - moving
world/player/gamedata from SQLite files to three MySQL 8.4 schemas on one connection, with real
cross-schema foreign keys that retire the boot reference sweep and the two-transaction delete. Read
before touching `src/shared/db/`, a model's references, a data migration or a verify script's database
setup. Its sect. 11 is what the built layer does and why.

**The open backlog from the 2026-09-08 whole-project review is
[`plans/cleanup_backlog.md`](plans/cleanup_backlog.md)** - the findings that were deliberately NOT acted
on because they change behaviour, cost a migration, or need a design call. Since 2026-09-29 every finding still open
there is a ticket (HB-0100..HB-0150); the file is the history and the reasoning. Read section 1 before any
`world.db` rebuild: four Blizzard values are tuned on the live rows only and exist in no migration. It
also records why our verification scripts can report PASS having proved nothing, and the rule that kept
the pass from deleting the project's deliberately-unimplemented vocabulary.
