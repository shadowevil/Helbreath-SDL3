# helbreath remake â€” decisions & design directions

Living ledger of every decision made for the ground-up remake. Updated as decisions land.
Last updated: 2026-07-08.

A few large sections have been split into focused reference files under `design/decisions/` to keep
this ledger scannable; each leaves a one-paragraph summary here with a pointer. Update the decision
where its detail lives.

## mission

Modernize the 1999 Helbreath MMORPG (`reference/original/` â€” untouched reference; two god files:
`reference/original/Client/Game.cpp` ~44k lines, `reference/original/HGServer/Game.cpp` ~58k lines) into a new
cross-platform C++20 codebase. **From the ground up**: prior remake artifacts are reference
material only (see *prior work* below). Analysis first: no real system code before the
original is documented in `reference/analysis/`.

## repository layout

Repo root = `$(SolutionDir)`, contains `helbreath.slnx`.

| path | purpose |
|---|---|
| `src/` | **all our MSBuild projects**: `shared/` (static lib: net, game, util, db), `client/`, `server/`, `loginserver/` (deliberately separate), `tools/` (`handoff_probe`, `scripts`), `props/common.props` (shared MSBuild settings) |
| `design/` | living design docs: `decisions.md` (this file), `decisions/` deep-dives, `plans/`, `combat_design.md` |
| `claude_docs/` | stable working rules: `coding_standards.md`, `changelog_format.md`, `team_workflow.md` (the PM + sql/server/client agent split), `versioning/` |
| `external/` | third-party libs (opt-in via per-lib `external/<lib>/<lib>.props` import) + `external/hba/` = the `.hba` archive library as a VENDORED prebuilt (headers + `hba.lib`/`zstd.lib`), NOT built here |
| `stage/` | source assets, split for 100% client/server separation: `client/data/*.hba` (the archive set), `server/db/` (migrations), `shared/maps/` (`.map` tiles - each side deploys its own copy). Pipeline/analysis intermediates live under `reference/analysis/`, never here |
| `bin/` | self-contained runtime (`bin/client`, `bin/server`): each build deploys assets here and pulls the built exe + dlls out of `build/`; configs/logs persist across rebuilds |
| `reference/` | read-only reference: `original/` (byte-frozen 1999 source, keeps original casing), `analysis/` (original-game docs), `historical/` (retired tooling/docs - see its `README.md`), plus prior-work art/metadata (`png_sprites.7z`, `sprites_final/`, `item_sprite_metadata.json`, `pak_editor_settings/`) |
| `working/` | scratch / work-in-progress (`working/.claude-working/` is Claude's own scratch, gitignored) |
| `build/` | ALL transient output - bin, obj, tool runs; git-ignored; fully regenerable |

**Root hygiene rule**: build output goes only under `build/`; durable source assets only under
`stage/`; the runtime only under `bin/`; nothing new ever lands at repo root. C++ include root is
`$(SolutionDir)src` - includes look like `"shared/util/version.h"`. `shared` also resolves
`$(SolutionDir)build\generated`, which holds only the per-build generated Build ID header
(`claude_docs/versioning/`).

## toolchain & stack

- **C++20** (`std::format`, `std::string_view`, ranges; no raw pointer arithmetic/legacy idioms).
- **MSBuild / .slnx**, VS 2026 Community, toolset v145, **x64 only**.
- **SDL3** â€” window/render/input (chosen over SFML; past SFML vsync-blocking pain).
- **miniaudio** â€” all original audio is plain WAV, even music.
- **nlohmann/json** â€” settings, game data tables, asset manifests. **Never** network packets.
- **sqlite** â€” vendored amalgamation (`external/sqlite/sqlite3.c`); the persistence layer behind
  `shared/db`, linked into the shared static lib.
- **stb_image** â€” PNG decode (header-only; client + tools). **Dear ImGui** â€” dev-tooling UI
  (e.g. `mapedit`). Both vendored under `external/`.
- Networking: own thin wrapper in `shared/net` over non-blocking TCP. No external net lib.
- Windows-only **for now**, but minimize Windows-proprietary APIs (winsock isolated behind
  `shared/net`; everything else through SDL3/std).

## hard rules

1. **No magic numbers.** Every constant is named and labeled.
2. **Client+server shared logic lives in `shared/`.** Never duplicated.
3. **Localization splits by ORIGIN** (refined 2026-06-30, the client-localization audit) â€” **client-
   authored** UI strings and shared **enum-code labels** (item.type.*, faction.*, ...) live in
   `stage/client/data/lang.json` (one universal file: string-ID map, per-locale variants inline
   `"enUS"`/`"enGB"`/...; `enUS` = default/fallback, only locale for now; baked-in literals only for
   pre-asset-load fatals). **Server-authored content** (item / map / NPC names + descriptions,
   authored in the server DBs) is a **client-cache deliverable** â€” never in lang.json, never
   pre-resolved on the wire. Interim until the cache lands: the wire carries the INTERNAL name and the
   client shows it RAW (no display transform) - a deliberate choice so un-localized server content stays
   visibly obvious (snake_case on screen) instead of being cosmetically hidden. See *item systems
   roadmap* (`decisions/item-systems.md`).
   UNIFIED LOCALIZATION TABLE (LANDED 2026-07-02, migrations 0029 + 0030): the per-system localization tables
   (`item_localization`, `effect_localization`) were folded into ONE world.db `localization` table - a FLAT
   `(key, locale, text)` key->text store (no field column/enum). The key is a dotted, fully-qualified
   `<identifier>.<entity>.<field>`: the IDENTIFIER is the content kind (`item`, `effect`, `archetype`, `map`),
   the ENTITY the row's raw internal name (`dagger`, `heal`, `warrior`, `aresden`), the FIELD which text of it
   (`name`, `description`) - e.g. `item.dagger.name`, `effect.heal.description`, `map.aresden.name`. Internal
   names are snake_case (no dots), so the key parses unambiguously; a new text kind is just a new field token,
   a new content kind a new namespace - neither needs a schema/code change. The grammar + the key builder live
   in `shared/game/localization.h` (the single source of truth: namespace + field tokens + `key()` helper);
   the old `localization_field` enum is gone. Map display names moved OFF the interim lang.json path into this
   table (0030, `map.<name>.name`; names from the Helbreath wiki + descriptive fallbacks). Creatures were the
   last holdout: 0031 renamed `creatures.display_name` -> `internal_name` (snake_case, like `item_name`) and
   seeded `creature.<name>.name` from the Helbreath Nemesis monster list; the server streams the raw internal
   name until the cache localizes it. The old per-system
   tables are DROPPED; `item_service` routes `item.*`/`effect.*` rows to their definitions by entity name.
   Nothing on the wire changed - it still carries only the raw internal names (an item's `item_name`, an
   effect's `effect_name`, an archetype's / map's name), which ARE the join keys - and everything still shows
   RAW today per this rule. REMAINING (the cache system, still deferred): the server delivers this whole table
   to the client ONCE as a bulk cache (not per-message) that the client loads + refreshes reliably; the client
   then builds a key from the raw name it already holds and looks it up, falling back to the raw internal name
   when a key is missing/stale.
4. **All directories and file names lowercase** (Linux/Windows compat). `reference/original/` interior is
   exempt (frozen). Vendored upstream files keep upstream names.
5. **Asset paths resolve from a runtime variable**, default = executing directory + relative
   path. No compile-time absolute roots. Solution-relative pathing in all build files.
6. **Dependencies are opt-in per project** via explicit props import; nothing globally visible.
7. **All runtime output via the shared logger `hb::log`** (`src/shared/util/log.*`) â€”
   deliberately the **first shared client/server component**. Console sink: short timestamp +
   color-coded level; file sink: `<app>.log` with full date+time in the working directory;
   crashes always forced to `runtime_error.log` (entry-point catch + terminate handler).
   `log::initialize("<app>")` opens every `main()`. Full spec: `coding_standards.md` Â§13.
8. **Coding standards: `claude_docs/coding_standards.md`** (summary in `CLAUDE.md`) â€” snake_case for all identifiers (no Hungarian/PascalCase/`k` prefixes), tabs + Allman braces, `m_` members, `hb::shared|client|server|tools::` namespaces, `unique_ptr`-only ownership, exceptions-for-fatal / bool-for-recoverable, `//` comments only. Sole exception: packed wire-protocol structs keep Hungarian field names to mirror the 1999 byte layout. JSON keys we author are snake_case.

## server data architecture (settled 2026-06-11; db roles corrected 2026-06-13)

**Three SQLite databases** (vendored amalgamation in `external/sqlite`, public domain). The roles
below reflect the 2026-06-13 correction that swapped the earlier `world.db`/`gamedata.db`
responsibilities:

| database | owner / writer | contents |
|---|---|---|
| `player.db` | loginserver (accounts), world server (characters + sub-tables) | durable player data: accounts, characters, and per-character/per-account sub-tables (position now; items/skills/stats later). Child tables carry `<parent>_id ... ON DELETE CASCADE`; ACID transactions make character saves atomic (kills dupe/corruption classes by construction) |
| `world.db` | edited rarely (admin/dev); servers read at boot | durable developer-authored static definitions: item store, NPC store, the **map registry** + spawn points, and the map-derived **game objects** (`gameobjects` table, seeded from a pipeline-generated migration derived from the analysis sidecars - see *game objects in world.db + client/server asset split*). Teleport tiles are not yet in `world.db` (the `.maptele.json` layer is unported) |
| `gamedata.db` | world server | live runtime world state: currently spawned NPCs, ground items, current server time â€” a cache/override layer over `world.db` definitions, **regenerated from `world.db` when absent** (safe to delete) |

- WAL mode; one writer per table domain; same-host multi-process access is safe.
- **Schema versioning from day one**: every db carries a stored schema version
  (`PRAGMA user_version`); idempotent migrations run at boot from versioned `.sql` files under
  `stage/server/db/<database>/` (see *enter-game handoff, db roles, and map pipeline* â€” inline C++ DDL
  retired).
- **Access layer (user spec)**: no raw SQL at call sites â€” a structured wrapper
  (`shared/db`) with explicit insert/update/remove/select methods taking field maps and
  condition structures; SQL is constructed internally with bound parameters (DDL lives in
  versioned `.sql` migration files under `stage/server/db/`, not in code).
- **Passwords**: industry-standard one-way hashing â€” PBKDF2-HMAC-SHA256 (high iteration
  count) with per-user salt + server-side pepper (pepper lives in config, separate from
  the db); Argon2id is the sanctioned upgrade path if we ever vendor it. Wire format
  stays 1999-compatible (plaintext in the packet); storage never is.
- **Password verification cost (2026-06-12)**: the hash's slowness must come from its
  iteration count, never from build flavor â€” `password.cpp` compiles optimized in every
  configuration (per-file overrides in `shared.vcxproj`; debug runtime library unchanged),
  and the PBKDF2 loop reuses precomputed HMAC pad states (bit-identical output, gated by
  the startup self-test). Because the protocol re-authenticates statelessly on every
  request, the login server keeps an in-memory verification cache (account id -> cheap
  salted+peppered proof, established only by a successful full verify, constant-time
  compared, erased on password change, never persisted) so only the first login per
  server process pays the full cost.
- **No artificial connection delays (user directive, 2026-06-12)**: connection stages
  advance the moment the real event lands (socket established, response received); the
  shared timing constants (`shared/net/timing.h`) are real timeouts only â€” the request and
  interserver-request timeouts and the world preload-claim window â€” never staged delays.
  Players feel genuine network and server time, nothing staged.
- **Configuration = JSON** (`<app>.json` in each server's working directory): bind
  address, port(s), database paths, limits; `//` comments allowed (nlohmann
  ignore_comments); servers self-provision a default config on first boot.
- Server tick architecture + GM/admin design: discussed soon, not yet decided. Direction
  (user): stay close to the original's cadence but fix its "time-steppy" feel; ~20 TPS
  (Minecraft-like) is the working reference point.

## scope: fork features and modernized systems (user directive, 2026-06-10)

`reference/original/` is community-fork lineage (Snoopy 3.51/3.82 client, modified HGServer 2.24b), not
vanilla 1999 â€” see `reference/analysis/readme.md` provenance note. The remake wants **the logic,
not the bells and whistles**:

- **Cut (fork additions, non-standard)** â€” initial list, grows as refined docs tag more:
  enchanting system, NPC health bars, ground item names, the server-selection screen
  (user-emphasized 2026-06-11; the original auto-skipped it anyway â€” menu Log In goes
  straight to the login screen). Refined analysis docs tag every
  feature as `core-logic` / `fork-addition (cut candidate)` / `replace-with-modern`.
- **Replace with newer/better systems** (original behavior is reference, not contract):
  GM/admin commands, account/character save formats (persistence), and similar
  infrastructure. Their analysis docs capture what *logic* must survive, not byte formats
  to preserve.
- **Bug-for-bug fidelity applies to core game logic** (combat, stats, movement, drops,
  magic, skills) â€” not to cut or replaced systems.
- Analysis docs: originals in `reference/analysis/` stay untouched; verified/refined versions
  land in `reference/analysis/refined/`.

## fidelity strategy

- **Wire protocol: our own modern design** (SUPERSEDES the earlier byte-compatibility
  decision, 2026-06-11 â€” both endpoints are ours, so 1999 wire compat lost its purpose;
  the 1999 source/binaries remain the correctness oracle for *game logic*, never the
  wire). TCP kept; TCP_NODELAY, one coalesced send per tick, framing+version (built).
  Protocol principles (user):
  - **Server authoritative** â€” the client displays and requests; the server decides.
  - Messages are **numeric IDs + fixed, ordered data values**; strings cross the wire
    only where genuinely necessary (account names, emails) as fixed-size fields.
  - **Cache data system**: static content the client needs (items, magic, game colors,
    ...) ships as cache blobs stored client-side and verified by **hash comparison at
    login and at game-server join**; on server-side updates the server **force-pushes
    a cache refresh**. Strings and tables live in the cache, not in gameplay messages.
  - Built **in increments** â€” account creation end-to-end is the first slice.
- **Bug-for-bug fidelity: YES**, with a preserve/fix **quirks ledger** (every deliberate
  deviation gets an entry with rationale).
- Game logic (combat formulas, timing, drop tables...) ports exactly; presentation may improve
  where the change is a strict positive (see *rendering*).

## client architecture (settled 2026-06-10)

Three layers, composed in a minimal entry point:

- **application** (`src/client/application.*`) â€” composition root and sole owner of the
  main loop: window, renderer, event routing, the fixed-timestep accumulator (sim steps at a
  fixed rate, render once per frame with interpolation alpha, catch-up capped to avoid the
  spiral of death). The agent-harness command pump now lives here (the `agent_bridge` poll, once
  per frame after render); the per-frame network pump is intended to as well, but today the network
  connection is still pumped from the in-world screen (to be lifted into the loop).
- **window** (`window.*`, `events.h`) â€” deliberately thin RAII wrapper over SDL3 (SDL *is*
  the platform abstraction; we do not abstract it twice). Translates SDL events into
  `hb::client::event` â€” nothing above this layer ever includes an SDL header. This
  translation seam is where the agent harness injects input and where logical-presentation
  coordinate mapping will land.
- **game** (`game.h` interface; `helbreath_game.*`) â€” the Helbreath class behind a base
  interface (`handle_event` / `update(fixed_dt)` / `render(renderer&, alpha)`); will host
  the screen state machine replacing the original's `DEF_GAMEMODE_*` dispatch. Injected into
  application by reference (composition over inheritance).
- **renderer** (`renderer.h` interface; `sdl_renderer.*`) â€” its own component, not part of
  window. The draw vocabulary grows from the rendering analysis (each original draw op gets
  an interface method); game code never touches SDL.

**Screen fade rule (user, 2026-06-10)**: every screen transition fades quickly in and out
(standard: 0.25s black-overlay fade) unless a screen specifies its own timing â€” the splash
screen (fade in 0.45s, hold 0.7s, fade out 1.1s) is the first specified exception.

**main.cpp rule (user, firm)**: main.cpp is the entry point and nothing more â€” always one of
the smallest files (parse config, compose game + application, run, catch fatal). Entry-point
runtime extras may live there when genuinely required; all logic belongs in the layers.

## rendering & engine direction

- Original client: **800Ã—600Ã—16 display, 640Ã—480 native game view** centered via
  `SCREENX 80` / `SCREENY 60` (GlobalDef.h) â€” offsets baked into scattered coordinate literals.
  **New client: true 640Ã—480 window**, origin (0,0); all ported coordinates normalized
  (offsets stripped). Analysis must catalog view-space vs map-space vs dialog-space coords.
- Upscale-to-any-window (the old SFML render-texture approach): DECIDED 2026-06-15 - a two-pass
  composite (the 640x480 world magnified sharp-bilinear, letterboxed, with crisp native-resolution
  TTF drawn on top) with all tunables in a graphics-settings object; aspect policy resolved to
  letterbox. See *display scaling, upscaling, and the graphics settings object*.
- **Main loop**: fixed-timestep accumulator; non-blocking network reads (currently pumped by the
  in-world screen, to be lifted into the loop); present is the only blocking point. Rendering
  must never starve simulation/networking.
- **Movement interpolation**: logic stays tile-true; rendering interpolates between sim states.
  Animation frame quantization vs smoothing = A/B once visible.
- **Map drawing**: GPU tile atlas, batched draws, visible-region culling (~25Ã—19 tiles).
- HUD geometry: original bottom interface panel top edge = y 547 (800Ã—600 space); shadows clip
  against it (Sprite.cpp hardcodes 799/547). New client clips shadows at the HUD top edge;
  note original allowed ~7px grace below the 480-view bottom â€” ledger item.

### engine transparency/blend semantics (extracted from original source)

- **Colorkey is per-sheet = the sheet's first pixel** (`Sprite.cpp:80`, `m_wColorKey = *wp`).
  Keys vary: black, teal (0,64,64), green (0,255,0), orange (255,132,66)...
- `PutTransSprite25/50/70[_NoColorKey]` = **saturating additive blend**:
  `dst = clamp(dst + src*strength)` (DXC_ddraw.cpp `_CalcMaxValue` method 1, strength
  0.25/0.5/0.7/1.0). Black self-keys under additive math â†’ soft edges for free.
- Also present: true 50/50 mix (`method 2` / `Trans2` tables) and **subtractive** fade
  (`_CalcMinValue`: `dst - src` floored at 0). These will map to SDL3 blend modes
  (ADD + alpha-mod 64/128/179 reproduces 25/50/70 exactly; custom compose for subtract) â€” the
  renderer currently exposes only alpha blend; additive draws are not yet implemented.

## asset pipeline

- **Runtime image format: PNG** (lossless, alpha baked in). PNG decode dependency: stb_image
  (header-only external; finalized and in use across the client and tool loaders).
- Pixel source of truth: `PNG_SPRITES.7z` (1:1 paks with PNG payloads; extracted working copy
  at `build/png_sprites/`). Structure source of truth: original pak frame rects/pivots â€”
  **sprite order, rects, pivots are scaffolding and stay 1:1**; never trimmed or reordered - except
  the item atlases (see *item system direction*), which trim each baked frame to content and may
  drop orphan source frames.
- Processing classes (per sprite, not per pak):
  1. **keyed** (characters/items/UI): bake binary colorkeyâ†’alpha0; RGB preserved under
     transparent pixels; frame tables byte-verified after processing.
  2. **opaque** (tiles): untouched.
  3. **additive effects** (fire/smoke/spells): **no pixel bake** â€” manifest tags
     `"blend": "add"`; runtime ADD blend is exact. (Hand-baked gradient alpha was tried in
     prior work â€” never 1:1, mathematically can't be; runtime ADD chosen. Both variants will
     be generated for A/B in the SDL3 viewer.)
- **Confidence & review**: every processed sheet gets automated checks (border-ring key
  uniformity, every frame keeps â‰¥1 opaque pixel, RGB565-vs-888 key-collision check). Score
  <90% â†’ review queue with before/after composites. Contact sheets generated for everything.
- Classification ground truth = engine call sites (which `Put*` routine draws which pak)
  cross-validated against the human labels in the prior ConvertPAK2 settings (agree â†’ auto;
  disagree â†’ review).
- Known gaps to fill: `GameDialog2` + `PartySprite` (BMP-only, need conversion), `Wyvern`
  (PNG set has 192 of 256 frames), `Scarecrow` (PNG-only, no original), and `Gate`
  (original = 24 sprites with 18 empty slots; PNG set dropped the empty slots â†’ only
  6 sprites, **sprite indices shifted** â€” the asset compiler must rebuild Gate's PNG
  output on the original's 24-slot structure, since sprite indices are scaffolding).
- **Empty-sprite tolerance** (done 2026-06-10): frameCount=0 sprite slots are legitimate
  (found in original `Gate.pak` AND prior-work assets) â€” paktool tolerates them; all loaders
  must. The 5 once-quarantined paks were restored to `reference/original/` (quarantine log:
  `build/pakverify/pakerrors.log`); the 4 invalid-signature paks (`MHelm3`, `NWHelm2`,
  `NWHelm4`, `WFireBow`) remain genuine anomalies awaiting diagnosis, in place.
- **NPC portrait composites (2026-07-04).** The hand-authored NPC renders (`working/NPC Composite
  renders/*.png`) bake to `npc_portraits.pak` via a hand-written recipe
  (`recipes/npc_portraits.json`), one sprite per framing: `<name>_body` (full figure, ~460px
  footprint) and `<name>_face` (head-band crop, ~128px). The recipe consumes clean transparent-RGBA
  composites straight, exactly like `ui_widgets.json`: per-frame `crop` (in source pixels), per-sprite
  `scale` to the footprint, and recipe-level `bake_density: 2` for crispness. **CROP = the figure's
  actual alpha bounding box** (body) or a **head+shoulders band CENTRED on the detected head** (face) -
  NOT an origin-anchored box of roughly the figure's size. A 2026-07-05 fix corrected this: the first
  pass anchored each body crop at (0,0) with about the figure's width/height, which slid the box left,
  padded empty space on the left and SLICED 120-200px off the right of every figure (Gail's book,
  Gandalf's robe, etc.); the faces were mis-centred the same way. Recompute crops from the source alpha
  bbox (`Image.getbbox()` in the un-matte step), never hand-guess them. assetc's `resize_image` is alpha-weighted (premultiplied), so downscaling
  transparent art never bleeds the matte colour into the edges; the fringe problem only exists for
  OPAQUE chroma-key sources (assetc resizes before it keys). **SOURCE PREP (raw GPT render -> clean
  transparent source) happens ONCE, off the recipe, and is NOT something assetc can do.** The raw
  renders (archived in `working/NPC Composite renders/untouchedGPT/`) are opaque RGB on a NOISY
  fuchsia background (~(240,4,232), varies per image) with anti-aliased edges - GPT ignored the
  "no AA" ask. A plain colorkey leaves a pink fringe because the AA edge pixels are half-fuchsia; the
  fix is an UN-MATTE: alpha from `s=(R+B)/2-G` (background ~230, figure <~50 - a clean gap), then
  decontaminate every edge pixel by subtracting the known per-image background `F=(O-(1-a)*bg)/a` so
  no fuchsia survives at any alpha. A hard alpha keeps the source AA-free (assetc re-AAs on
  downscale), a 1px edge bleed + a strip of any pixel with magenta signature `min(R,B)-G > 45`
  (measured: no legit figure colour exceeds it - even Gandalf's violet robe caps ~43) + a 1px trim
  clears the last faint ring. The un-matte lives in a scratchpad script (`unmatte.py`); its OUTPUT -
  the clean transparent PNGs in `working/NPC Composite renders/*.png` - is the authored source of
  truth the recipe bakes (reproducible from the archived raws). This is source authoring (like
  keying in Photoshop), NOT the prior drift of doing the recipe's OWN crop/scale in Python.
  **Do NOT emit a `.manifest.json` sidecar** into the sprites folder (an earlier recipe did; removed
  - no other recipe does). The face is a separate baked sprite (not a runtime crop of the body), per
  "resize on the asset, not in code"; UI insets/medallions may draw-scale-DOWN it to fit a frame.
  The pak is resolution-agnostic (design size is not stored), so the consumer's `load_pak` must pass
  `render_density` = the recipe's `bake_density` (here 2.0) to recover each frame's footprint. Consumer:
  the in-game `npc_dialogue_bar` (reference/historical/design/plans/npc-dialogue.md) draws the NPC's `_face` HEADSHOT CONTAIN-fit
  (the whole sprite fits inside its medallion, centred - never cover-cropped) in a content-box bar sized to
  its text. (The dev `npc_dialog_test_screen` that first trialled three treatments - cinematic full-figure
  / popup / bar - over the UI kit was RETIRED 2026-07-06 once the BAR shipped, along with the other
  standalone dev preview screens; the `_body` full-figure sprite it used is now unused at runtime but stays
  baked for a later full-figure treatment.)

## item system direction

Prior remake's design (reference only) proved out: per-item paks with genders merged
(sprites 0â€“11 male / 12â€“23 female), semantic names, an atlas for equip/ground/pack views,
and a preloaded metadata file binding via display id. The remake improves on it:
- one unified entry schema (optional `on_body` section; one name for the inventory index â€”
  prior version had `pack_frame_index` vs `inventory_frame_index` inconsistency);
- stable **symbolic ids** (`"full_helm"`), numeric ids assigned at compile time;
- atlas **generated** by the asset compiler (tight packing, bleed padding, computed rects);
- **provenance**: every output frame records source original pak/sprite/frame for oracle diffs.
- **Item atlas trimming** (2026-06-26): item icons are hard-edged 1999 pixel art drawn at native
  size (NEAREST), so `item_atlases.pak` (ground/pack/equip) breaks from the general recipe -
  `trim_to_content` crops each baked frame to its content (the removed top-left padding rolls into
  the pivot so `dest = anchor + pivot` is unchanged; a fully transparent frame collapses to 1x1,
  indices never renumbered); colorkey is **fuzzy (tolerance 10)** to strip the near-black background
  while the hard edges survive (tighter leaves a halo, wider eats real edge pixels); and the
  edge-extrude is **disabled** (`extrude_radius = 0` when trimmed) since NEAREST never samples the
  gutter and an extrude would only smear the edge past the frame rect. This is the one place baked
  frames intentionally diverge from the 1:1 source rects.
- **Source frame deletion remap** (2026-06-26): orphan source frames no item references may be
  deleted from `item-ground`/`item-pack` (e.g. sprite 15 frames 16-20, dead ring/gem art). The 1999
  item table uses ABSOLUTE frame numbers, so deletions slide every later frame down -
  `generate_item_recipes.ps1` and `verify_item_atlases.ps1` remap through a shared
  `$deletedSourceFrames` map and the pinned indices in `items_overrides.json` shift to match; every
  item's art was verified byte-identical at its new index afterward.
- **Gender views are wearer-driven; icons are neutral** (2026-06-26): a display_id is the same for an
  item whoever looks at it; the per-sex views exist only because on-body art differs by body shape. The
  CLIENT picks a view by context - worn art (world model + paper-doll) uses the WEARER's gender
  (`appearance.sex`), so a female looks female to every observer; ground/inventory icons are
  gender-neutral (the two views share them); a gender-locked piece (one view null) uses its single view
  for both its icon and its worn art. The viewer's gender is never used. This selection is client logic,
  not data - items.json just carries the two views.
- **On-character model frames are a client convention, not data** (2026-06-26): each item's animated
  model is a per-item pak laid out as 24 action sprites - 0-11 male, 12-23 female - with direction-major
  frames inside each action; the client draws `sprite = action + (female ? 12 : 0)`. That per-gender
  range is uniform across every model pak, so it stays a client constant (the `+12`); items.json holds
  only the `model` pak name, deliberately NOT a per-gender model frame begin/end. The original `appr`
  appearance value (which selected variant/gender ranges in shared 1999 paks) is absorbed into the
  per-item-pak design and survives only in reference/analysis/item_art_map.json.
- **Shared-model variants are icon-only** (2026-06-26): 7 models back more than one display (greatsword
  -> 4 displays, esterk, shortbow, longbow, towershield, battleaxe, giantsword); they render IDENTICAL
  on-character art (same pak + convention) and differ only by their inventory/ground icon. Distinct held
  art is not expressed and not wanted; a variant that ever needed it would get its own pak.
- **Item data model: definitions in world.db, instances in player.db** (2026-06-28): the gameplay item
  system is three tables plus shared enums. `world.db items` holds the base DEFINITION (item_name,
  display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack; gameplay
  stats deferred), with localized text split into a tall `item_localization` (one row per item/field/locale;
  field 0 name, 1 description) so locales grow without widening the table. `player.db player_items` holds
  each owned INSTANCE (guid PK, account_id + nullable character_id where NULL = account-wide storage,
  item_id, quantity, location, pos_x/y/z, UTC-ms timestamps), cascading with the character. The enum CODES
  the int columns store live in `shared/game/item.h` (equip_position numbered to match the 1999 equip slots
  AND the client paper-doll anchors), the one source of truth for both sides. `item_id` is a CROSS-DATABASE
  reference (player.db -> world.db) so it is NOT a SQLite FK - the server validates it at load, keeping an
  unknown row in the db but not serving it (logged). `display_id` is the CLIENT display catalog and never
  server-validated (visual only; the client draws a magenta 8x8 placeholder for an unresolved one). Owned
  items are durable in player.db; `gamedata.db` tracks only transient GROUND items, never inventory.
  Deletion is hard (non-recoverable) for now; a timed final-deletion store is a later decision. The first
  two seeded items exercise the enum space across both axes: the Dagger (weapon / dagger / metal, right-hand)
  and the Wooden Shield (armor / shield / wood, left-hand). The left-hand slot is labeled "Off-Hand" in
  lang.json rather than "Shield", since the slot can hold non-shield off-hand items - the slot is the
  equip position, the sub_type carries the "is a shield" fact.
- **Inventory load + sync: boot cache, login load, full-snapshot push** (2026-06-28): `item_service`
  (server) loads all item definitions + localization into memory at boot, mirroring `creature_service`
  (the static-definition layer). At world entry the world server loads the character's `player_items`,
  resolves each item_id to its display_id via the cache, and holds the ready-to-send shape on the session.
  It then pushes a single `inventory_update` message (server->client, u16-count list of items) right after
  the world-enter response - a FULL snapshot the client replaces its whole bag from, not a delta; deltas
  can come later if churn ever warrants. The client renders inventory-located items free-floating on the
  inventory panel by their display_id (the pack icon), at panel-relative pos_x/pos_y, scaled with the
  panel; the bag persists across map warps (the server does not re-send it on warp).
- **Inventory item interaction: pixel-perfect, hold-to-inspect, drag-to-arrange** (2026-06-28): items on the
  panel are interactive. Hit-testing is PIXEL-PERFECT against the pack icon's silhouette via `item_hitmask`
  (the item analog of `creature_hitmask`: decode the pack sheet once, keep a CPU solid-pixel mask per frame,
  Chebyshev margin) with a 4px reach margin so small icons are easy to point at. It runs only on mouse-move,
  behind a broad-phase sprite-rect gate, and resolves to a SINGLE item front-to-back (highest pos_z, later-
  drawn breaking ties) so the topmost item under the cursor wins, falling through to a lower one only where
  the top's pixels are transparent. Grabbing an item RAISES it to the front: on press
  its pos_z is set to (max pos_z of the other items) + 1 (capped at the u8 wire max), so it stays on top after
  release rather than only while held - the earlier bug was that the active-drag draw rule lifted it for the
  duration of the hold, then it fell back to its stored layer. The raise persists like a move: a pure click
  (raise, no position change) still commits, and a drop OFF the panel restores the pre-grab layer along with
  the position. Hover brightens the item (an additive pass); holding the left button on
  an item shows an information tooltip for as long as it is held or dragged - a deliberately minimal rounded
  strip (90%-opaque backing + 1px border, NOT the full content-box panel), drawn unscaled with small text,
  laid out: white name; a stats row with the type-subtype on the left and the material right-aligned; the
  equip slot; a thin divider; then the smaller, greyed description. The gameplay stats ride the inventory
  wire as enum CODES (item_type / item_sub_type / material_type / equip_position); the CLIENT localizes them
  to display strings from lang.json (item.type.* / item.subtype.* / item.material.* / item.equip.*) per the
  all-text-in-lang.json rule - the server never sends the enum display names. Drag is free: the icon tracks
  the cursor with NO clamp (it can leave the bag); dropped on the panel the new free-floating position is
  persisted, dropped off the panel it snaps back to its origin (a ground / other-container drop target comes
  later). The server is told of a move ONLY on release (one inventory_move_request), never streamed mid-drag. The tooltip text
  rides per-instance on the wire for now (a client item-definition cache would dedup it by item_id later).
  Drag is server-authoritative-persisted: the client moves the icon optimistically and sends an
  `inventory_move_request` (guid + new pos_x/pos_y/pos_z) on release; the server validates the guid is the
  character's and updates player_items. pos_z rides on the move because a grab changes the stacking layer, not
  just the position, and that raise has to outlive the drag. Position is panel-relative logical pixels; the
  client keeps the icon in-bounds (the server stores whatever it is sent, since panel pixel bounds are a client
  concept).
- **Character window: a dialog-system window + the equip path** (2026-06-28): the Character window (`character_sheet_dialog`)
  is a `closable_dialog` opened from the action bar's top-left cell - the proof that the dialog/window system
  (not hand-rolled chrome) is the home for in-game windows. It drove three small, reusable extensions to the
  shared dialog base: an ornate type-1 header via a `header_kind()` hook (a window with no title plate titles
  itself in its own content; `draw_content_box_header1_title` centres the title on the parchment), the bottom
  tabs moved from CENTRED to LEFT-anchored (`tab_left_inset`) and dropped a few px clear of the border, dialog
  titles switched to the modern TTF (`dialog_font_bold`), and the wheel now FALLS THROUGH to `handle_page_event`
  when the page scroll does not consume it, so a page can host its OWN nested scroll regions. The page content:
  a banner (name / standing / map+coords), an equipment bounding box with the paper-doll centred (lifted from
  `character_test_screen`'s panel-doll + `item_atlases[2]` overlay compositor) and the 11 equip slots at the
  box's far edges (armour left, accessories right, the two weapon hands below), and a two-column stats area
  where each column is a WoW-style `dropdown` (category selector) over its OWN `scroll_view` content - two stat
  sets visible at once, each scrolling independently, the page itself fixed. Equip data flows on the
  inventory_update snapshot's existing `location` field: the client now keeps the FULL snapshot split into a bag
  list (free-floats on the inventory panel) and an equipped list (drives the doll + slots), instead of dropping
  worn items. The equip PATH mirrors `inventory_move_request`: `equip_request` / `unequip_request` carry only a
  guid; the server resolves the destination from the item's own `equip_position`, frees that slot (two-hand vs
  one-hand/off-hand mutually exclusive; a displaced piece returns to the bag), flips `player_items.location`,
  and RE-SENDS the full snapshot (equip/unequip change locations, so unlike a move they need the authoritative
  re-push). Triggers: a double-click on a bag item (a timed second press, since there is no native double-click
  event) equips it; a double-click on a worn slot unequips it. Stats beyond Level/Exp/HP/MP/SP are placeholders
  until a stat system lands. The HUD portrait ring is now a live avatar: `portrait_compositor` (`portrait.h`)
  takes any character's `appearance` and draws the equip paper-doll's head/hair/skin (tinted), scaled so the
  head band fills a destination disc - reusable for the local player AND future party/remote frames (the
  equip_doll paks are cached per sex). The figure is anchored on the HEAD's content centre, not the frame
  midpoint: the body frame's full-height content is falsely symmetric (`content_center_x` == `width/2` == 23.5)
  because the wide shoulders/feet balance it, but the head/neck alone sit at frame-local x ~= 28 - so
  `head_center_x = 28` (paired with `head_center_y = 16`) keeps the head, the portrait's focal point, centred in
  the disc. The disc itself is seated at hud-local cx 60 (3px left of the frame's geometric 63) to sit centred
  within the ring art. It is clipped to its circle by a new RENDERER primitive,
  `push_circle_clip` / `pop_circle_clip`: SDL has only a rectangular scissor, so the scope captures the avatar
  draws to an off-screen logical-view target (SDL applies the logical presentation only to the WINDOW, so a
  texture target receives draws 1:1 - the same fact `begin_world_layer` relies on), multiplies the captured
  alpha by a generated circle mask (a one-time custom `dstA *= srcA` blend), then composites the rounded disc
  back to the window through the normal presentation (PIXELART-filtered, so the upscale stays crisp). Decision:
  do round-avatar clipping with this reusable capture-and-mask scope, NOT per-call hacks, so party frames reuse
  it unchanged.

- **Worn equipment renders on the in-world character (local + remote), streamed on the player visual** (2026-06-29):
  equipped gear now draws over the world avatar, not just the Character-window paper-doll. A new
  `entity_renderer::draw_equipment` (base no-op; `player_renderer` overrides, `creature_renderer` does not)
  composites each worn item's on-character model pak (`stage/client/sprites/items/<model>.pak`, the SAME
  per-action layout as the body: sprite = `action + sex*entity_action_count`, frame = the body's
  `animation_frame`) over body+underwear+hair at the body's foot anchor, in a slot layer order
  (`equip_layer_rank`: clothing/armour first, shield then weapon last) so a held weapon sits on top. The model
  is resolved from the item display catalog (`item_catalog::get(display_id)->model`); per-model paks are loaded
  once and cached in `player_renderer`. The art bakes the per-facing weapon side, so no per-direction code is
  needed. **Equipment is part of the PLAYER VISUAL on the wire, never a separate item protocol** (user
  decision): `entity_appeared` gained a `worn` list (`{u16 display_id, u8 equip_position}` x count, appended
  last) that the server fills from the appearing player's equipped `session.inventory` (via `build_worn` +
  `find_session`); the client caches it per `remote_entity` (`remote_entity.worn`). On an equip/unequip the
  server broadcasts ONE `entity_equipment_updated {object_id, worn[]}` (full replace) to observers who already
  know that player (the `broadcast_npc_stopped` observer-gate pattern), overriding the cache so a visible
  player re-skins live; the changer itself still drives its own paper-doll from `inventory_update`. Animations
  are NOT touched - they keep flowing through the existing `entity_*` stream; equipment rides only on appear +
  the change event, so movement packets stay lean. The local player's overlay reads `m_equipped_items`; both
  paths feed the same `draw_player_equipment(subject, span<panel_item>, x, y)`. `appearance` itself stays the 5
  cosmetic bytes (equipment is item instances, not packed into the appr vector). NPCs/creatures are
  `creature_renderer` single-pak sprites and get no overlay by design.

## agent test harness

Claude drives the running CLIENT for testing EXCLUSIVELY through the MCP "agent bridge" (user rule,
2026-07-10). It replaced the earlier batch/injection paths, which are gone and are NOT to be
reintroduced: any new client testing capability hangs off the bridge. The bridge is the single client
testing surface, so tests run against a real window the way a person would. As built:
- **Invisible to release builds**: the bridge is wrapped in `DEF_CLAUDE_TESTING`
  (`shared/util/claude_testing.h`, auto-derived from `_DEBUG`). Debug builds carry it; Release builds
  compile none of it. No separate build configuration - the binding rule in `coding_standards.md` / `CLAUDE.md`.
- **The agent bridge** (`src/client/agent_bridge.*`): a localhost TCP command channel (newline-delimited
  JSON) pumped once per frame from the app loop (after render, before present), letting an out-of-process
  MCP server (`src/tools/agent_mcp/`, stdlib Python, registered in the repo-root `.mcp.json`) drive and
  inspect ONE running client - screenshot, inject input, read live state - without relaunching. On by
  default in a debug run; disable with `--no-agent-bridge`, move it with `--agent-bridge-port N` (default
  8791). Injected input uses the same `hb::client::event` vocabulary as real input, so it is
  indistinguishable. `--start-screen <name>` still boots straight to a screen (login/menu/charselect/...)
  so the bridge can drive from there.
- **Capabilities**: framebuffer screenshots to PNG (`hb_screenshot`, auto-saved under `build/screenshots`);
  live input injection (mouse move/click/wheel, keys, type/replace text) in either logical OR output-pixel
  (screenshot) coordinates - the latter mapped by `output_to_logical`, correct under high-DPI where output
  pixels != window points; live screen/state queries (`hb_get_state`) plus a coordinate probe (`hb_probe`:
  resolve a point to its logical coord, world tile, any creature/HUD it hits, and the output-vs-window
  sizes). The bridge drives the full game loop end to end - login, account / character creation, entering
  the world, movement, and combat. Full guide: `claude_docs/agent_bridge_playbook.md`.
- The **server** keeps its own in-process test entry points (`--run-seconds`, `--self-test` in
  `server/app.cpp`) - a separate domain from the client bridge, deliberately left as it is; the
  DB-warmup `--self-test` is a documented workflow (see the verify scripts under
  `src/tools/scripts/`), and richer test commands (spawn / teleport / give-item) would extend the
  same flag/self-test mechanism.

## prior work (reference only â€” never used directly)

User directive (emphatic): this is a ground-up remake; prior artifacts inform design and are
desired-output examples. Improvements expected, not copies.

| artifact | what it is |
|---|---|
| `reference/sprites_final/` | prior processed sprite output, semantically renamed/categorized (e.g. `abaddon-effect2/3/4` = `yseffect2/3/4`, `crusade-effect` = `CruEffect1`; structure preserved for effects; items fully redesigned) |
| `reference/item_sprite_metadata.json` | prior item metadata (313 items; lint-clean) â€” design reference for the new item system |
| `reference/pak_editor_settings/` | **324 per-pak settings JSONs** from ConvertPAK2 â€” complete machine-readable human decisions keyed to original pak names/sprite indices; replayable as recipe v0 (copied in from repos2 for self-containment) |
| `reference/png_sprites.7z` (266MB) | 1:1 PNG-payload versions of all sprite paks (322/324 coverage + Scarecrow) |
| `C:\Users\ShadowEvil\source\repos2\ConvertPAK2` | interactive WinForms tool used for prior processing (color keys exact/fuzzy/cluster, outside-rect cleanup, brightnessâ†’alpha ramp) |
| `C:\Users\ShadowEvil\source\repos\PAKLibC` (C++), `...\PAKLib` (C#) | reference pak readers (paktool is a faithful port of PAKLibC) |

## verification state (2026-06-10)

- All 326 original paks swept with paktool. Strict parsing flags 5 (`Gate` has no frames;
  `MHelm3`, `NWHelm2`, `NWHelm4`, `WFireBow` have invalid sprite signatures); with empty-sprite
  tolerance `Gate` passes, leaving the 4 invalid-signature anomalies flagged in place. Parsing
  paks are 8bpp or 24bpp BMP (one 1bpp). All 323 PNG paks parse (all PNG).
- Structure 1:1 verified for 316/317 comparable pairs (sole mismatch: Wyvern frame count).
- Sweep tooling + CSVs: `build/pakverify/` (incl. `pakerrors.log` from the resolved quarantine).

## entity architecture (2026-06-12)

- **Shared simulation core** (`src/shared/game/`): `entity` base class owns all
  general entity logic - identity, tile position, direction, the action state machine
  and animation clock. `player` derives from it; future npcs/monsters likewise. The
  client and server compile the SAME code, so action timing and frame math can never
  drift between them (user requirement: the math must line up).
- **One action enum** (`entity_action`, 12 values = the 12 sprite action sheets)
  replaces the original's ~7,600-line per-action `DrawObject_On*` region (Game.cpp 8384-15984);
  the enum ties
  directly into the animation calculation. Timing tables carry the original client's
  measured frame periods converted to effective player values (the original advanced
  player frames at 2x its table period); frames-per-direction is shared DATA so the
  server needs no sprite sheets.
- **Appearance is semantic, not bit-packed**: raw byte fields (sex, skin, hair style,
  hair color, underwear color - equipment slots by item id later) travel the wire
  verbatim. The original's nibble-packed Appr words (and their 15-per-category caps)
  are deliberately left behind.
- **Optimistic actions**: the client performs actions immediately and reports them;
  the server validates with the same shared rules and answers with a reject plus its
  authoritative state when a claim is invalid. Server runs at 20 tps; all durations
  are millisecond-based so tick rate and frame rate are independent.
- **Rendering split**: `entity_renderer` (client) composites any entity from its
  state + appearance (layer order verified from the original: body, underwear, hair,
  equipment by direction tables); `doll` presents any entity stationary inside UI
  screens (character select slots, creation preview) exactly as in game.
- **Client session** (`client_session` in `screen_context`): account credentials and
  the latest character list shared across screens; the login server stays stateless
  and re-authenticates each request, like the original.

## polymorphic entity kinds + entity art pipeline (2026-06-16, user-directed)

How entities are modeled polymorphically - a generic base entity holds position, movement, and the animation clock, while each kind (player, creature, and per-monster classes such as amphis) owns its own action set and mechanics - and how non-player entity art is built through the per-entity recipe to packed action-sheet pipeline.

Full detail in [decisions/entity-kinds-and-art.md](decisions/entity-kinds-and-art.md).

## creature / npc data + server-side entity systems (PLAN, 2026-06-16, user-directed)

The full design for creature/NPC data and the server-side entity systems: the world.db creatures template plus the live spawn tables (schema BUILT), and the phased plan for spawning, roaming/AI, aggression and relationships, and combat. This is the single largest decision section.

Full detail in [decisions/creatures-and-npcs.md](decisions/creatures-and-npcs.md).

## map data & .map format (go-forward 2026-06-13; world-composition trial shelved)

**The seamless-world composition experiment and the in-repo `mapedit` editor are RETIRED** (2026-08-01).
Map editing is done in the standalone **hb-mapworkshop** repo, which finished and superseded them; the
trial's full state, tile-pattern generation engine and resume backlog are archived at
`reference/historical/design/world-composition-trial.md`. The one piece promoted to a firm
decision is the compiled **`.map` map format** below. Detailed `.amd` byte analysis:
`reference/analysis/refined/asset-formats.md` Â§1.

**Why a new format:** the original `.amd` is bloated â€” ~10% of every file is an
uninitialised editor byte neither side reads, the attribute byte encodes one of only four
states, and the object layer is 98.3% empty. Across all 79 maps (3.12M tiles, 31.2MB) a
planar split + deflate is ~96% smaller (~1.1MB).

- **Compiled `.map` format** (`stage/shared/maps/<name>.map`, produced by assetc; one shared
  reader in `shared/`). Fixed little-endian header: magic `HBM1`, format version, internal
  name, width/height `u16`, content hash, section table `{id, flags, offset, stored size,
  raw size}`; then per-section deflate (compress via stb_image_write zlib, decompress via
  stb_image zlib â€” zero new dependencies).
- **Tiles and tile attributes only (user directive 2026-06-13).** Planar sections: a single
  `tile_id` (`u16`) per tile (a stable tile-registry id replacing the original floor_id/frame
  pair â€” see *map tile registry + single tile_id encoding*), `attributes` (`u8`, named flag
  bits), and `provenance` (JSON: source file, FNV-1a-64 source hash, generator). **No object
  plane, no region plane, and no teleport flag** â€” the `.amd` object id/frame data is read only
  for provenance during conversion, never emitted into the `.map`.
- **Attributes:** blocked / farm bits, plus **water baked at compile time** from
  `floor_id == 19` into an explicit flag (kills the 1999 magic number). The **teleport flag
  is removed from the `.map`** (extracted to a sidecar, below). Non-square maps are
  first-class (the original server's `x + y*sizeY` stride aliasing is quirk #1). Extensibility
  = new section ids, never header changes; unknown sections are skipped with a warning.
- **Object + teleport sidecars â†’ server, in `world.db` (user directive 2026-06-13).** The
  `.amd â†’ .map` conversion splits two concerns out of the binary into JSON the server owns:
  `<name>.mapobj.json` (the object layer: per object tile `{object_id, frame, x, y}`) and
  `<name>.maptele.json` (the teleport tiles: the positions that carried the teleport
  attribute, `{x, y}`). Both are imported into `world.db`. **Rationale:** objects and
  teleports are world/gameplay setup the server owns â€” if we change them, that change belongs
  at the server, not in a re-shipped client map. (JSON keys snake_case per the hard rules.)
- **Identity = internal name, in-file** (lowercase snake_case, â‰¤31 chars, charset
  `[a-z0-9_]`): a map repository scans fixed headers at boot and indexes name â†’ file; file
  names never matter; duplicate names = fatal. The sidecars key off the same internal name.
  Display names are server-authored content -> the client cache (superseding the earlier
  `lang.json` `map.<name>` plan, per the 2026-06-30 localization audit); until the cache lands the
  client shows the raw internal name (no display transform). Numeric map ids are authored in the `world.db`
  map registry (id â†” name â†” content hash; see below) and reach the client via the cache-data
  system, never in map files â€” mirrors the item-system pattern.
- **Other gameplay config is not in the `.map`.** The remaining per-map `.txt` content
  (spawns, mob gen, limits, BGM zone / location name, day-night) is static game content â†’
  `gamedata.db` (see *server data architecture*), keyed by internal name. (The teleport-loc
  *destinations* pair with the `maptele.json` tiles server-side, so the whole teleport system
  lives server-side.)
- **Rendering needs the tile-sprite registry** (floor id â†’ pak/sprite); assetc emits it as
  data â€” an asset-pipeline follow-on consumed by the client map renderer, not part of the
  format. Only the floor-id subset is emitted for the renderer; the original registry's
  object/tree/shadow classes (analysis doc Â§1.3) are dropped with the objects.
- **First implementation slice when this resumes:** assetc `.amd â†’ .map` conversion with a
  round-trip verification against all 79 originals, then the shared reader + map repository.
  The shelved editor and the future client map renderer both consume `.map`.

## enter-game handoff, db roles, and map pipeline (2026-06-13)

The login-to-world enter-game handoff (the single-use ticket), the three-database roles (player.db / world.db / gamedata.db) finalized here, the versioned .sql schema convention, and the .amd to runtime .map pipeline.

Full detail in [decisions/enter-game-handoff.md](decisions/enter-game-handoff.md).

## map tile registry + single tile_id encoding (2026-06-13)

The tile registry that decouples maps from the original sprite load order: every distinct ground tile gets a stable tile_id, maps store only tile_ids, and the runtime tiles.pak plus the per-map GPU atlas are built from the registry (one tile_id replacing the original floor_id+frame pair).

Full detail in [decisions/tile-registry.md](decisions/tile-registry.md).

## game objects in world.db + client/server asset split (2026-06-14)

How static world objects (trees, buildings, decor) are stored server-side in world.db and streamed to clients, the object registry plus objects.pak art pipeline, and which assets live client-side versus server-side.

Full detail in [decisions/world-objects.md](decisions/world-objects.md).

## display scaling, upscaling, and the graphics settings object (DECIDED 2026-06-15)

How the game scales to larger windows and fullscreen - the upscaling approach and crisp-text handling - and the persisted graphics-settings object that carries the display and render preferences.

Full detail in [decisions/display-scaling.md](decisions/display-scaling.md).

## camera zoom (BUILT 2026-06-15, user)

A camera zoom-out that steps the world view out in quarter (linear) increments, built on the
display-scaling pipeline above. User directives: quarter steps up to 4x the area, the player tile
always centered, tiles stay seamless (whole 32px), partial tiles at the view edges are fine, client
camera only for now (server streaming unchanged).

- **A quarter-step linear zoom factor (a persisted `graphics_settings.camera_zoom`, float in [1.0, 2.0]).**
  1.0 = today's close-up (a 640x480 world view, 20x15 tiles); 1.25 = exactly the 800x600 view (25x19);
  2.0 = 4x the area (a 1280x960 view, 40x30 tiles). Five quarter steps: 1.0 / 1.25 / 1.5 / 1.75 / 2.0.
  The `z` key steps the zoom OUT by one quarter, wrapping back to the close-up past 2.0 (a shipping
  feature, persisted to client.json, clamped + quarter-snapped on load). The shipping DEFAULT is LOCKED
  to 1.25x (the 800x600 view, `default_camera_zoom`) per user decision; the step mechanism stays
  available for future refinement.
- **The camera transform stays strictly 1:1; the view is 640x480 scaled by the zoom.**
  `apply_camera_zoom(zoom)` grows the camera viewport to round(640*zoom) x round(480*zoom) and the
  anchor to round(320*zoom) x round(248*zoom) (`camera::set_viewport`), and scales the render radii by
  the zoom; origin/to_screen/to_world/subpixel are unchanged. The view stays 4:3 (so it fills the window
  with no extra bars and the player tile is centered - the original anchor scaled), and tiles always
  render at their native 32px into the world layer (seamless, full detail) - never downscaled. Partial
  tiles at the view edges are fine (user directive).
- **The world layer composites at its own size when zoomed.** At zoom 1.0 the view IS the 640x480
  logical view, composited through the always-on LETTERBOX presentation as before. When zoomed the view
  is larger than the 640x480 logical UI space, so `end_world_layer` momentarily resizes the logical
  presentation to the world-view size for the one composite blit - SDL then computes the letterbox fit
  and applies the sub-pixel scroll - then restores the 640x480 presentation before returning (so the
  UI/HUD/cursor pass and the next frame's mouse mapping stay in their normal space). At the default
  1280x960 window the composite is an exact integer magnify at 1.0x (2x) and 2.0x (1x) and sharp-bilinear
  in between; the UI / HUD / minimap / cursor never zoom.
- **Mouse -> world under zoom.** The mouse arrives in 640x480 logical space; `tile_at_screen` multiplies
  it by the zoom for the WORLD hit path only. Because the world view stays 4:3 and shares the same
  letterbox as the UI, this is exact at every zoom (UI hit-tests are not remapped).
- **Server stream range tuned for the locked 1.25x view (2026-06-15).** The world server's object AOI
  (`object_aoi_radius_tiles`) was raised 24 -> 30 to cover the client's object render radius at 1.25x
  (ceil(14*1.5*1.25) = 27) plus a few tiles of margin; it also bounds teleport-tile streaming. The
  entity AOI (`aoi_radius_tiles` = 20, Chebyshev) already covers the 25x19 view (~13-tile half-extent),
  so it was left unchanged. Zooming past 1.25x (still possible via `z`) would show the client-loaded
  ground but thinning streamed objects/entities at the far edges until the AOI is raised again (or made
  zoom-aware) - a later server task.
- Verified by screenshot across the quarter steps (1.0 / 1.25 / 1.5 / 2.0: progressively more world,
  player centered, sharp, no seams, UI/HUD fixed size); adversarial review clean. Mouse click-to-move
  while zoomed needs a live click to confirm (the headless harness injects logical coords).

## object & entity shadows (BUILT 2026-06-15, user)

How scenery and characters cast switchable shadows: the projected-shadow style, how shadow casters are built from the same object/entity art, and the live in-game shadow setting.

Full detail in [decisions/shadows.md](decisions/shadows.md).

## window-resolution UI (BUILT 2026-06-24, user)

The in-game UI lays out against the WINDOW - the HUD, minimap, and dialogs anchor to its edges - rather
than the fixed 640x480 letterboxed view, while menus and the front-end keep the classic centred 640
(4:3). The world fills the window under the stretch aspect; Borderless-letterbox keeps both world and UI
4:3, so letterbox vs widescreen offer identical real estate (no PVP edge). Each screen picks fill vs
centred via `screen::fills_ui()`, and the renderer's live `ui_width()` drives every horizontal anchor.
Rationale: use the widescreen space for the in-game HUD while keeping menus, dialogs, and the 1999
framing centred and crisp.

How-to and the recurring gotchas - anchor against `ui_width()` not a hardcoded 640; full-window overlays
(fades, dim veils, cursor, backdrops) draw in output space, never `fill_rect(640x480)`; world-anchored
overlays (nameplates, damage numbers) scale x by `ui_width/640` - are in coding standards section 15.

## in-game window system: registry + drag broker (BUILT 2026-06-29, user)

Every in-game window (Settings, Character, inventory, minimap) derives from one `dialog` base owned by a
single `dialog_manager`. Windows draw through an explicit two-phase contract - `render_background` (the
panel: the base draws content-box chrome, or a window overrides it for its own art like the inventory
chest), `render_contents` (the body, clipped to the scroll viewport), and `render_page_overlay` (unclipped,
topmost: dropdown popups, a fallback dragged icon). Shared opt-in features are capability sub-bases tacked
onto a window, not built into every dialog.

REGISTRY: the manager holds an id->factory map keyed on a `dialog_id` enum (`dialog_id.h` - the closed list
of windows: inventory / character_sheet / minimap / settings / settings_confirm). Only registered ids can be
opened; `open`/`toggle`/`find`/`close`/`is_open` all take the enum (no magic id strings, no drift between a
registry key and a dialog's own id). The old public `open(unique_ptr)` is now a private `install()` (the sole
mint path, which also wires the broker); the spawn-drain (a dialog spawning a child, e.g. the Settings
confirm modal) uses `install()` and is intentionally ungated. The in-game screen registers each window with a
factory that builds AND wires it, then opens/toggles purely by id. Rationale: the window set is fixed +
explicit; one place mints+wires each window; the HUD cells become clean `toggle(dialog_id::...)`.

DRAG BROKER (`drag_broker`, owned by the manager): the cross-window item drag. A source dialog populates it
on grab (a `drag_payload`: item guid/display/pack_frame/equip_position, a `drag_source_kind`, and the source
`dialog_id`); the broker owns the floating icon - drawn across every window at the live UI scale about the
cursor, between the under-hud pass and the HUD - while the held-item tooltip stays with the source. On
release the manager hands the payload to the front-most window under the cursor that opts into drops (an
`item_drop_target` capability, discovered via a virtual `dialog::as_drop_target()` - no RTTI - with the
cursor mapped into that window's space), else a registered world-drop seam, else snap-back. BINDING coord
rule: the broker reads the cursor from `screen_context.mouse_x/mouse_y` (raw UI space) and the icon scales by
`clamp_ui_scale(ctx.graphics.ui_scale)` - NEVER from `handle_page_event`'s event coords, which are already
mapped into a specific window and would double-transform. The inventory is both a source and a target (a
same-bag drop self-guards to a local reposition; an equip-slot drop unequips); the Character window is a drag
source on its equip slots AND the doll figure (a press arms, a small move promotes; the bag's `accept_drop`
issues the unequip via the existing `unequip_request` - no new protocol). A modal appearing mid-drag cancels
cleanly. The world ground-drop is a deliberate FUTURE seam: `in_game_screen::drop_item_on_player_tile` is the
sole edit site for adding the `drop_item_request{guid}` protocol + server handler later.

## progression & stat system (2026-07-01, user-approved)

Full design in `reference/historical/design/plans/progression-and-stats.md`; this records the landed architecture. SEVEN primary
stats replace the 1999 six: Strength, Vitality, Dexterity, Intelligence, Magic, Spirit, Agility (canonical
wire/DB order). Charisma was dropped as a dump stat - but its `characters.charisma` column is NOT NULL with
no default and SQLite cannot cheaply add one, so migration 0010 leaves the column ORPHANED (never read/shown)
and the login-server insert writes the base floor into it to satisfy the constraint. Spirit + Agility are new
columns (default = base). Classless: five EMERGENT archetypes (Warrior/Mage/Archer/Support/Battlemage) are
just starting stat spreads, not classes.

TUNABLES are server config, streamed to the client at world-enter so tuning needs no client rebuild: base 10
per stat, 10 creation points, 200 per-stat cap (combat_config `stat_caps`), 160 level cap + 3 points/level
(leveling_config `max_level`/`points_per_level`). Creation is validated by RULE (each stat in
[base, base+creation_points], the seven sum to base*7 + creation_points = 80), never against a preset.

WIRE (protocol.h): `world_enter_response` gained the 7 stats + unspent pool + the four limits. New messages:
`allocate_stats_request` (0x00B3) carries SIGNED per-stat deltas (a whole batch, staged client-side then
submitted with Apply; negatives reserved for a future respec, rejected today) and `stats_updated` (0x00B4)
is the authoritative push after a level-up or an allocate (accepted -> new stats; rejected -> unchanged, so
the client re-syncs). VITALS recompute SERVER-ONLY (`combat_config` pool formulas); the client is only ever
told the resulting current/max numbers, and current is preserved across a recompute (a bigger max never tops
you up).

POINT RECONCILIATION at world-enter enforces `base + allocated + unspent == earned`, where earned =
creation_points + points_per_level*(level-1). This makes the migration self-correcting: a character created
under the old 6-stat model (or leveled before points existed) picks up the right pool on next login, and the
dropped charisma is refunded into it. Over-allocation (a tuning-down / hacked save) clamps the pool to 0 and
leaves stats intact (no forced respec). The reconciled pool + any allocation persist through the normal save.

ARCHETYPE PRESETS live in `world.db` (`archetype_presets`, migration 0028, five seeded rows: code, lang_id,
seven stat columns summing to 80). The creation screen currently MIRRORS these as a hardcoded client table
(an archetype `< >` selector that fills the steppers); delivering them from world.db (so a designer re-tunes
without a client rebuild) is a deferred step - the login server would open world.db read-only and serve them.

OUT OF SCOPE for this slice (wire/DB left ready where noted): respec of committed points, spells/battlestaffs,
concave anti-dump combat curves, gear stat-requirements, mastery, professions. FUTURE (needs the cache):
per-stat descriptions as a subscript line under each stat in the allocate panel + Character sheet, delivered
as server-authored cache content (not lang.json) so designers re-word without a client rebuild (see the plan).

## npc dialogue, slice 1 (BUILT 2026-07-05, user-approved plan)

Full design in `reference/historical/design/plans/npc-dialogue.md`; this records the landed architecture. The 7 named town
keepers carry a `creatures.interactable` flag (migration 0037; content seeded in 0038): clicking one
approaches to within a shared 6-tile range (`shared/game/dialogue.h npc_interaction_range_tiles`) and
opens a SERVER-OWNED conversation - a rolled greeting + offering buttons (only `talk` functional this
slice), then a server-authored talk tree (root -> topic -> answer -> back). All display text is authored
in world.db `localization` (`dialogue.*` bodies/labels + `creature.<name>.role`) and delivered through
the content cache: new structure resource `npc_dialogue` (4) + localization slice `loc_dialogue` (15),
both owned by the WORLD server. The wire moves ids only (0x00E0-0x00E6: interact/open/offering/
talk-state/choice/leave/end); the client renders everything from its cache, so no display text ever
rides gameplay messages. Conversation STATE is per-session and transient; the server force-ends it on
walking out of range, combat (either direction), a warp, the NPC dying, or disconnect. The faction gate
is a single named predicate: `relationship != enemy` (travelers can talk to neutral keepers). The client
bar (`npc_dialogue_bar`) is the test screen's polished kit treatment ported (content_box panel, native-
size kit buttons picked per label width, contain-fit face medallion), anchored above the HUD action bar
at any scale/width, with a typewriter reveal (500ms hold, 60 cps, slow 1000ms caret) via the reusable
`ui_typewriter` helper. Offering CATEGORY labels + Leave stay client chrome in lang.json (the per-NPC
`npc.*` content entries moved server-side and were removed).

## sound system (BUILT 2026-07-07, user-approved design)

Full design + the trigger-seam map in `reference/historical/design/plans/sound-system.md`; this records the landed
architecture. The client sound engine is `sound_manager` (owned by `helbreath_game`, exposed as
`screen_context.audio`, pumped once per rendered frame on wall-clock time): miniaudio's `ma_engine`
mixes; **OGG (Vorbis) is the one audio format**, decoded whole to PCM in RAM by stb_vorbis on first
use (fully resident, like the 1999 WAVs; stb_vorbis compiles as its own C TU, miniaudio's
implementation lives alone in `audio_impl.cpp`). **Four channels - ambiance / effect / music / ui -
plus a master**: every sound declares its channel; effective gain = master-mute-gate * master *
channel * channel-mute * per-sound gain * positional * fades, all recomputed live so settings
changes are heard immediately. The **master mute is a GLOBAL gate** - when on it silences the whole
mix regardless of the per-channel volumes/mutes (retained, just inaudible until it unmutes).
Concurrency = a global **32-voice budget** with steal-quietest (loops protected) + per-sound
`cooldown_ms` + a **per-sound cap of 2 concurrent voices** (`max_voices_per_sound`). That cap is the
1999 client's, dropped when this mixer was built and REINSTATED 2026-08-02 (user) once spells exposed
what the global budget cannot catch: a volley fires its shots in one frame, so N bolts stack N copies
of one launch sound instantly. It is a different lever from `cooldown_ms` and both are needed - the
cooldown is a RATE limit that simultaneous shots defeat entirely, the cap bounds how many are audible
together. Loops are exempt (a bed is one voice, and the ambiance crossfade runs two passes of the same
id on purpose); optional round-robin
`variations` + `pitch_jitter` per sound. **Positional audio ports the 1999 model** (PlaySound
~Game.cpp:20881): listener = the camera center, Chebyshev tile distance, -2 dB per tile
(10^(-d/10)), dropped at >= 10 tiles, pan 0.08/tile - `positional` defaults true on effect/ambiance
and false on ui/music, per-sound overridable. **Everything is data**: `sounds.json` + `music.json`
(lean track list) under `stage/client/data/` map symbolic ids -> files (ids assigned at load,
item_catalog-style); undeclared ids and a device-less machine are safe NO-OPS, and `ma_engine` init
failure runs the game silent (non-fatal, the 1999 behavior). **Settings**: `sound_settings` (master volume + global master mute, plus
per-channel volume 0..100 + per-channel mute) persists to client.json's `"audio"` section via the
same read-modify-write as graphics/game, wired through `screen_context` as the
`persist_sound_settings` / `apply_audio_settings` pair; the Settings dialog gained a **Sound tab**
and the front-end settings page a **Sound category** - every row (master included) reads
[mute checkbox] [label] [volume slider], all aligned in one grid. **Music**: the player +
crossfade (1.5 s) + `play_music(track_id)` API are live; per-map track selection is DEFERRED. First
wired sounds: the looping **main-menu ambiance** (RAII on `main_menu_screen`, faded stop) and the
central **ui_click seam** (`play_ui_click()`, asset pending). Deviations recorded in the plan doc:
linear volume sliders (0 = silent), no per-sound cap, fades instead of hard cuts.

## .hba asset archive format + toolkit (BUILT + game wired 2026-07-08, user-directed)

A custom MPQ-style binary archive, `.hba` (magic `HBA1`), to eventually replace the 1999-ported
`.pak`/`.epak` containers. The format spec, toolkit architecture, and asset-conversion docs now
live in the standalone **hba-lib** / **hba-workshop** repos - the format and tooling were decoupled
out of this monorepo (2026-07-08); Helbreath consumes the library as a prebuilt static lib + headers
under `external/hba/`. The plan to load it in the game is in
`reference/historical/docs/hba/client_migration.md` (that migration is now executed). This records
the landed shape. **Path-addressed** (xxHash3
hash table; virtual folders = path prefixes) rather than the pak's numeric slot index; **raw-RGBA
sheets -> zstd** (optional shared trained dictionary); frame tables `(x,y,w,h,px,py)` + logical size
in an UNCOMPRESSED meta region; audio stored ENCODED (ogg as-is); optional per-entry AEAD
(AES-256-GCM, meta+paths always clear). **Built in isolation** so nothing existing was touched: a
separate solution held the C++ library `hb::hba` (linking vendored `zstd` + `xxhash`) and a C# side
(`Hba.Core` lib, `hbacs` CLI, and the Avalonia `Hba.Workbench` GUI editor) - both since decoupled out
of this monorepo (see Follow-on cleanup below). The two implementations are cross-validated
byte-compatible on golden files. **Size-capped splitting (spanning)**: a large archive writes a
primary `name.hba` + ordered `name.hbap1`, `name.hbap2`, ... sidecar data files so no file exceeds a
cap (default 99 MB); the split is additive to the format (the footer's old must-be-0 `reserved` u32
is now `parts_len`), so a single-file archive stays byte-identical to a pre-spanning writer. All
parts are required; a missing/wrong-size part is reported as corrupt rather than mis-read. Both the C#
and C++ implementations do spanning, cross-validated byte-compatibly both directions (each reads
the other's split set; C++ hbacli selftest covers a spanned round-trip + missing-part detection).
**Conversion**:
`hbacs convert-client <stage/client> <out>` packs the client tree into six category archives
(`items`, `entity`, `tiles`, `minimaps`, `sound`, `general`) under `<out>/data/`, one spritesheet
entry per pak sprite (`<prefix>/NN`, gaps kept), level 9, no encryption; only categories whose final
compressed size exceeds the cap split (today just `minimaps.hba`). **Status: DONE (2026-07-08)** -
the format + toolkit are built AND the game is wired onto them (new runtime layout `client.exe` +
`/data/*.hba` + `/data/maps`). The client reads every shipped asset
(sprites, tiles, entities, objects, UI, minimaps, fonts, audio, and all data JSON) from
`data/*.hba` via a file-backed lazy VFS (`src/client/asset_archives.*`: `load_group`
rebuilds a pak's sprite slots from `<prefix>/NN` entries, gaps preserved; `read_data` for
json/ttf/ogg); the C++ `hb::hba::mount()`/`materialize()` keeps memory at on-demand-pak levels.
Maps moved to `<runtime>/data/maps`; `stage/client` and `bin/client` are now hba-only (the
loose `sprites/fonts/sounds/music/data` trees are gone, the transient `client_new` staging dir retired,
`deploy_assets.ps1` ships `data/*.hba` + maps->`data/maps`, and `resolve_asset_root` keys on
`data/`). Verified pixel-identical end-to-end: the menu and the in-world General Shop render the
same and the client logs a clean world entry from the hba-only build.

**Follow-on cleanup (2026-07-08):** with the game fully on `.hba`, the `.pak`-baking toolchain was
retired to `reference/historical/` - `assetc` (pak/tile/object baker + `.amd`->`.map` compiler), `paktool`
(loose-pak inspector), `mapedit` (its tile preview read the gone loose `tiles.pak`), and the 14
bake/verify/generation scripts that drove them (their outputs are frozen; maps + registries stay
checked in). The `.hba` LIBRARY + tooling were DECOUPLED into two standalone repos now maintained OUTSIDE this
monorepo: a library repo (C++ `hb::hba` + `hbacli` + C# `Hba.Core` + `hbacs` + format docs) and a
workshop repo (the Avalonia `Hba.Workbench`). **Helbreath now consumes the C++ lib as a VENDORED
PREBUILT** - `external/hba/include/hba/*.h` + `external/hba/lib/x64/<config>/{hba.lib,zstd.lib}` -
linked via `external/hba/hba.props`; the hba source, the in-repo `zstd`/`xxhash` sources, and the
separate `hba.slnx` solution left Helbreath (source of truth is the standalone lib repo). Refresh the
vendored headers+libs from that repo when the format changes.

**Root reorganization (2026-07-08):** the top level was regrouped by role (see the layout table
above): `projects/` -> `src/`, `assets/` -> `stage/` (durable source asset tree), `run/` -> `bin/`
(self-contained runtime), `docs/` split into `claude_docs/` (stable working rules) + `design/`
(living decision docs), and `original/` + the analysis notes + retired `historical/` folded under
`reference/`. `build/` stays throw-away and each build's deploy pulls the freshly built exe + dlls
into `bin/`, so the runtime is self-contained without committing binaries. No code behavior changed;
build stays green and the in-world enter verify passes.

## open questions

- Assets tracking strategy: LFS vs untracked, still not formally decided. (git init is done;
  `stage/` is currently committed as plain git blobs, LFS installed but unused; heavy `reference/`
  items - `png_sprites.7z`, `sprites_final/` - remain gitignored pending this decision.)
- `stage/` starting state: in practice converted-only (no raw `.bmp`/`.amd` present; only compiled
  paks, maps, and authored data) - confirm and record this as the decision.
- Tests project (yes/no/when).
- Wyvern's 64 missing frames: recover from original or accept.
- Diagnose the 4 invalid-signature paks (`MHelm3`, `NWHelm2`, `NWHelm4`, `WFireBow`, in
  `reference/original/Helbreath/SPRITES/`, flagged above).

Resolved (was an open question): PNG decoder = stb_image (vendored at `external/stb`; used by client,
assetc, mapedit; SDL3_image not used).
