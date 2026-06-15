# helbreath remake — decisions & design directions

Living ledger of every decision made for the ground-up remake. Updated as decisions land.
Last updated: 2026-06-15.

## mission

Modernize the 1999 Helbreath MMORPG (`original/` — untouched reference; two god files:
`original/Client/Game.cpp` ~44k lines, `original/HGServer/Game.cpp` ~58k lines) into a new
cross-platform C++20 codebase. **From the ground up**: prior remake artifacts are reference
material only (see *prior work* below). Analysis first: no real system code before the
original is documented in `docs/analysis/`.

## repository layout

Repo root = `$(SolutionDir)`, contains `helbreath.slnx`.

| path | purpose |
|---|---|
| `projects/` | **all our MSBuild projects**: `shared/` (static lib: net, game, util, db), `client/`, `server/`, `loginserver/` (deliberately separate), `tools/` (`paktool`, `assetc` asset compiler, `mapedit`, `handoff_probe`, `scripts`), `props/common.props` (shared MSBuild settings) |
| `external/` | third-party libs; opt-in only via per-lib `external/<lib>/<lib>.props` import |
| `assets/` | source assets, split for 100% client/server separation: `client/` (fonts, sprites, music, sounds, items.json, lang.json), `server/db/` (migrations), `shared/maps/` (`.map` tiles - each side deploys its own copy). Compiled from originals by tools; pipeline/analysis intermediates live under `docs/analysis/`, never here |
| `docs/` | `decisions.md` (this file), `coding_standards.md`, `analysis/` (original-game docs) |
| `original/` | byte-frozen 1999 reference (its internal file names keep original casing) |
| `reference/` | prior-work material, read-only by convention (see its `readme.md`): `png_sprites.7z`, `sprites_final/`, `item_sprite_metadata.json`, `pak_editor_settings/` |
| `run/` | per-app debugger working dirs (configs/logs persist across rebuilds) |
| `build/` | ALL transient output — bin, obj, tool runs; git-ignored; fully regenerable |

**Root hygiene rule**: tool output goes only under `build/`; durable generated assets only under
`assets/` (via the compiler); nothing new ever lands at repo root. C++ include root is
`$(SolutionDir)projects` — includes look like `"shared/game/version.h"`.

## toolchain & stack

- **C++20** (`std::format`, `std::string_view`, ranges; no raw pointer arithmetic/legacy idioms).
- **MSBuild / .slnx**, VS 2026 Community, toolset v145, **x64 only**.
- **SDL3** — window/render/input (chosen over SFML; past SFML vsync-blocking pain).
- **miniaudio** — all original audio is plain WAV, even music.
- **nlohmann/json** — settings, game data tables, asset manifests. **Never** network packets.
- **sqlite** — vendored amalgamation (`external/sqlite/sqlite3.c`); the persistence layer behind
  `shared/db`, linked into the shared static lib.
- **stb_image** — PNG decode (header-only; client + tools). **Dear ImGui** — dev-tooling UI
  (e.g. `mapedit`). Both vendored under `external/`.
- Networking: own thin wrapper in `shared/net` over non-blocking TCP. No external net lib.
- Windows-only **for now**, but minimize Windows-proprietary APIs (winsock isolated behind
  `shared/net`; everything else through SDL3/std).

## hard rules

1. **No magic numbers.** Every constant is named and labeled.
2. **Client+server shared logic lives in `shared/`.** Never duplicated.
3. **All user-facing strings in `assets/lang.json`** — one universal file: string-ID map, each
   entry holds per-locale variants inline (`"enUS"`, `"enGB"`, ...). `enUS` = default/fallback
   and only locale for now. Baked-in strings only where unavoidable (pre-asset-load fatals).
4. **All directories and file names lowercase** (Linux/Windows compat). `original/` interior is
   exempt (frozen). Vendored upstream files keep upstream names.
5. **Asset paths resolve from a runtime variable**, default = executing directory + relative
   path. No compile-time absolute roots. Solution-relative pathing in all build files.
6. **Dependencies are opt-in per project** via explicit props import; nothing globally visible.
7. **All runtime output via the shared logger `hb::log`** (`projects/shared/util/log.*`) —
   deliberately the **first shared client/server component**. Console sink: short timestamp +
   color-coded level; file sink: `<app>.log` with full date+time in the working directory;
   crashes always forced to `runtime_error.log` (entry-point catch + terminate handler).
   `log::initialize("<app>")` opens every `main()`. Full spec: `coding_standards.md` §13.
8. **Coding standards: `docs/coding_standards.md`** (summary in `CLAUDE.md`) — snake_case for all identifiers (no Hungarian/PascalCase/`k` prefixes), tabs + Allman braces, `m_` members, `hb::shared|client|server|tools::` namespaces, `unique_ptr`-only ownership, exceptions-for-fatal / bool-for-recoverable, `//` comments only. Sole exception: packed wire-protocol structs keep Hungarian field names to mirror the 1999 byte layout. JSON keys we author are snake_case.

## server data architecture (settled 2026-06-11; db roles corrected 2026-06-13)

**Three SQLite databases** (vendored amalgamation in `external/sqlite`, public domain). The roles
below reflect the 2026-06-13 correction that swapped the earlier `world.db`/`gamedata.db`
responsibilities:

| database | owner / writer | contents |
|---|---|---|
| `player.db` | loginserver (accounts), world server (characters + sub-tables) | durable player data: accounts, characters, and per-character/per-account sub-tables (position now; items/skills/stats later). Child tables carry `<parent>_id ... ON DELETE CASCADE`; ACID transactions make character saves atomic (kills dupe/corruption classes by construction) |
| `world.db` | edited rarely (admin/dev); servers read at boot | durable developer-authored static definitions: item store, NPC store, the **map registry** + spawn points, and the map-derived **game objects** (`gameobjects` table, seeded from a pipeline-generated migration derived from the analysis sidecars - see *game objects in world.db + client/server asset split*). Teleport tiles are not yet in `world.db` (the `.maptele.json` layer is unported) |
| `gamedata.db` | world server | live runtime world state: currently spawned NPCs, ground items, current server time — a cache/override layer over `world.db` definitions, **regenerated from `world.db` when absent** (safe to delete) |

- WAL mode; one writer per table domain; same-host multi-process access is safe.
- **Schema versioning from day one**: every db carries a stored schema version
  (`PRAGMA user_version`); idempotent migrations run at boot from versioned `.sql` files under
  `assets/server/db/<database>/` (see *enter-game handoff, db roles, and map pipeline* — inline C++ DDL
  retired).
- **Access layer (user spec)**: no raw SQL at call sites — a structured wrapper
  (`shared/db`) with explicit insert/update/remove/select methods taking field maps and
  condition structures; SQL is constructed internally with bound parameters (DDL lives in
  versioned `.sql` migration files under `assets/server/db/`, not in code).
- **Passwords**: industry-standard one-way hashing — PBKDF2-HMAC-SHA256 (high iteration
  count) with per-user salt + server-side pepper (pepper lives in config, separate from
  the db); Argon2id is the sanctioned upgrade path if we ever vendor it. Wire format
  stays 1999-compatible (plaintext in the packet); storage never is.
- **Password verification cost (2026-06-12)**: the hash's slowness must come from its
  iteration count, never from build flavor — `password.cpp` compiles optimized in every
  configuration (per-file overrides in `shared.vcxproj`; debug runtime library unchanged),
  and the PBKDF2 loop reuses precomputed HMAC pad states (bit-identical output, gated by
  the startup self-test). Because the protocol re-authenticates statelessly on every
  request, the login server keeps an in-memory verification cache (account id -> cheap
  salted+peppered proof, established only by a successful full verify, constant-time
  compared, erased on password change, never persisted) so only the first login per
  server process pays the full cost.
- **No artificial connection delays (user directive, 2026-06-12)**: connection stages
  advance the moment the real event lands (socket established, response received); the
  shared timing constants (`shared/net/timing.h`) are real timeouts only — the request and
  interserver-request timeouts and the world preload-claim window — never staged delays.
  Players feel genuine network and server time, nothing staged.
- **Configuration = JSON** (`<app>.json` in each server's working directory): bind
  address, port(s), database paths, limits; `//` comments allowed (nlohmann
  ignore_comments); servers self-provision a default config on first boot.
- Server tick architecture + GM/admin design: discussed soon, not yet decided. Direction
  (user): stay close to the original's cadence but fix its "time-steppy" feel; ~20 TPS
  (Minecraft-like) is the working reference point.

## scope: fork features and modernized systems (user directive, 2026-06-10)

`original/` is community-fork lineage (Snoopy 3.51/3.82 client, modified HGServer 2.24b), not
vanilla 1999 — see `docs/analysis/readme.md` provenance note. The remake wants **the logic,
not the bells and whistles**:

- **Cut (fork additions, non-standard)** — initial list, grows as refined docs tag more:
  enchanting system, NPC health bars, ground item names, the server-selection screen
  (user-emphasized 2026-06-11; the original auto-skipped it anyway — menu Log In goes
  straight to the login screen). Refined analysis docs tag every
  feature as `core-logic` / `fork-addition (cut candidate)` / `replace-with-modern`.
- **Replace with newer/better systems** (original behavior is reference, not contract):
  GM/admin commands, account/character save formats (persistence), and similar
  infrastructure. Their analysis docs capture what *logic* must survive, not byte formats
  to preserve.
- **Bug-for-bug fidelity applies to core game logic** (combat, stats, movement, drops,
  magic, skills) — not to cut or replaced systems.
- Analysis docs: originals in `docs/analysis/` stay untouched; verified/refined versions
  land in `docs/analysis/refined/`.

## fidelity strategy

- **Wire protocol: our own modern design** (SUPERSEDES the earlier byte-compatibility
  decision, 2026-06-11 — both endpoints are ours, so 1999 wire compat lost its purpose;
  the 1999 source/binaries remain the correctness oracle for *game logic*, never the
  wire). TCP kept; TCP_NODELAY, one coalesced send per tick, framing+version (built).
  Protocol principles (user):
  - **Server authoritative** — the client displays and requests; the server decides.
  - Messages are **numeric IDs + fixed, ordered data values**; strings cross the wire
    only where genuinely necessary (account names, emails) as fixed-size fields.
  - **Cache data system**: static content the client needs (items, magic, game colors,
    ...) ships as cache blobs stored client-side and verified by **hash comparison at
    login and at game-server join**; on server-side updates the server **force-pushes
    a cache refresh**. Strings and tables live in the cache, not in gameplay messages.
  - Built **in increments** — account creation end-to-end is the first slice.
- **Bug-for-bug fidelity: YES**, with a preserve/fix **quirks ledger** (every deliberate
  deviation gets an entry with rationale).
- Game logic (combat formulas, timing, drop tables...) ports exactly; presentation may improve
  where the change is a strict positive (see *rendering*).

## client architecture (settled 2026-06-10)

Three layers, composed in a minimal entry point:

- **application** (`projects/client/application.*`) — composition root and sole owner of the
  main loop: window, renderer, event routing, the fixed-timestep accumulator (sim steps at a
  fixed rate, render once per frame with interpolation alpha, catch-up capped to avoid the
  spiral of death). The per-frame network pump and the agent-harness command pump are intended
  to live here; today the network connection is pumped from the in-world screen (to be lifted
  into the loop).
- **window** (`window.*`, `events.h`) — deliberately thin RAII wrapper over SDL3 (SDL *is*
  the platform abstraction; we do not abstract it twice). Translates SDL events into
  `hb::client::event` — nothing above this layer ever includes an SDL header. This
  translation seam is where the agent harness injects input and where logical-presentation
  coordinate mapping will land.
- **game** (`game.h` interface; `helbreath_game.*`) — the Helbreath class behind a base
  interface (`handle_event` / `update(fixed_dt)` / `render(renderer&, alpha)`); will host
  the screen state machine replacing the original's `DEF_GAMEMODE_*` dispatch. Injected into
  application by reference (composition over inheritance).
- **renderer** (`renderer.h` interface; `sdl_renderer.*`) — its own component, not part of
  window. The draw vocabulary grows from the rendering analysis (each original draw op gets
  an interface method); game code never touches SDL.

**Screen fade rule (user, 2026-06-10)**: every screen transition fades quickly in and out
(standard: 0.25s black-overlay fade) unless a screen specifies its own timing — the splash
screen (fade in 0.45s, hold 0.7s, fade out 1.1s) is the first specified exception.

**main.cpp rule (user, firm)**: main.cpp is the entry point and nothing more — always one of
the smallest files (parse config, compose game + application, run, catch fatal). Entry-point
runtime extras may live there when genuinely required; all logic belongs in the layers.

## rendering & engine direction

- Original client: **800×600×16 display, 640×480 native game view** centered via
  `SCREENX 80` / `SCREENY 60` (GlobalDef.h) — offsets baked into scattered coordinate literals.
  **New client: true 640×480 window**, origin (0,0); all ported coordinates normalized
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
- **Map drawing**: GPU tile atlas, batched draws, visible-region culling (~25×19 tiles).
- HUD geometry: original bottom interface panel top edge = y 547 (800×600 space); shadows clip
  against it (Sprite.cpp hardcodes 799/547). New client clips shadows at the HUD top edge;
  note original allowed ~7px grace below the 480-view bottom — ledger item.

### engine transparency/blend semantics (extracted from original source)

- **Colorkey is per-sheet = the sheet's first pixel** (`Sprite.cpp:80`, `m_wColorKey = *wp`).
  Keys vary: black, teal (0,64,64), green (0,255,0), orange (255,132,66)...
- `PutTransSprite25/50/70[_NoColorKey]` = **saturating additive blend**:
  `dst = clamp(dst + src*strength)` (DXC_ddraw.cpp `_CalcMaxValue` method 1, strength
  0.25/0.5/0.7/1.0). Black self-keys under additive math → soft edges for free.
- Also present: true 50/50 mix (`method 2` / `Trans2` tables) and **subtractive** fade
  (`_CalcMinValue`: `dst - src` floored at 0). These will map to SDL3 blend modes
  (ADD + alpha-mod 64/128/179 reproduces 25/50/70 exactly; custom compose for subtract) — the
  renderer currently exposes only alpha blend; additive draws are not yet implemented.

## asset pipeline

- **Runtime image format: PNG** (lossless, alpha baked in). PNG decode dependency: stb_image
  (header-only external; finalized and in use across the client and tool loaders).
- Pixel source of truth: `PNG_SPRITES.7z` (1:1 paks with PNG payloads; extracted working copy
  at `build/png_sprites/`). Structure source of truth: original pak frame rects/pivots —
  **sprite order, rects, pivots are scaffolding and stay 1:1**; never trimmed or reordered.
- Processing classes (per sprite, not per pak):
  1. **keyed** (characters/items/UI): bake binary colorkey→alpha0; RGB preserved under
     transparent pixels; frame tables byte-verified after processing.
  2. **opaque** (tiles): untouched.
  3. **additive effects** (fire/smoke/spells): **no pixel bake** — manifest tags
     `"blend": "add"`; runtime ADD blend is exact. (Hand-baked gradient alpha was tried in
     prior work — never 1:1, mathematically can't be; runtime ADD chosen. Both variants will
     be generated for A/B in the SDL3 viewer.)
- **Confidence & review**: every processed sheet gets automated checks (border-ring key
  uniformity, every frame keeps ≥1 opaque pixel, RGB565-vs-888 key-collision check). Score
  <90% → review queue with before/after composites. Contact sheets generated for everything.
- Classification ground truth = engine call sites (which `Put*` routine draws which pak)
  cross-validated against the human labels in the prior ConvertPAK2 settings (agree → auto;
  disagree → review).
- Known gaps to fill: `GameDialog2` + `PartySprite` (BMP-only, need conversion), `Wyvern`
  (PNG set has 192 of 256 frames), `Scarecrow` (PNG-only, no original), and `Gate`
  (original = 24 sprites with 18 empty slots; PNG set dropped the empty slots → only
  6 sprites, **sprite indices shifted** — the asset compiler must rebuild Gate's PNG
  output on the original's 24-slot structure, since sprite indices are scaffolding).
- **Empty-sprite tolerance** (done 2026-06-10): frameCount=0 sprite slots are legitimate
  (found in original `Gate.pak` AND prior-work assets) — paktool tolerates them; all loaders
  must. The 5 once-quarantined paks were restored to `original/` (quarantine log:
  `build/pakverify/pakerrors.log`); the 4 invalid-signature paks (`MHelm3`, `NWHelm2`,
  `NWHelm4`, `WFireBow`) remain genuine anomalies awaiting diagnosis, in place.

## item system direction

Prior remake's design (reference only) proved out: per-item paks with genders merged
(sprites 0–11 male / 12–23 female), semantic names, an atlas for equip/ground/pack views,
and a preloaded metadata file binding via display id. The remake improves on it:
- one unified entry schema (optional `on_body` section; one name for the inventory index —
  prior version had `pack_frame_index` vs `inventory_frame_index` inconsistency);
- stable **symbolic ids** (`"full_helm"`), numeric ids assigned at compile time;
- atlas **generated** by the asset compiler (tight packing, bleed padding, computed rects);
- **provenance**: every output frame records source original pak/sprite/frame for oracle diffs.

## agent test harness

Claude must be able to drive the running game for testing: render specific screens, script
input, step frames deterministically, and screenshot the window. As built:
- **Invisible to release builds**: every testing hook is wrapped in `DEF_CLAUDE_TESTING`
  (`shared/util/claude_testing.h`), which auto-derives from `_DEBUG`. Debug builds carry the
  harness; Release builds compile none of it. No separate build configuration is used — this is
  the binding rule in `coding_standards.md` / `CLAUDE.md`.
- **Driven in-process**, not over IPC: command-line flags parsed at startup (`--frames N`,
  `--screenshot <path>`, `--start-screen <name>`, `--run-seconds N`, server `--self-test`), plus
  declarative per-screen autotest specs (`autotest.h`) that script a target screen
  (login / account / character-create / character-select / in-world), and the server-less
  `ingame-test:<map>[,mode]` render path. There is no external CLI or IPC command server.
- **Capabilities**: framebuffer screenshots to PNG; deterministic frame stepping; per-screen
  input scripting; whole-flow orchestration via PowerShell verify scripts
  (`projects/tools/scripts/*.ps1`) that stand up isolated DBs and multiple processes.
- The **server** follows the same in-process pattern (`--run-seconds`, `--self-test` in
  `server/app.cpp`); richer test commands (spawn / teleport / give-item) extend the same
  flag/self-test mechanism.

## prior work (reference only — never used directly)

User directive (emphatic): this is a ground-up remake; prior artifacts inform design and are
desired-output examples. Improvements expected, not copies.

| artifact | what it is |
|---|---|
| `reference/sprites_final/` | prior processed sprite output, semantically renamed/categorized (e.g. `abaddon-effect2/3/4` = `yseffect2/3/4`, `crusade-effect` = `CruEffect1`; structure preserved for effects; items fully redesigned) |
| `reference/item_sprite_metadata.json` | prior item metadata (313 items; lint-clean) — design reference for the new item system |
| `reference/pak_editor_settings/` | **324 per-pak settings JSONs** from ConvertPAK2 — complete machine-readable human decisions keyed to original pak names/sprite indices; replayable as recipe v0 (copied in from repos2 for self-containment) |
| `reference/png_sprites.7z` (266MB) | 1:1 PNG-payload versions of all sprite paks (322/324 coverage + Scarecrow) |
| `C:\Users\ShadowEvil\source\repos2\ConvertPAK2` | interactive WinForms tool used for prior processing (color keys exact/fuzzy/cluster, outside-rect cleanup, brightness→alpha ramp) |
| `C:\Users\ShadowEvil\source\repos\PAKLibC` (C++), `...\PAKLib` (C#) | reference pak readers (paktool is a faithful port of PAKLibC) |

## verification state (2026-06-10)

- All 326 original paks swept with paktool. Strict parsing flags 5 (`Gate` has no frames;
  `MHelm3`, `NWHelm2`, `NWHelm4`, `WFireBow` have invalid sprite signatures); with empty-sprite
  tolerance `Gate` passes, leaving the 4 invalid-signature anomalies flagged in place. Parsing
  paks are 8bpp or 24bpp BMP (one 1bpp). All 323 PNG paks parse (all PNG).
- Structure 1:1 verified for 316/317 comparable pairs (sole mismatch: Wyvern frame count).
- Sweep tooling + CSVs: `build/pakverify/` (incl. `pakerrors.log` from the resolved quarantine).

## entity architecture (2026-06-12)

- **Shared simulation core** (`projects/shared/game/`): `entity` base class owns all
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

## map data & .map format (go-forward 2026-06-13; world-composition trial shelved)

**The seamless-world composition experiment and the `projects/tools/mapedit` editor are
shelved for a later update** — full state, the tile-pattern generation engine, and the
resume backlog live in `docs/world-composition-trial.md`. The one piece promoted to a firm
decision is the compiled **`.map` map format** below. Detailed `.amd` byte analysis:
`docs/analysis/refined/asset-formats.md` §1.

**Why a new format:** the original `.amd` is bloated — ~10% of every file is an
uninitialised editor byte neither side reads, the attribute byte encodes one of only four
states, and the object layer is 98.3% empty. Across all 79 maps (3.12M tiles, 31.2MB) a
planar split + deflate is ~96% smaller (~1.1MB).

- **Compiled `.map` format** (`assets/shared/maps/<name>.map`, produced by assetc; one shared
  reader in `shared/`). Fixed little-endian header: magic `HBM1`, format version, internal
  name, width/height `u16`, content hash, section table `{id, flags, offset, stored size,
  raw size}`; then per-section deflate (compress via stb_image_write zlib, decompress via
  stb_image zlib — zero new dependencies).
- **Tiles and tile attributes only (user directive 2026-06-13).** Planar sections: a single
  `tile_id` (`u16`) per tile (a stable tile-registry id replacing the original floor_id/frame
  pair — see *map tile registry + single tile_id encoding*), `attributes` (`u8`, named flag
  bits), and `provenance` (JSON: source file, FNV-1a-64 source hash, generator). **No object
  plane, no region plane, and no teleport flag** — the `.amd` object id/frame data is read only
  for provenance during conversion, never emitted into the `.map`.
- **Attributes:** blocked / farm bits, plus **water baked at compile time** from
  `floor_id == 19` into an explicit flag (kills the 1999 magic number). The **teleport flag
  is removed from the `.map`** (extracted to a sidecar, below). Non-square maps are
  first-class (the original server's `x + y*sizeY` stride aliasing is quirk #1). Extensibility
  = new section ids, never header changes; unknown sections are skipped with a warning.
- **Object + teleport sidecars → server, in `world.db` (user directive 2026-06-13).** The
  `.amd → .map` conversion splits two concerns out of the binary into JSON the server owns:
  `<name>.mapobj.json` (the object layer: per object tile `{object_id, frame, x, y}`) and
  `<name>.maptele.json` (the teleport tiles: the positions that carried the teleport
  attribute, `{x, y}`). Both are imported into `world.db`. **Rationale:** objects and
  teleports are world/gameplay setup the server owns — if we change them, that change belongs
  at the server, not in a re-shipped client map. (JSON keys snake_case per the hard rules.)
- **Identity = internal name, in-file** (lowercase snake_case, ≤31 chars, charset
  `[a-z0-9_]`): a map repository scans fixed headers at boot and indexes name → file; file
  names never matter; duplicate names = fatal. The sidecars key off the same internal name.
  Display names live in `lang.json` (`map.<name>`); numeric map ids are authored in the
  `world.db` map registry (id ↔ name ↔ content hash; see below) and reach the client via the
  cache-data system, never in map files — mirrors the item-system pattern.
- **Other gameplay config is not in the `.map`.** The remaining per-map `.txt` content
  (spawns, mob gen, limits, BGM zone / location name, day-night) is static game content →
  `gamedata.db` (see *server data architecture*), keyed by internal name. (The teleport-loc
  *destinations* pair with the `maptele.json` tiles server-side, so the whole teleport system
  lives server-side.)
- **Rendering needs the tile-sprite registry** (floor id → pak/sprite); assetc emits it as
  data — an asset-pipeline follow-on consumed by the client map renderer, not part of the
  format. Only the floor-id subset is emitted for the renderer; the original registry's
  object/tree/shadow classes (analysis doc §1.3) are dropped with the objects.
- **First implementation slice when this resumes:** assetc `.amd → .map` conversion with a
  round-trip verification against all 79 originals, then the shared reader + map repository.
  The shelved editor and the future client map renderer both consume `.map`.

## enter-game handoff, db roles, and map pipeline (2026-06-13)

The character enter-game feature (login -> world handoff) drives these decisions and the
first implementation slice. Where they revise earlier sections, they supersede them.

**DB roles (settled here, 2026-06-13).** This enter-game work finalized the three-database
roles - `player.db` (durable player data: accounts, characters, sub-tables), `world.db`
(developer-authored static definitions + the map registry), `gamedata.db` (live runtime state,
regenerable). The canonical table is in *server data architecture* above (it already
incorporates this correction). Key rule retained here: every `player.db` child table carries
`<parent>_id ... ON DELETE CASCADE`.

**Schema as versioned `.sql` files (user directive).** All schema (and required seed data)
lives in versioned `.sql` files under `assets/server/db/<database>/` (e.g. `0001_accounts.sql`).
The migration runner applies every file whose version exceeds the database's stored version,
each in a transaction, stamping the version after. Inline C++ DDL is retired. Publishing
condenses the chain into a minimal seed set (that tooling is deferred).

**Map registry in world.db (user directive).** Every map is registered in `world.db` with an
internal name and an **active/inactive flag** (admin-togglable; the world server loads and
admits players only to active maps). Initial spawn points live in their **own table** keyed
by map id (a map may carry several indexed points, like the original). Map entry-requirement
data (level gates, etc.) is deferred.

**Character spawn position.** Stored per-character in a `player.db` `character_position`
sub-table (map internal name + x/y + direction). A freshly created character stores a
sentinel position meaning "use the map's initial point", resolved by the world server at
entry (mirrors the original's loc x/y == -1, and fixes its broken fresh-character
default-map case).

**Enter-game handoff = server-to-server pre-validation (user choice).** The client asks the
login server to enter as a chosen character; login verifies credentials AND that the account
owns the character, then asks the world server over a dedicated internal channel to
**preload** that character with a single-use ticket. The world server resolves + validates
the spawn tile against the loaded map, reserves a slot, and replies accept/reject; the login
server relays one clean result to the client (world endpoint + ticket, or a generic "unable
to enter" code). The client then disconnects from login, connects to the world server, and
presents the ticket. Orphaned reservations are reclaimed by a pending-entry TTL (~30s) swept
on the world tick; an explicit cancel frees them immediately on early client drop. The login
server applies its own timeout while waiting on the world server. The world server is
authoritative for the spawn decision.

**Map pipeline - first slice BUILT.** The compiled `.map` format ("HBM1") is implemented: a
shared reader + map repository in `shared/`, and a general `.amd -> .map` converter in
`assetc` (`assetc map <input.amd> <internal_name> <output.map>`). The converter bakes the
attribute byte into named flags (blocked / farm, plus **water** derived from the floor-id
rule - the magic number now lives only in the converter), drops the object plane and teleport
bit into JSON sidecars (`<name>.mapobj.json`, `<name>.maptele.json`), records a provenance
section, and stores every section deflate-compressed via a shared `compression` wrapper over
the vendored stb zlib (zero new deps; compiled with internal linkage so it never clashes with
the client/assetc stb implementations). The header carries an FNV-1a-64 content hash over the
raw planes (for join-time cache verification). Identity is the in-file internal name; the
repository indexes name -> file and treats a duplicate name as fatal; out-of-bounds tiles read
as blocked. The converter self-verifies a full round-trip against the source, gated by
`projects/tools/scripts/map_convert_verify.ps1`. `default.amd` (170x170) is the first map
converted -> `assets/shared/maps/default.map` (283 KB -> 14.2 KB, ~95% smaller, now HBM1 v2 - see
*map tile registry + single tile_id encoding*); the remaining 78 maps are added one at a time
later (the code is general, only default is exercised now). The
earlier "mapinfo.json sidecar" idea was dropped (identity is in the header; spawn points are
authored as world.db seed data).

**Enter-game - BUILT end to end (2026-06-13).** Every phase of the hand-off is implemented
and covered by automated tests: a per-phase script each (map convert/round-trip, .sql
migrations, world boot + spawn validation, world self-test of the reservation logic) plus a
full integration test (`handoff_verify.ps1`) and a client end-to-end test
(`client_enter_verify.ps1`) that drives the real client through account create -> login ->
character create -> enter-game -> world preload/validate/reserve -> client connects to the
world -> single-use ticket claimed -> player spawned at the validated tile, ending with a
screenshot. The character-select Start button drives it; on success the client drops the
login connection, opens a persistent world connection, claims the ticket, and lands on a
minimal in-world screen that renders the spawned character as a real shared entity (via
entity_renderer, NOT the UI doll) centered in the view. The login server's link to the world
is synchronous for now (enter-game is rare and the world is co-located); the async path is
the seam if worlds move off-box.

Known follow-ups, separate from the enter-game logic: (1) full map-tile rendering - DONE (now
BUILT; see *map tile registry + single tile_id encoding*, H1-H3); (2) a player-sprite
layer-offset in the shared entity compositor at certain stand frames (a rendering/asset detail
surfaced on the in-world screen - the test screen validates general player rendering); (3)
save-on-logout position writeback - DONE (see *player position persistence*); duplicate-login
enforcement - still open; (4) login<->world channel auth hardening (shared secret) - still open.

## map tile registry + single tile_id encoding (2026-06-13)

Map tile storage is decoupled from the original sprite load order via a stable **tile
registry** (the same indirection the item system uses for `"full_helm"`-style ids). User
directive: 1:1 faithful `.amd -> .map`, a registry that is the single source of truth, and
a conversion table so converted maps stay true to the source.

- **Tile registry (source of truth), built MAP BY MAP (user directive).** The registry
  (`docs/analysis/map_data/tile_registry.json`) is the persisted, **append-only** source of truth,
  grown one map at a time rather than in a single global sweep. Processing a map enumerates
  its distinct ground tiles - a distinct tile = a unique `(original floor_id, frame)` pair -
  and appends any newly-seen pairs as the next free **`tile_id`** (reusing ids for pairs
  already registered, so tiles dedup across maps). Each entry is
  `tile_id -> { floor_id, frame, pak, sprite, category }`; the `pak`/`sprite` (provenance) is
  resolved from the original load order (a clean-tile band table mirroring `MakeTileSpr`).
  Stability comes from the file being persisted - existing `tile_id`s never move; new maps
  only append. This replaces the 1999 client's hardcoded load-order array with explicit,
  ownable data. (Totals across all 79 maps, now converted: 256 distinct floor sprites, 43,245
  distinct `(floor_id, frame)` pairs registered; `default` alone uses 20 floor ids / 2,131 pairs.)
- **32x32 only; non-32x32 ignored (user directive).** Only frames that are exactly 32x32
  are tiles. A floor cell whose source sprite is not a 32x32 tile - a building/object part
  the original chopped into the floor layer (e.g. the `Tile370-381 / 382-387 / 422-429`
  building paks) - is **ignored**, stored as `tile_id` 0 ("no tile"), and revisited when
  objects are tackled. The clean-tile band table excludes the object/tree/shadow ranges and
  those building paks. (The `Tile462-473 / 474-478 / 479-488 / 523-530 / 531-540` bands are kept
  as active clean tiles, per the band table in `map_convert.cpp`.) `default` has zero ignored cells.
- **Single `tile_id` per tile in the `.map`.** The compiled `.map` stores ONE `tile_id`
  (u16) per tile instead of the original two values (`floor_id` u16 + `floor_frame` u16) -
  lossless via the registry, and **2 bytes smaller per tile**. `u16` suffices (43,245 used
  pairs < 65,536). The attributes plane (blocked/farm/water) is unchanged; water is still
  baked from `floor_id == 19` at conversion time (the converter still sees the source
  floor_id before mapping to `tile_id`).
- **`.amd -> .map` conversion table.** The registry is itself the
  `(floor_id, frame) -> tile_id` table the converter uses. Conversion is provably faithful:
  the round-trip test maps every `.map` `tile_id` back through the registry to
  `(floor_id, frame)` and compares to the source `.amd` tile-for-tile (ignored / `tile_id` 0
  cells excepted, by design).
- **Why a single id + a registry: a RUNTIME per-map GPU atlas (user directive).** The GPU
  only ever holds the **active map's** tiles. On map load the client collects that map's
  distinct `tile_id`s, decodes just the source cells they need, **grid-packs** them (trivial
  - every tile is a uniform 32x32) into one RGBA buffer, and uploads it as a SINGLE texture;
  every visible tile then samples that one texture -> one GPU batch (no multi-batching). On
  map change the atlas is freed and rebuilt. No pre-baked global atlas asset; re-skinning is
  picked up at the next map load. The dense `tile_id` is the atlas cell handle. (`default`'s
  2,131 tiles -> ~8.7 MB atlas vs ~179 MB for a global one.)
- **Re-working tile art is then a pure registry/art job.** The 256 underlying tile sprites
  can be re-skinned or reorganized without touching any map: maps key on stable `tile_id`s,
  the registry binds `tile_id -> (sprite, frame)`, and only the art binding (and the atlas)
  changes. Maps never break; `tile_id`s never move.

**H1 BUILT (2026-06-13).** The shared `tile_registry` module (append-only load/save +
`(floor_id,frame)<->tile_id` lookup, `category` field) and the registry-driven `.amd -> .map`
converter are done; the `.map` format is now HBM1 v2 (single `tile_id` plane). `default` is
converted map-by-map: 28,900 tiles, 2,131 registered, 0 ignored, round-trips tile-for-tile,
283 KB -> 14.2 KB (95% smaller). Gated by `projects/tools/scripts/map_convert_verify.ps1`.

**Full map set converted - BUILT (2026-06-14).** All **79** original maps
(`original/Files/MAPDATA/*.amd`) are now converted to `.map` + sidecars in one batch via
`projects/tools/scripts/map_convert_all.ps1`, which follows the exact same per-map path as the first
`default` conversion - `assetc map <amd> <internal_name> <out.map> <registry> <tiles_dir>` with the
built-in round-trip verification - over the whole set in deterministic order, growing the single
append-only registry (`default`'s `tile_id`s did not move). **Internal name = the `.amd` stem
lower-cased** (the original capitalisation is stylistic; the lowercase name is the in-file identity and
the `.map` filename, e.g. `Abaddon.amd -> abaddon.map`, `CmdHall_1.amd -> cmdhall_1.map`). Result:
**79/79 round-trip-verified, 0 failures**; the registry grew from `default`'s 2,131 tiles to **43,245**
(256 distinct floor sprites); all `.map` files total **~1.3 MB** (vs ~31 MB of source `.amd`).
**14,556** floor cells across 8 maps are non-32x32 building/object parts stored as `tile_id` 0 (ignored
by design, revisited with objects) - the town maps have a few (`aresden` 54, `elvine` 48), the
battle/arena maps many (`btfield` 4934, `fightzone8` 3092, `huntzone1` 1868); most maps have zero. The
**52,240** object tiles and **838** teleport tiles went to the per-map `*.mapobj.json` /
`*.maptele.json` sidecars. Largest map: `middleland` 524x524.

The pipeline is complete and the maps are usable:
- **`tiles.pak` is rebuilt as part of the conversion pipeline** - `map_convert_all.ps1` always runs
  `assetc tiles` after converting, so the runtime tile art covers every registered tile, not just the
  first map's. It now holds all **43,245** tiles in **44** sheets, **~121 MB** (each re-verified 32x32 +
  opaque). This is a large binary that intersects the open assets-tracking (LFS vs untracked) decision.
  Verified a non-`default` map renders from it: `aresden` builds a 6,925-tile per-map atlas and draws the
  town (`ingame-test:aresden`).
- **Every map is registered ACTIVE in `world.db` with its initial spawn points** - migration
  `assets/server/db/world/0003_seed_all_maps.sql`, generated by `projects/tools/scripts/gen_map_seed.ps1`. The
  spawn points are **parsed from the original 1999 per-map configs** (`original/Files/MAPDATA/<map>.txt`,
  `initial-point = <index> <x> <y>`): **98** points across the 78 non-`default` maps (some carry several
  indexed points, like the original) plus `default`'s from v2, so every map has at least one initial
  spawn. The originals carry no facing, so direction defaults to south (4), the entity default. Verified:
  the world boots with **79 active map(s)** loaded and the starting spawn valid (`world_boot_verify.ps1`).

Remaining per-map content (not blocking): map **entry requirements** (level gates), day/night, BGM zone,
and mob generators from the per-map `.txt` are still unported. The object layer IS imported and rendered -
objects now live in the `world.db` `gameobjects` table and stream to the client (see *game objects in
world.db + client/server asset split*); the teleport layer (`.maptele.json`) is still unported.

**H2 BUILT (2026-06-13).** Runtime tile art is one compact pak (`assets/client/sprites/tiles.pak`)
built from the registry by `assetc tiles <registry> <out.pak> [tiles_dir]`: exactly the
registered tiles, in `tile_id` order, each a 32x32 **opaque** cell (no colorkey - tiles are
solid ground), split across sprites of at most `tiles_per_sheet` (= 1000, the pak frame cap)
and grid-packed. A `tile_id` resolves to its `(sprite, frame)` cell arithmetically via
`hb::shared::game::tile_sheet_cell_of` (shared by the tool and the client, in `tile_registry.h`)
- no extra table. Chosen over an opaque 1:1 copy of whole source paks because that shipped the
non-tile cells we explicitly ignore (~32 MB vs ~6.6 MB; e.g. `maptiles4` carried ~3 MB to
deliver just 36 tiles). `default`: 2,131 tiles across 3 sheets, 6.6 MB (smaller than the 8.7 MB of
raw tile pixels, thanks to PNG), every `tile_id` verified to round-trip to a 32x32, fully
opaque, pixel-identical cell. Gated by `projects/tools/scripts/tile_art_verify.ps1`.

**H3 BUILT (2026-06-13).** The client draws the ground. `tile_atlas` (client) builds the per-map
GPU atlas: from `assets/client/sprites/tiles.pak` and the distinct `tile_id`s a map uses, it decodes
just those 32x32 cells (via `tile_sheet_cell_of`) and packs them into ONE texture uploaded once
(`default`: 2,131 tiles -> a single 1504x1472 / ~8.4 MB texture). `in_game_screen` loads the
`.map` locally on spawn (the static tile layout is a client asset; the server stays authoritative
for positions) and each frame draws the ground in a **circular radius of 14 tiles** around the
player, the player's own tile centered on the foot anchor. Per the user's clarification the
radius is a RENDER margin, not a visible edge: 14 tiles reaches past every screen corner (~12.7
tiles), so the whole view is always covered and the drawn boundary stays off-screen - headroom for
multi-tile objects and smooth scrolling. No edge fade/cutoff is needed (the boundary is never
seen). A missing map or tile pak is non-fatal (player still drawn, no ground). Verified by
`projects/tools/scripts/client_enter_verify.ps1`: the enter-world run lands the character standing
on `default`'s town ground (screenshot `build/screenshots/enter_world.png`). Movement, the camera,
objects, and other entities are later slices.

**H3 debug diagnostics (DEF_CLAUDE_TESTING only).** Three debug aids on the in-world screen, all
debug-build only: a tile-seam grid + player-tile outline (toggle `g`, default on); a top-left perf
overlay showing the frame rate (current / average / 1% low, refreshed once per second over a rolling
frame-time window so the readout is stable), the real per-frame *draw* time measured inside `render()`
(uncapped by vsync, so it reflects true cost), and the tile-draw count; and a whole-map overview
(toggle `v`, default off) that scales the entire map to fit via a new debug-only renderer
`set_render_scale` (SDL_SetRenderScale) and draws every tile - the worst case. Perf finding on
`default` (170x170): normal radial play draws 613 tiles in ~0.32 ms; the whole map is 28,900 tiles
in ~15.6 ms (~0.54 us/tile, ~47x tiles -> ~49x time, i.e. linear in unbatched draw calls). So the
radial viewport has ~50x headroom, and the whole-map worst case nearly fills a 60 Hz frame - a flag
that batching would matter only if a single frame ever needs to draw on that scale (it does not).

**Minimap (REBUILT 2026-06-15; supersedes the 2026-06-14 runtime-bake design).** A player-centered,
zoomable corner minimap backed by **pre-baked per-map LOD pyramid paks** - the runtime no longer bakes
anything. The earlier design box-averaged a coarse overview from the tile atlas incrementally at map
entry; once the maps were composited offline (the missing-terrain fix exposed the full ground) that
whole machinery was deleted and replaced with a thin pak viewer.

- **Per-map pyramid pak (assetc `minimap` -> `minimap-pak`).** `assetc minimap` composites each map's
  ground + streamed objects to a 16 px/tile PNG (`build/minimaps`, inspection only); `assetc minimap-pak`
  turns each into a **4-level LOD pyramid pak** at `assets/client/sprites/minimaps/<map>.pak`. The
  **finest level is fitted by DIMENSION to 2096 px** (the larger side), NOT by px/tile - a px/tile cap
  shrinks small maps into uselessness, whereas a dimension cap lets big maps land near 4 px/tile
  (middleland 8384 -> 2096) while small maps keep proportionally more detail (a base already under the
  cap is left alone; the only upscales are a couple of maps ~9% under). The other three levels are
  2096/2, /4, and **the whole map at the 170 px widget size** (full zoom-out). Each level is one whole
  image (a pak sprite); **NO chunk grid** - chunking stored as frames into one image gives no streaming
  benefit (you still upload the whole level), and a true tile quadtree blows the pak's 1000-frame cap on
  the big maps (middleland's finest would be 64x64 = 4096 tiles). Real per-tile streaming is deferred to
  the future full-screen pan/zoom view, which will re-bake the base as separate tile images.
- **Runtime is a thin LOD viewer (`minimap.h/.cpp`), no bake.** `load` decodes the three minimap levels
  (1048/524/170 for a 2096-finest map; sprite 0, the full-view level, is skipped - the corner widget
  never needs it) to GPU textures. `draw` blits a **clamped source sub-rect** of the chosen level
  (sliding source, never chunks; the source is clamped to the level bounds because `draw_scaled` does
  not clamp). Three zoom modes - **+/- keys** (and the wheel over the widget) cycle them: zoomed-in
  (finest level, a widget-size window), mid, and full-out (the whole-map level). The **player marker
  stays centered and the view slides under it**, sliding to the player's real spot only at map edges
  (where the window clamps) and re-centering fluidly when the player moves back in - one clamped window
  expresses all of that. A map with **no pak (an interior) loads empty and the widget is hidden entirely**
  - `draw` is a true no-op (not even the framed box), and the input hit-tests gate on `is_empty()` so that
  corner is just part of the world: the wheel/+/- do not zoom and a click there walks the player as normal.
- **Why 4 levels / 2096 finest / dimension cap:** the finest level doubles as the source for the future
  full-screen pan/zoom map (user-confirmed 4 px/tile is acceptable for middleland, the biggest map);
  the corner widget itself only uses the three coarser levels. The full set is large (~663 MB across 47
  maps, dominated by the 2096 full-view levels) - **tracked/committed** (`assets/client/sprites/minimaps/`,
  per the user decision; regenerable from the maps if ever needed), shipped to `run/client` by the normal
  client deploy (those run-side copies ARE gitignored). Verified on `default` (full / mid / max-zoom
  captures) and the end-to-end client enter; only the 47 exterior maps have paks (interiors degrade to no
  minimap).

**Objects - world objects (IN PROGRESS, 2026-06-14).** The map object layer (the `.amd` object
ids/frames, split to the `<name>.mapobj.json` sidecars at conversion) gets the SAME treatment as
tiles: an append-only **object registry** (stable source of truth), objects referenced by a stable
**display id** decoupled from the original `object_id` load order (mirroring the item system); a
compact **objects.pak** (the tile-pak analog); the server **streams** objects to clients in their
AOI; the client renders them. Phased O1-O5.

**Crucial finding:** objects are NOT a separate sprite space - in the original, `object_id` indexes
the SAME `m_pTileSpr[1000]` array `floor_id` does (one `MakeTileSpr` load order, Game.cpp 3482-3532).
So the object->(pak,sprite) table IS the tile band table, just without the 32x32 floor filter and
with the tree/object/building bands the floor path drops; `sprite = object_id - band.base`.

**Decisions (user, 2026-06-14):** (1) **Shadows excluded** - the maps never place shadow ids (the
original derived tree shadows at draw time at id+50, plus a tiny per-id projected-shadow case); the
object band table omits TreeShadows (base 150) and the structures1 shadow slots (51/55), so nothing
shadow is registered, packed or streamed. (2) **Ground decals included** - the dominant low ids
6/7/9 (grass/flowers/decals, ~80% of placements) stream as normal objects. (3) **Animated objects
deferred** - v1 is static keyed (colorkey->alpha) sprites; the additive/animated class (fires, lit
windows) is a later slice.

**O1 BUILT - object registry + translation table.** Shared `object_registry`
(`shared/game/object_registry.{h,cpp}`): append-only, keyed on (object_id, frame) -> a dense stable
`display_id`, each entry recording source pak/sprite + per-frame width/height/pivot + category
(objects are variable-size and pivoted, unlike uniform 32x32 tiles, so size/pivot are persisted;
`object_sheet_cell_of` gives the runtime (sheet, frame) by the same arithmetic tiles use,
`objects_per_sheet`=256). The `assetc objreg` command (`object_build.cpp`) scans every
`<name>.mapobj.json`, resolves each (object_id, frame) via the object band table (full load order
minus shadows; last band wins on overlap), reads the cell size/pivot from the source pak, and grows
the registry - the translation table from raw 1999 object ids to display ids (raw sidecars left
untouched as provenance). On all 79 maps: 53,110 placements -> **1,462 distinct objects** registered
(object 573, decal 424, building 423, tree 42). 69 placements are unresolved and drawn as nothing,
faithful to the original's null guard (out-of-range tree frames + a few building ids). Degenerate
frames are skipped: some building pak frames store a **negative** width/height (e.g. Tile382-387
sprite 0 frame 0 = height -382) that rolls over to ~65000 read unsigned - read signed and skipped
(these 5 ids = 21 placements total). `docs/analysis/map_data/object_registry.json` is the persisted table.

**O2 BUILT - objects.pak + screenshot test.** `assetc objects` (`main.cpp`, the analog of `assetc
tiles`) bakes every registered object into one compact pak in display_id order: each a variable-size
cell cropped at the source frame rect, the per-sheet **colorkey (first pixel) baked to alpha 0** (the
'keyed' class - the original's PutSpriteFast rule; RGB kept under), carrying the source pivot, shelf-
packed (`pack_sheet`) into sprites of `objects_per_sheet`=256 so `object_sheet_cell_of` resolves each.
It self-verifies every display_id round-trips to a cell of the right size + pivot + pixel-identical
bake. Result: 1,462 objects in 6 sheets -> `assets/client/sprites/objects.pak` (~17 MB). **Automated
screenshot test** (`object_gallery_verify.ps1` + a DEF_CLAUDE_TESTING `objects-test:<category>`
gallery screen): renders each object class on a magenta backdrop so the keyed transparency is obvious.
Verified visually - trees, buildings, props and decals all render with correct transparency + pivots
(a few low-id ground decals are solid opaque patches; per-pak colorkey tuning from
`reference/pak_editor_settings` is a later refinement).

**O5 in-world render - BUILT (server-streamed).** `in_game_screen` loads objects.pak once (the object
ART) and fills `m_map_objects` purely from the server's `object_appeared` / `object_vanished` stream -
the client NEVER loads object placements from files. (The earlier client-local feed that read
`.mapobj.json` was removed once O3/O4 landed; the client deployment carries NO `.mapobj.json`,
`.maptele.json`, `object_registry.json`, or db migrations - those are server / asset-pipeline data.
The per-side `deploy_assets` split now keeps `run/client` clean BY CONSTRUCTION - see *game objects in
world.db + client/server asset split* - so the client tree holds just `.map` tiles + the art paks +
fonts/lang.) Objects draw through the camera in a circular radius of
**1.5x the tile render radius (21 tiles vs the ground's 14)** - a large object (tall tree, building)
whose anchor tile is past the ground edge can still overhang far into view, so it is drawn before its
anchor enters the tile radius, otherwise it blips in as the player nears (user directive). Each draws
at the **same tile anchor the original used** plus the sprite's own per-frame pivot, with alpha, in a
painter's depth split by the player's row (objects on/behind the
player drawn before it, the rest after). The whole objects.pak (6 sheets, ~44 MB GPU) is resident -
no per-map atlas needed (objects.pak is small, unlike the 121 MB tiles). **Anchor (from the original
source):** the floor and the object share the anchor - `DrawBackground` draws the 32x32 floor at
`ix-16` (then blits with a `+sModX/+sModY` source offset) and `DrawObjects` draws the object at
`ix-16`, so both resolve to the floor tile's top-left; the object's pak pivot then positions it. In
our coords that is `origin + tile*32` (the floor tile's top-left, the same point draw_map uses) - no
extra offset. (A first cut wrongly subtracted another half-tile and floated objects onto the 4-tile
corner; corrected.) Verified in-world: `ingame-test:aresden` (1,938 objects) and
`ingame-test:middleland` (14,808 objects) render the world's trees/buildings/props correctly seated
on the ground (screenshots in `build/screenshots`).

**O3 + O4 BUILT - server-streamed objects (world.db-backed since 2026-06-14).** The world server
OWNS and STREAMS map objects. **O3 (server load):** `map_service` loads each active map's objects at
boot with a single `SELECT object_id, x_pos, y_pos FROM gameobjects WHERE map = <name>` against
`world.db` - the stored `object_id` IS the single store id (streamed verbatim as the display_id);
each gets a server instance id from a high `map_object_id_base` = 0x40000000 (so object ids never
collide with the low entity ids; the client keys both streams by one uint32). NO sidecar and NO
object registry is read anywhere in the running server. Verified counts: default 868, 2ndmiddle
1,957, middleland 14,808. (See *game objects in world.db + asset split* below for the full pipeline.)
**O4 (streaming):** new protocol `object_appeared` (0x0086: object_id, display_id, x, y) and
`object_vanished` (0x0087) - objects never move so there is NO object_moved. `world_runtime` keeps a
per-session `known_object_ids` set parallel to the entity `known_ids`; `stream_objects` reconciles it
against the objects in the player's AOI (`object_aoi_radius_tiles` = 30, past the client's object
render radius at the locked 1.25x zoom - see *camera zoom*), called on enter (`announce_enter`) and
after each accepted step (`broadcast_move`).
The interest CENTER is the player's own authoritative tile (anti-maphack, same as entities).
**Client:** the networked path no longer loads objects locally (that is gated to the server-less
`ingame-test` harness only); `m_map_objects` is filled by `object_appeared` and drained by
`object_vanished`, keyed by server object id, then drawn by the existing render. **Verified end to
end** by `client_enter_verify`: a real client entered the world and rendered the spawn's objects -
and because the networked client never loads objects locally, every object on screen was streamed by
the server.

**Remaining (refinements, not blocking):** a server-side spatial bucket index (the AOI query is a
linear scan for now); full Y-sort of objects against all entities (currently a player-row split);
per-pak colorkey tuning for a few solid decals; animated/additive objects (deferred from v1).

## game objects in world.db + client/server asset split (2026-06-14)

Two linked user directives landed together.

**(1) Game objects are world.db rows, modeled exactly like map tiles.** Static world objects moved
from the per-map `<name>.mapobj.json` sidecars (read at server boot) into a `world.db` table
`gameobjects(id, object_id, map, x_pos, y_pos)` (migration `0004_gameobjects.sql`, index on `map`).
The `object_id` column holds the SINGLE stable store id - the same id the object registry calls
`display_id` - which addresses `objects.pak` by pure arithmetic (`object_sheet_cell_of`), exactly as
a tile's single `tile_id` addresses the tile atlas. The original sprite band id + frame are
ERADICATED at runtime: they exist only in the build pipeline (the sidecars + `object_registry`) to
MINT the store id, and die before the database, just as the original `(floor_id, floor_frame)` pair
dies in the tile converter. The server `SELECT`s rows per active map and streams the id; the client
renders by the id alone - no registry, no pak traversal, no object file on disk on either side. Seed
`0005_seed_gameobjects.sql` (53,041 rows across 39 maps) is generated by
`projects/tools/scripts/gen_gameobjects_seed.ps1` from the sidecars + registry (dropping the same
shadows/degenerate frames the object build drops). This is the `map_objects`-table follow-up the
DB-roles decision flagged - now built and verified end to end (counts match the old sidecar load
exactly; a client with zero object data on disk renders the streamed objects).

**(2) `assets/` is split for 100% client/server separation; the two share only compiled code.**
- `assets/client/` - fonts, sprites (paks), music, sounds, items.json, lang.json (deploys to run/client)
- `assets/server/db/` - the versioned `.sql` migrations, player + world (deploys to run/server)
- `assets/shared/maps/` - the compiled `.map` tiles ONLY; the one thing both sides need, each
  deploying its OWN copy
- pipeline/analysis intermediates (`*.mapobj.json`, `*.maptele.json`, `object_registry.json`,
  `tile_registry.json`) moved OUT of `assets/` to `docs/analysis/map_data/` - build inputs that
  regenerate the paks + seeds, NEVER deployed.

Deploy is automatic + idempotent via `projects/tools/scripts/deploy_assets.ps1 -Side <client|server>
-Dest <dir>`, run by the client/server MSBuild targets after every build (and by the verify scripts to
stage throwaway run dirs). A run dir receives exactly one side's assets plus its own `.map` copy; the
maps copy is filtered to `*.map`, a hard invariant that no pipeline file can ever ride into a run dir.
The servers' `assets_dir` default is now `.` (they read `./db/<key>` migrations and `./maps` from their
own run folder, never the client's tree); the client resolves its root to `run/client` (the deployed
merged client tree). This eradicates BY CONSTRUCTION the long-standing leak of server/pipeline data
into the client install (the old client build mirrored all of `assets/` into run/client).

**Player movement design (DECIDED 2026-06-14; analysis in docs/analysis/movement.md).** Faithful to the
1999 model but smooth. Settled choices:
- **Server stays per-step authoritative** with per-tile ownership (replicate the original `m_sOwner`):
  validates one 1-tile step at a time against its own stored position; the client's pathfinder is only a
  CLIENT-SIDE PLANNER that produces the step stream - the server never sees a path.
- **Client-side A\* pathfinding** (octile heuristic, 8-connected, integer 10/14 costs) with a node-budget
  cap. **Path-to-nearest-reachable:** if the clicked tile is unreachable/blocked, return the path to the
  closest explored tile to the goal (lowest h in the closed set) and stop there - never reject outright.
  A\* routes AROUND dynamic obstacles (objects/entities fed into its blocked set); this is the explicit
  fix for the old greedy-stepping bug (got stuck when the direct step was blocked).
- **Walkability = in-bounds AND not blocked AND NOT WATER.** *Deviation from the original*, which did not
  block water server-side; we block it (maps generally border water anyway). Both pathing and movement
  treat water as impassable.
- **Corner-cutting: FAITHFUL** - diagonal moves do not check the two orthogonal corner tiles (matches the
  original; allows cutting past wall corners).
- **Optimistic prediction** with the original's in-flight window (<=6 commands, re-issue at 5). On REJECT:
  snap predicted->server-confirmed tile, learn the blocking tile, re-path. **Snap (do not lerp) when the
  position delta is > 1 tile** (teleport/warp and reject snap-back).
- **Re-path triggers (all three):** (1) PROACTIVE - re-validate the remaining path against known occupancy
  each step and re-path before ever requesting a tile we know is blocked; (2) REACTIVE - on a server
  REJECT for an obstacle we did not know about; (3) PERIODIC - while the mouse is held, re-path ~every 1 s
  for continuous movement + map scroll toward the cursor.
- **Re-path optimization (prefix reuse):** do NOT recompute from scratch each periodic tick. (a) If the
  goal is unchanged and the remaining path is still valid, skip the re-path entirely (just keep
  following). (b) For continuous mouse-held movement (a direction/cursor-offset chase, so the goal keeps
  extending in the same direction), keep the still-valid remaining prefix and run A\* only from its tail
  to the new goal, then splice. (c) ALWAYS cheaply re-validate the reused prefix against current occupancy
  first (O(path length)) - on the first now-blocked tile, full re-path from there (preserves obstacle
  avoidance). (d) Dog-leg guard: only splice when the new goal is "ahead" of the old path end (within a
  small cone/distance); otherwise full re-path. Debug build asserts spliced-path == full-recompute to
  catch dog-legs/staleness. Formal incremental replanners (D\* Lite / LPA\*) are noted but rejected as
  overkill at our scale (a full A\* to a nearby goal is already sub-ms).
- **Smooth presentation** (replacing the original's 4px/frame quantized slide): logical tile = destination
  immediately (tile-true logic), render position = `lerp(from_tile, to_tile, move_progress)` driven by the
  action clock + `interpolation_alpha`, sampled every display frame; animation FRAME stays quantized to
  the authentic period; camera centers on the interpolated player position. Target cadence 0.544 s/tile
  walk, 0.304 s/tile run (already encoded in `entity_action.h`).
- **Debug path visualization (DEF_CLAUDE_TESTING):** planned path = light green, tile currently sliding
  into = darker green, requested-but-unconfirmed (predicted in-flight) = light red, server-confirmed =
  yellow. Lets us watch the predict->request->confirm pipeline per step.
- **TODO - deferred until multi-entity exists (do not forget):** the dynamic tile-claim / occupancy race
  layer (server occupancy broadcasts feeding the client's dynamic blocked set; full contention handling -
  two movers one tile, stale occupancy, swap/follow stalls) can only be EXERCISED once remote entities +
  server occupancy broadcasts exist (later movement phase). The model is designed now and the client/
  server hooks will be SCAFFOLDED with TODO markers; the first movement milestone is single-player over
  the static map (pathfind + walk + debug viz). Flagged here so the race layer is not forgotten.

**Camera (DECIDED 2026-06-14).** A single client-side `camera` object owns the **view origin** and the
**world<->screen transform** (`world_to_screen`/`screen_to_world`, centralizing what is currently inline
in `in_game_screen::draw_map`); it has a **follow target** that is normally the local player but can
attach to ANY entity or a free position (`follow(entity&)` / `set_free_position(...)`), with eased
follow + a snap-not-lerp guard on >1-tile jumps. A camera is a VIEWER, not a per-entity property (no
camera-per-entity). The camera dictates **client rendering** always; it dictates **server streaming**
only for trusted roles - see below.

**Area-of-interest / entity streaming (DECIDED 2026-06-14).** The server keeps a per-connection
**interest center** that drives which entities/objects it streams. For normal players it is **locked to
the player's authoritative character position** (anti-maphack; a client-controlled streaming region
would be a wallhack). For **flagged admin/developer accounts** the interest center may be opened up to
follow an arbitrary camera position/entity (server-gated by role). The client camera free-looks only
within the margin already streamed. Scaffold the role-gated hook now; the observer mode lands with admin
tooling.

**Shared pathfinding (DECIDED 2026-06-14).** A\* lives in `shared/game` (octile, 8-connected, faithful
corner-cutting, path-to-nearest-reachable, node-budget cap), parameterized by an injected **passability
provider** so the server feeds authoritative tile-occupancy and the client feeds static map + known
broadcasts - same algorithm, different data. A shared greedy `next_step_toward` helper sits alongside it.
The move-state machine is already shared (`entity`). (The 1999 original used different code per side;
we share for client/server consistency.)

**NPC AI (DECIDED 2026-06-14): full pathfinding, NOT dumb** (overrides the 1999 greedy-step model;
entities are not dumb). Server-authoritative, data-driven per NPC type/spawn in `world.db`. Params:
spawn point, spawn range, wander range, aggro range, chase-from-spawn (leash) range, move speed/cooldown,
targeting rules, dev-defined waypoint route (later). Behavior state machine (server): idle-wander (random
A\* paths within wander range of spawn) -> acquire target (nearest valid hostile in aggro range) -> chase
(full A\* toward the target, throttled/cached re-path) -> leash/return (drop target + path back to spawn
when the target exceeds chase range or the NPC strays too far) -> waypoint patrol (later). Targeting
system: acquire/hold a target now; the full threat/aggro table arrives with combat. Scales to ~2k smart
NPCs/map via the shared pathfinder + perf techniques: cached/throttled re-path (path-once-follow-many,
re-path only on block or interval), capped A\*, per-tick time-slice of A\* queries, and dormancy culling
(only NPCs near a player tick their AI). This is the Phase 7 NPC-AI track, built on the movement
foundation (Phases 0-6).

**Movement - BUILT (P0-P7).** The phased plan (Part A P0-P3, Part B P4, Part C P5, Part D P6-P7)
is complete and verified - solo phases via the DEF_CLAUDE_TESTING `ingame-test:` harness
(`autowalk` / `autorun` / `pathto`), networked phases via the server harness
(`move_protocol_verify.ps1`, `move_two_clients_verify.ps1`, `move_npc_verify.ps1`). Current state,
by layer:

- **Interpolation + tile-true logic.** The main loop computes `interpolation_alpha` and plumbs it to
  screens via `screen_context`; sim-tick constants live in `screen.h` (one source of truth). A move
  sets the destination tile immediately (tile-true); the slide is render-only.
- **Direction + entity slide** (`shared/game/direction.h`, `entity`): 8-way enum (0-7 clockwise,
  south=4 default facing), `direction_delta` / `direction_from_delta` / cardinal-biased
  `direction_to`; `entity` has `start_move` / `slide_to` / `is_moving` / `move_progress` + a slide
  origin (`from_tile_x/y`). (The old `direction()` getter was renamed `facing()`.)
- **Camera** (`projects/client/camera.{h,cpp}`) owns the world<->screen transform (`origin_x/y` for
  seam-free tile blits, `to_screen` / `to_world`) and the follow target (`follow(entity&)` /
  `set_free_position` / `pan_free`). FEEL (user, authentic): follow is **hard-lock** - the player
  stays dead-center while the world slides; the eased follow + a >1.5-tile snap guard are retained
  ONLY for the detached debug free-cam (`c` toggles, arrows pan, DEF_CLAUDE_TESTING). The shared
  `entity_render_center` keeps camera and entity draw in agreement and returns the tile position
  directly when not moving (the stop-backtrack fix - previously a stop re-slid a tile over the stand
  clock, a visible bounce).
- **Shared A\* pathfinding** (`shared/game/pathfinding.{h,cpp}`): an injected `passability` oracle +
  `find_path` (8-connected, octile heuristic, integer 10/14 costs, FAITHFUL corner-cutting,
  node-budget cap, path-to-nearest when the goal is unreachable) + greedy `next_step_toward`.
  **Walkability = in-bounds AND not blocked AND NOT water** - a deliberate deviation from the original
  (which did not block water). A shared `map_data::is_passable` is used identically by the client
  pathfinder/prediction and the server validation, so reachability can never disagree.
- **Controls.** Left-click -> A\* path -> walk one tile per slide; left-hold re-paths toward the
  cursor each ~1s (skips when the goal tile is unchanged; the prefix-splice optimization is still
  deferred); proactive re-validate re-paths when the next tile turns unwalkable. **Authentic
  right-click:** the right button does NOT turn the character mid-move - while moving, a held right
  button STOPS the walk at the next tile boundary (a held left button cannot override the stop);
  facing changes only at rest (then right-click/hold turns to face the cursor, cardinal-biased,
  ~100ms throttle). **Running** (original hotkeys): HOLD SHIFT runs, CTRL+R toggles; the effective run
  state is sampled only when a step starts (no sub-tile toggle); SHIFT is polled each frame
  (`window::current_modifiers` -> `game::set_input_modifiers` -> `screen_context`). Run uses
  `entity_action::run` (0.304 s/tile) vs walk_peace (0.544). Debug path overlay (`p`): planned tiles
  light green, the tile being entered darker green.
- **Networked, server-authoritative (P5).** Protocol: `move_request` (sequence, from, to, direction,
  running), `move_confirm`, `move_reject` (snap-back to the authoritative tile/facing).
  `world_runtime::handle_move` validates origin-matches-authoritative, single-tile adjacency,
  facing-matches-delta, destination passable, an anti-speedhack floor (0.18 s, below the run cadence),
  and tile occupancy, then confirms or rejects with its tile. The client predicts optimistically, caps
  unconfirmed steps at 6 (the in-flight window), retires on confirm, and on reject SNAPS (not lerps) to
  the authoritative tile. (Networked tests must run in REAL TIME, not `--frames`, or the
  faster-than-wall-clock sim trips the anti-speedhack floor.)
- **Remote entities + AOI + tile-claim (P6).** Protocol: `entity_appeared` / `entity_moved` /
  `entity_vanished`. The server keeps a per-connection interest set; the interest CENTER is locked to
  the player's own authoritative position (anti-maphack; a role-gated open center for admin/observer is
  the documented future hook) with a 20-tile Chebyshev radius (past the 14-tile client render margin).
  `broadcast_move` reconciles other sessions per accepted step; tile-claim rejects a step onto a tile
  another entity occupies (first mover wins). The client drives remote entities through the same
  move-state machine (`slide_to`), so they slide as smoothly as the local player. (P6 implemented the
  tile-claim + broadcast hooks; the two-mover collision branch is code-verified but not independently
  integration-tested - a deterministic headless race is impractical.)
- **Server NPC AI (P7, server-only)** (`projects/server/npc.h` + `world_runtime`): NPCs broadcast
  through the same entity messages clients already render. State machine: WANDER (random reachable tile
  within `wander_radius` via shared A\*) -> acquire nearest player in `aggro_radius` -> CHASE (re-path
  each ~0.5 s decision) -> RETURNING (target lost / leashed beyond `leash_radius` / strayed too far ->
  A\* back to spawn). Scales via dormancy culling (only NPCs near a player think), throttled re-path,
  and the node-capped A\*. Generalized `tile_occupied` covers players AND npcs; `stream_to` reconciles
  any subject into a client's interest set.
- **Animation clock.** `entity` carries two clocks: `m_action_elapsed` (per-step slide) and a
  CONTINUOUS `m_anim_elapsed` that advances every tick and resets only on a genuine action change
  (guard `next != m_action || !timing_of(next).loops`). `animation_step()` reads the continuous clock;
  `move_progress()` reads the per-step one. This removed a per-tile-seam frame-0 re-hold (a run hitch).
  Purely cosmetic and shared (the server never calls `animation_step`).

**Movement - current caveats / follow-ups (not blocking).** NPC spawning is **currently DISABLED**
(the `spawn_npcs()` call in `world_runtime::run` is commented out) to focus on single-player feel -
the AI is intact and re-enables in one line. Before NPCs / other players return, fix the **stopped
remote entity** that keeps looping its walk animation (the entity stream has no "stopped" signal yet).
Other follow-ups: data-driven NPC authoring in `world.db` + dev waypoint routes; the full tile-claim
contention integration test; the re-path prefix-splice optimization; NPC crowd spacing (combat-era);
running/stamina. Asset note (not a movement bug): a prone "fallen figure" near `default`'s spawn is
GROUND-TILE DECORATION baked into the converted map art (several are scattered across `default`),
tracked as a tile-art question for later.

**Player position persistence (2026-06-14, user).** Previously a character's position was only ever READ
(at preload) and never written, so logging out discarded all movement. The world server now writes a
session's authoritative position - `character_position` row (map_name, x, y, direction keyed by
character_id) - via `save_player(session)`: (1) on disconnect/logout, in `service_clients` right before
the session is erased (covers clean logout AND dropped connections); (2) periodically every
`world_save_interval_seconds` = 240s (a crash/power-loss safety net; `save_all_players` flushes every
entered session); (3) on clean shutdown (flush all before clearing sessions). `save_player` snapshots
the live `session.entity` and persists the durable fields; as the entity gains stats/HP/inventory those
persist from the same point (the "snapshot the whole instance, save what's necessary" intent). Verified
end-to-end against the live server: a character at (134,37) walked 8 east and logged out -> stored
position became (142,37) -> re-entering spawned at (142,37). Note: this also resolves a brand-new
character's (-1,-1) "use initial spawn" sentinel into the real resolved tile on its first logout.

**Teleportation (BUILT 2026-06-15; arrive-lock + fade added 2026-06-15, user).** Teleport tiles warp a
player across (or within) maps. Design:
- **Server-authoritative, players only.** The teleport decision lives entirely in `handle_move`, which
  only player sessions run - NPCs never call it, so no entity except a player can ever teleport (a
  hard structural guarantee, not a runtime check). `teleport_at(map, x, y)` resolves the tile; a
  per-teleport `teleport_allowed()` hook (always true today) is the single future gate for level/quest
  requirements. `perform_warp` resolves the destination (`-1,-1` -> the dest map's initial point), drops
  the player from the old map's observers, switches map + snaps, resets all interest sets, tells the
  client to load the new map, re-streams the new area of interest, and persists.
- **Arrive-lock (deferred warp).** The server places the player on the destination tile *instantly* on
  move-accept, but the client *slides* over the step's render duration. Warping the instant the step is
  accepted would teleport the player while it still looks half a tile back. So stepping onto a teleport
  tile now only ARMS the teleport: the step itself confirms (the client slides fully onto the tile) and
  the warp is deferred to `accept_time + action_duration_seconds(slide_action)` (0.544s walk / 0.304s
  run - the exact client slide length). `resolve_pending_teleports` (run each tick before
  `service_clients`, so the warp + new-map streams flush in the same tick) fires it once that time
  passes. While armed the player is **locked**: `handle_move` rejects every move (snap-back) until the
  teleport resolves or is refused. A refused teleport clears the lock and logs once per source tile.
- **Client fade transition (<=500ms).** The client never warps on its own; it reacts to the server's
  warp message. On arrival it plays a fade: `begin_warp` starts a fade to black (0.25s), the map swap
  (`apply_warp`) runs at full black so the swap is hidden, then a fade back in (0.25s) - 500ms total, a
  black overlay drawn over everything including the UI. Input/movement is locked for the whole fade
  (the movement blocks and click-to-move gate on the fade state). The queued path is cleared both when
  the fade begins AND the moment the client predicts a step onto a tile it knows is a teleport (the
  client renders teleport tiles already), so the player comes to rest on the tile with no rejected
  extra step or snap-back jitter before the fade.
- **Stream-ordering: drop old-map state at ARRIVAL, not at the swap.** The server streams the new map's
  AOI (objects, teleport tiles, entities) in the SAME tick as the warp message, right after it - so those
  appeared-messages reach the client DURING the fade-out, before the deferred map swap. The client
  therefore clears its streamed sets in `begin_warp` (when the warp arrives), NOT in `apply_warp` (the
  midpoint swap): clearing at the swap wiped the streams that had already arrived, leaving the destination
  bare until the player walked out of and back into range (the server, having reset its own known-id sets
  on warp, never re-sent them). `load_map_objects` only (re)loads the object ART now and no longer clears
  placements; the placement/teleport/entity reset is owned by the spawn/warp reset path.

## display scaling, upscaling, and the graphics settings object (DECIDED 2026-06-15)

How the true-640x480 logical view (see *rendering & engine direction*) reaches modern displays.
Resolves the long-open "aspect-ratio policy deferred" item. SDL is 3.4.10 (vendored); every API
below was verified present in `external/sdl3/include/SDL3` - no GPU-backend switch, no custom
shaders. BUILT 2026-06-15 (verified by headless screenshots at the 2x default and a
fractional/letterbox scale; the Windows direct3d11 backend runs the PIXELART path crisply, so the
SDL issue #12836 OpenGL/Vulkan fallback does not bite here).

**Two-pass composite (the architecture).** Game code keeps drawing in the fixed 640x480 logical
space. Per frame: (1) the pixel-art WORLD draws into the existing offscreen target
(`begin/end_world_layer`, already built) at 640x480; (2) that target is magnified ONCE to the
window; (3) UI and TTF text draw AFTER, in a separate NATIVE-resolution pass, so glyphs are never
bitmap-upscaled. The world-vs-UI split this needs already exists in the draw order (`in_game_screen`
composites the world, then draws UI/text straight to the window). SDL keeps logical-presentation
state PER render target: the world target stays 1:1 640x480 (presentation off), the magnify happens
at the composite blit, and the magnify FILTER is the target texture's scale mode - logical
presentation (on the window) only governs the fit. Do NOT stack the existing sub-pixel-scroll LINEAR
composite under the magnify (that double-blurs).

**World upscaling = sharp-bilinear (DEFAULT), integer-perfect offered.** Sharp-bilinear
(integer-prescale with NEAREST, then one LINEAR pass to the exact window size) fills any resolution
with uniform, crisp pixels and only sub-texel-seam softening - no shimmer (plain nearest at
fractional scale) and no global blur (plain bilinear); deterministic across backends, shader-free.
SDL 3.4's one-call `SDL_SCALEMODE_PIXELART` is the same idea but can silently fall back to plain
LINEAR on some D3D11/GL/Vulkan backends (SDL issue #12836), so it is NOT the default - probe
`get_backend_name()` before trusting it. Integer-perfect (`INTEGER_SCALE` + NEAREST, true 1:1
pixels, letterbox bars) ships as a selectable option for purists. Rejected: plain nearest/bilinear
at fractional scale; reconstruction filters (xBRZ/hqx/Super-xBR/ScaleFX - they reinvent pixels,
against fidelity); CRT/scanline (out of scope - would need the GPU-backend shader path).

**Aspect policy = LETTERBOX (default) or STRETCH (toggleable - user directive).** 640x480 is 4:3;
letterbox preserves it (bars on 16:9/16:10, square pixels, UI where designed). A STRETCH option
("widescreen") fills the whole window and distorts pixels - offered because some players prefer
filling the screen over bars (accepted distortion, never the default). OVERSCAN was rejected (crops
edge tiles - unacceptable for a player-centered MMO view). Full-screen UI fills (e.g. the teleport
fade) cover the WHOLE window including any bars via a dedicated output-space fill (`fill_output`),
not the 640x480 logical rect.

**Window = a fixed-size window at the configured resolution (default 1280x960 = 2x native), NOT
freely resizable (user directive); Alt+Enter toggles borderless fullscreen.** The resolution changes
only through the settings, never by dragging the window. Mouse/event coordinates are mapped back into
the 640x480 logical space (`SDL_RenderCoordinatesFromWindow`) so hit-testing keeps working; the
font/text re-bake keys off the OUTPUT pixel size (`SDL_GetRenderOutputSize`), not the window size.

**Text: TTF stays crisp and 1:1; bitmap/sprite fonts upscale with the world.** The TTF glyph atlas
is RE-BAKED at the output pixel height (the `font` ctor already takes a free pixel size) and
`draw_text` multiplies the logical cursor/baseline by the device scale and rounds AFTER the multiply;
`measure_text`/`wrap_text`/centering stay in 640x480 logical units so layout and caret math are
untouched. Same-pixel drop-shadow/emboss offsets are scaled deliberately so a 1px shadow stays ~1px.
The fixed glyph atlas must grow with the bake size. The original sprite fonts (medieval/outlined) are
fixed-resolution pixel art and ride the world's nearest-neighbor look - NOT held to vector crispness.

**In-world text = crisp TTF in the native overlay, world-positioned (user choice).** Names, floating
combat numbers, chat, etc. are drawn in the native UI pass at the display's resolution, positioned by
running the entity's world tile through the camera->logical->native transform, so they are
razor-crisp and follow the entity. Consequence: this layer is always ON TOP of the world (it cannot
be occluded by world geometry); for the cases where occlusion IS wanted, a deferred depth/occlusion
"hacky" pass is acknowledged now and handled at implementation. In-world text that should look
authentically 1999 instead uses the bitmap/sprite font in the WORLD layer (block-magnifies with
everything else).

**The graphics settings object (user directive).** All graphically-tunable settings live in ONE
client-side settings object (a `graphics_settings` plain-data struct), persisted in the client config
JSON (the project's config convention) and the SINGLE SOURCE OF TRUTH the window and renderer read
from and a future options/video menu writes to - like a professional game's graphics settings. It
holds at least: window mode (borderless-fullscreen / windowed / exclusive), output resolution (or
"use desktop"), vsync on/off, an fps cap (used when vsync is off), the upscaling filter
(sharp-bilinear / integer-perfect), and the aspect policy (letterbox); extensible for future options
(ui scale, brightness, effect toggles, ...). The 640x480 LOGICAL render size is a FIXED engine
constant, never a graphics setting - the object governs how that logical view is PRESENTED to the
physical display, never the logical size. The composition root (`application`) owns it, loads it at
boot, applies it to window+renderer, and re-applies on change (resize or a menu edit).

**Known implementation risks (catalogued for the build, from the investigation).** Per-target
logical-presentation ordering each frame; the once-per-frame event poll must see the window in the
logical (letterbox) state at conversion time or mouse mapping breaks; glyph-atlas resize on re-bake;
full-screen UI fills re-expressed in native units; reconciling the DEF_CLAUDE_TESTING
`set_render_scale` debug overview so two scale mechanisms never compound; future additive blends onto
the world target (use premultiplied alpha); and a 4K performance measurement on target hardware.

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

## open questions

- Assets tracking strategy: LFS vs untracked, still not formally decided. (git init is done;
  `assets/` is currently committed as plain git blobs, LFS installed but unused; heavy `reference/`
  items - `png_sprites.7z`, `sprites_final/` - remain gitignored pending this decision.)
- `assets/` starting state: in practice converted-only (no raw `.bmp`/`.amd` present; only compiled
  paks, maps, and authored data) - confirm and record this as the decision.
- Tests project (yes/no/when).
- Wyvern's 64 missing frames: recover from original or accept.
- Diagnose the 4 invalid-signature paks (`MHelm3`, `NWHelm2`, `NWHelm4`, `WFireBow`, in
  `original/Helbreath/SPRITES/`, flagged above).

Resolved (was an open question): PNG decoder = stb_image (vendored at `external/stb`; used by client,
assetc, mapedit; SDL3_image not used).
