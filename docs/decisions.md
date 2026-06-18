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

## polymorphic entity kinds + entity art pipeline (2026-06-16, user-directed)

The 2026-06-12 base `entity` baked the player's action model in (the 12-value `entity_action`
enum + its `action_timings`), and the client `entity_renderer` was a player-only layered
compositor. User directive: **the base entity is generic; the player is just one kind; each
entity (e.g. amphis) uses a default or defines its own logic; the player must NOT be baked into
`animation_frame()` or the renderer.** Implemented:

- **Generic `entity` base.** Holds position, movement, the action state machine and the animation
  clock, but stores the current action as an **opaque `std::uint8_t` index** and asks the derived
  kind for the action model via virtual hooks (`action_count`, `action_timing_at`,
  `rest/walk/run_action`, `is_moving_action`). `animation_step/frame`, `advance`, `move_progress`,
  `is_moving`, `start_move`, `can_start` all route through these. Generic animation primitives
  (`action_timing`, `frame_index`, `direction_count`) moved to `animation.h`; the base depends only
  on it.
- **Per-entity SHARED classes are the source of truth for an entity's action set + mechanics**
  (user directive). `player` owns `entity_action` (12) + its table (now in `player.h`, with a typed
  `start_action(entity_action)` overload so every existing player call site is unchanged); `creature`
  owns the 5 canonical `creature_action` { stand, walk, attack, hit, dying } + a modern-feel table.
  **Each entity gets its OWN class** (`amphis : creature` is the first), compiled into BOTH client and
  server, so the action set/timing/mechanics can never drift and changes are explicit. Every entity
  has the 5 canonical slots, but a class may **DEFINE fewer** actually-used actions (e.g. a static NPC
  defines only `stand`) or **MORE than 5** (extra actions get their own indices + timing in that
  class) - documented in the class. The class-defined count is `entity::action_count()` (public; the
  one source - not the registry, not the pak). The wire `action_id` **is** the action index.
- **Polymorphic renderer.** `entity_renderer` is now an abstract interface; `player_renderer`
  (the former layered compositor) and `creature_renderer` (single action-sheet pak, resolved by
  display_id) implement it. The game owns a `player_renderer`; monster screens use a
  `creature_renderer`. Remote streamed entities are `player` for now (other characters); they move
  to polymorphic `make_entity` storage when monsters start streaming.
- **No wire/db impact.** The action enum never crossed the wire (the server streams
  position/direction/running; each side runs its own clock), so this was internal only. Server
  change was minimal: NPCs became `creature`, and the teleport-slide duration now comes from the
  moving entity's own `action_duration`.

**entity display_id registry (2026-06-16, user-directed).** The server addresses an entity on the
wire by a stable **`display_id`** ("show entity N doing action A") - the same indirection tiles /
objects / items use. `shared/game/entity_registry.{h,cpp}` mirrors `object_registry`: dense,
**0-based** ids (entity 0 is real, not a "none" sentinel), persisted JSON. Unlike the tile/object
registries (build-time, under `docs/analysis`), the entity registry is **runtime client data** -
the client reads it to resolve a display_id to `sprites/entities/<internal_name>.pak` - so it
lives at `assets/client/entity_registry.json` (deployed with the client tree alongside
items.json/lang.json). **Single source of truth, no duplication:** the registry's ONLY job is
`display_id -> internal_name` (the pak) - it carries nothing else. An entity's action set/count is
owned by its CLASS; its art (sheet count, frames, pivots) is owned by its PAK; provenance (which
1999 mob the art came from) lives in the assetc recipe. So no field is duplicated across sources,
and the only sanctioned duplication would be a deliberate override file (the items-system pattern).
The runtime file is a **generated projection** of the one entity catalog (the original mob table +
our naming decisions); the recipe generator will emit it (it was hand-bootstrapped for the first
slice). Seeded with all 82 entities (display_id 0-81, internal name); names are data (open
CamelCase/typo normalisation can be edited without moving ids). `make_entity(registry, display_id)`
builds the right subclass (amphis where one exists, else default creature).

**entity art = restructured action sheets.** A monster pak (e.g. `Amp.pak`) is restructured to the
same layout as the player body: **one output sprite per action = an action sheet holding all 8
directions in direction-major order**, built by the existing recipe pipeline (`assetc` recipe ->
`pack_sheet`, colorkey-bake, pivots carried). Source layout verified from the original draw code:
the monster body sprite is `m_pSprite[base + action*8 + (cDir-1)]` at frame `cFrame`, so source
sprite = `action*8 + direction` with 4 animation frames each. Standard monster = 5 actions (slots
0-4 = stand/walk/attack/hit/dying, unanimously verified); special types carry fewer sheets
(Wyvern/Gate 3, vehicles/Abaddon 4, static NPCs 1). First conversion: `Amp.pak` (Amphis, type 22)
-> `assets/client/sprites/entities/amphis.pak` (5 sheets x 8 dirs x 4 frames). Remaining 81 entities
roll out via a recipe generator (deferred; the registry is the input).

**Client-side `entity_test_screen` (DEF_CLAUDE_TESTING).** `--start-screen entity-test:<name>[,<action>[,move]]`
drives a real entity through the production path (registry -> `make_entity` -> shared
`animation_frame` -> `creature_renderer` + projected shadow + tile movement on real ground) to
verify each entity's art, animation, directions, shadow and motion before it is wired to a live
server entity. A new `DEF_CLAUDE_TESTING` capture-mode hook hides the drawn cursor on any
`--screenshot` run so captures are never mistaken for an entity. Verified: player unchanged
(12-action test screen + real login spawn both render correctly), server boot + enter-game still
pass, amphis renders/animates/casts a shadow and walks tile to tile.

## creature / npc data + server-side entity systems (PLAN, 2026-06-16, user-directed)

The plan for bringing creatures/NPCs to life on the server. **DB schema is BUILT** (migrations on
disk + validated); the code is a phased implementation, not yet started.

**Data model (BUILT - migrations).** Three tables, split static vs live exactly like the rest of
the server data:
- `world.db creatures` (schema v8): the static gameplay TEMPLATE, addressed by its own `id` (so a
  spawn/admin references "creature N"). `display_id` (never the PK) is the entity_registry art
  handle, so several templates may reuse one art (weak vs elite orc). Stats are min/max ranges
  rolled with a strong RNG; fractions (`base_crit_chance` 0..1, `base_crit_damage` multiplier,
  `regen_percent` fraction/tick) are `REAL`, counts/tiles/ms are `INTEGER`. Columns: hp/mp/damage/
  defense/experience/gold ranges, crit, sight_range, chase_distance (pursuit leash), wander_distance
  (idle roam radius from home; <= chase), is_aggressive, move/attack delays, regen_time/percent/tick.
  (Dropped `level` - not meaningful here.) **Seeded from the original HGServer NPC.cfg** by
  `gen_creatures_seed.ps1`: 100 creatures, with display_id = Type-10 (Orc + Orc-Mage share the orc
  art - validating id != display_id), HP = iDice(HitDice,8)+HitDice -> [2x..9x HitDice], damage =
  [ADT .. ADT*ADR], defense/exp/gold/mana/sight read straight from the cfg. Sanity fixes (allowed):
  reversed ranges ordered (Demon exp), no-real-attack npcs marked passive (shopkeepers/named/dummies),
  malformed/effect/structure rows skipped (Fire-Wyvern's corrupt row cloned from Wyvern; energy-sphere
  and gates have no entity pak; the type 1-6 player-appearance rows are not creatures).
- `world.db creature_spawns` (v8): an anchor `point_x/y` (home, for leashing) + a roam/spawn
  rectangle (`range_*`), a `spawn_limit`, `respawn_delay_ms`, `active`. References `maps(id)` by
  same-db FK (the world.db standard). Seeded with a few test spawns on `default`; the real per-map
  spawns translate from the original server files in phase 3.
- `gamedata.db spawned_creatures` (v1, new gamedata migrations dir): the PERSISTED live population.
  `guid` PK is durable across reboots; `map` is by internal_name (no cross-db FK). Stores
  rolled-once instance stats (max_hp/mp, defense) + current_hp/mp + ai_state/target/dead/respawn_at.

(Standardisation noted for later: migrate the existing `gameobjects`/`map_teleports` map columns
from TEXT to a `maps(id)` FK so the whole of world.db is consistent.)

**Sim / combat boundary (firm).** The shared `creature`/entity class is **sim + animation only**
(it compiles into the client, which must never see stats). ALL damage calculation and hp/mp state
live **server-side**. Damage OUTCOMES (the computed value, hp lost, new hp) ARE streamed to the
client so UIs (floating numbers, the player's own bars) update - the math stays server-authoritative,
only its results cross the wire.

**Server code shape (planned).** Mirror the existing `map_service`:
- `creature_service` - loads `creatures` templates + active `creature_spawns` at boot, resumes the
  `spawned_creatures` population from gamedata, owns spawning/respawn/regen/persistence.
- `creature_instance` - wraps the shared `creature` entity (sim) PLUS server-only combat state
  (guid, spawn_id, creature_id, rolled max/current hp & mp, defense, ai_state, target, respawn_at,
  last_damaged_at); replaces today's ad-hoc `npc` struct.
- `entity_service` - a central **event dispatcher** for player<->entity interactions (player hits
  entity, entity hits player, player picks up item, ...). Sub-services only if they buy simplicity:
  prefer simple approaches with quality complex outcomes.
- `hb::shared::util::rng` - one quality PRNG (PCG/xoshiro) for all rolls; `roll(min,max)` +
  `chance(p)`; seedable for tests.

**GUID / id ranges (firm).** Disjoint ranges so ids never collide in an interest set: players
`1+` (volatile per session), creatures `0x10000000+` (the durable `guid`, also the wire/streaming
id), static map objects `0x40000000+`.

**Persistence philosophy (user).** gamedata is a frequently-written **reference / snapshot** -
reboots, auditing, admin-spawned temporary entities/objects. In-memory is the authority; the DB is
write-heavy (kept current) and read only at boot + minor occasions. Cadence: INSERT on spawn,
UPDATE on death/respawn + periodic position/hp snapshot + shutdown (not every tick).

**Wire (planned).** Add an `entity_type` discriminator (`0` = player -> use appearance; `1` =
creature -> use `display_id` -> `make_entity`) + a `display_id` field to `entity_appeared`; the
client's remote-entity store becomes polymorphic (`unique_ptr<entity>` via `make_entity`, rendered
by `creature_renderer`). Movement actions are inferred client-side today (walk/run from
`entity_moved`); explicit actions (attack/hit/dying/spell) and damage-outcome events get their own
small messages, added with combat (phase 4).

**Phased implementation (avoid over-scoping):**
1. Creatures SPAWN from the server (via a debug command / test packet "spawn creature N at x,y" /
   a spawner) + the wire change so the client renders them via `creature_renderer`.
2. Verify A* movement: the creature wanders its box step-by-step with proper delays, facings and
   actions reflected on the client.
3. Load real `creature_spawns` translated from the original per-map server files (seed migration,
   like the map/spawn-point pipeline).
4. Player<->entity interaction through `entity_service`: attack, take damage (server calc + outcome
   to client), death/exp, tile-movement testing.

**Phases 1-2 BUILT + verified (2026-06-16).** `creature_service` loads the 100-creature roster +
active spawns from world.db; `world_runtime::spawn_npcs` resumes `spawned_creatures` from gamedata
then tops each spawn up to its limit, rolling hp/mp/defense with `hb::shared::util::rng` (an
`mt19937_64` wrapper - not PCG/xoshiro; quality is ample and it is in the stdlib) and persisting each
on spawn. The `npc` struct (still named so) carries the instance combat state; a dedicated
`creature_instance` type is deferred until combat needs it. Wire: `entity_appeared` gained
`entity_kind` (`player`/`creature`) + `display_id`; the client store is polymorphic
(`unordered_map<id, {unique_ptr<entity>, is_creature}>`, built via `make_entity`, drawn by
`creature_renderer`). Movement: `tick_npcs` wanders/chases with the shared A*; a step GLIDES one tile
over the walk-animation duration then RESTS on the tile for the creature's `move_delay_ms` before the
next step (so motion reads as deliberate hops, per-creature paced). The rest needed a stop signal in
the stream: new `entity_stopped` message + `entity::start_rest()` - the server emits it when a glide
finishes (and on idle/blocked), the client returns the remote to its rest pose, fixing the
"moonwalk-in-place" gap that had NPCs disabled. Verified by `move_npc_verify.ps1` (8 spawned, aggro +
chase fired, ~per-tile moves and matching stops) and `client_enter_verify.ps1` (screenshot).
Adjusted from the plan above: creature guid range is `0x20000000+` (not `0x10000000`), still disjoint
from players (`1+`) and objects (`0x40000000+`).

**Wander/presence polish + review (2026-06-16).** The wander loop is now: move along the path one tile at
a time (each step = a walk-slide GLIDE + an on-tile REST), and when the path finishes roll a 25% chance
to STAY PUT (idle one rest, re-roll) vs path to a new goal - so roaming is unhurried, not constant. Every
action is paced by the creature's own delay, which IS `creatures.move_delay_ms` read verbatim (the "make
it 25% slower" tuning lives in the seed generator's authored values, NOT a code scale - user's call: the
data is the source of truth). `entity_stopped` now fires at each glide-end (and on idle/blocked), so a
remote leaves its walk animation during the rest. One rng (`m_roll`) for all creature randomness (stats,
spawn tiles, wander goals, stay rolls). An adversarial review (3 lenses) caught + fixed a real bug: a
creature whose home anchor is unreachable was trapped in `returning` forever (never re-wandered/re-aggroed)
- now an empty return path settles it back to wandering. Also: `step_pause` is floored at one server tick
(a rest shorter than the tick can't be represented - sim-time validity, not tuning); a creature going
dormant mid-glide settles its pose to rest. **Debug aid:** a `DEF_CLAUDE_TESTING`-only
`creature_spawn_region` stream (sent per map on enter/warp, debug servers only) lets the client tint each
spawn's home tile and outline its roam rectangle in the `h` tile-tint overlay - to check spawn placement
against the terrain (the gap that hid the Amphis spawn on blocked tiles).

**Attack range (2026-06-16).** Added `creatures.attack_range` (world.db, from the original NPC.cfg
`AttkRange` column: 1 = melee/adjacent, more = reach/ranged - Skeleton 2, Beholder 4, Liche 5, Dark-Elf
8, ...). The chase AI now CLOSES ONLY to within `attack_range` of the target (`decide_npc`: hold + clear
the path when `chebyshev(here, target) <= attack_radius`) instead of always pressing onto the target's
tile - so reach/ranged creatures stop back and melee holds adjacent; combat strikes from there in phase 4.
Client click-to-move also became entity-aware the same day: the pathfinder oracle + the per-step
re-validate treat tiles occupied by other entities as blocked (the set of streamed-entity tiles), so the
client routes AROUND creatures/players and never plans a step the server rejects as occupied (clicking an
occupied tile walks adjacent via the partial path).

**Phase 3 - real per-map spawns (BUILT 2026-06-16).** The world is populated from the original HGServer
`MAPDATA/<map>.txt` directives, translated by `gen_creature_spawns_seed.ps1` into `0010_seed_creature_spawns.sql`
(0009 is now the roster only; the test spawns were removed):
- `spot-mob-generator` (Type 1, rectangular roam) -> a SIMPLE spawn (one creature by display_id = MobType-10,
  its rect, MaxMobs cap). Type 2 (waypoint, fightzones) skipped. 212 emitted.
- `random-mob-generator = 1 <tier>` -> a MULTI spawn (`multi_creature` = 1) over a large roam rect, whose
  creature is weight-rolled per instance from `creature_spawn_members`. **We deliberately ignore the
  original's runtime tier SWITCH (user's call)** and instead author an explicit, level-appropriate pool per
  tier as DATA (the map's original tier 1-21 is just the hint); modern + hand-tunable. 24 emitted.
- `npc = <Name> <MoveType> <wp1..wp10> <prefix>` (named shop/hall/warehouse keepers - Howard, Tom, William,
  Kennedy, ShopKeeper-W, Gandlf, Gail) -> a SIMPLE spawn with spawn_limit 1 (one respawning keeper, 30s), pinned
  to the NPC's FIRST waypoint (`waypoint = Num X Y` in the same map). Resolved by `c.display_name = <Name>`
  (each named NPC is a unique roster entry). All 22 directives sit on active interior maps (shops/halls/
  warehouses), so all 22 spawn. Their roster art (display_id = type-10: shopkeeper_woman 5, gandalf 9, howard 10,
  guard 11, tom 14, william 15, kennedy 16, gail 80; all `npc_humanoid`) was already converted. These NPCs are
  STATIONARY (gen_creatures_seed gives `npc_humanoid` wander 0, so they hold their post) and passive (no chase).
  MoveType-1 waypoint PATROL is not modelled (waypoints are near-identical anyway); the original's shop/dialogue
  behaviour is future. Active spawns 232 -> 254.
- Resolution is at apply time via `INSERT..SELECT` joining maps x creatures, so unknown types and inactive
  maps insert nothing; multi members are guarded by `EXISTS` the parent spawn. ALL spawns carry an explicit
  id from one counter (auto-numbering collided once an explicit-id multi row bumped sqlite's rowid counter).
- **Scale: ~4638 creatures spawn at boot** (all active maps' zones at capacity - authentic to the original's
  per-zone caps). Eager all-maps spawn + full persistence; the per-tick dormancy cull keeps the sim cheap
  (only creatures near a player are stepped). Lazy per-map spawning (spawn a map only when a player is on it)
  is the documented optimization if the boot/persist cost or the O(creatures x players) dormancy scan bites.

**Creature facing bug (FIXED 2026-06-16, client-only).** Creatures rendered the WRONG facing while moving
(e.g. a SW walker drawn facing SE/E). Root cause: `frame_index = direction * frames_per_direction + step`,
but `creature_action_timings` hardcoded `frames_per_direction = 4` for every action while the converted entity
sheets have per-creature, per-action counts (amphis 4, bunny/cat 8, and 14 creatures vary per action -
beholder 13/8, liche 4/5/6/8, troll 4/6/8...). Indexing an 8-wide sheet with stride 4 walks into a
neighbouring direction block - and never shows S/SW/W/NW at all. amphis happened to be 4-wide, so it rendered
right and got approved; everything else was wrong. Fix is entirely client-side and keeps the server untouched:
the server only uses `action_duration(walk)` for step pacing (130ms x 4 = 0.52s glide, the target for every
creature), so the client reads each creature's REAL per-action frame counts from the pak it already loads
(`creature_renderer::configure_entity` -> `entity::set_sheet_frame_counts`) and re-spreads each action's
authored DURATION over the real frame count (`period = total / real_frames`). `action_duration` stays 0.52s
(server stays in lockstep, no DB/registry/wire change) but `frame_index` strides by the true width so
`block == direction` exactly. `creature` holds a per-instance timing array; the player is unaffected (its table
already matches its body pak). A `dir<N>` token was added to the (testing-gated) entity-test screen for
directional capture.

**Creature clustering (FIXED 2026-06-16, server-only).** A populous spawn collapsed into a knot: every creature
used `spawn.point_x/y` (the ONE shared anchor) as its wander centre + return target + leash centre, so they all
orbited and piled onto that point, then jammed each other (the wander pathfinder is terrain-only, so a blocked
step drops the plan and re-rests - a crowd thrashes). Fix: each creature HOMES on its OWN spawn tile
(`roll_creature` + the resume path set `spawn_x/y` to the instance's tile, not the shared anchor) and wander
goals skip occupied tiles. `pick_spawn_tile` already scatters them across the rect, so per-tile homing keeps
them spread (each roams its own patch within wander_radius). Occupancy-aware wander/chase PATHFINDING is the
documented next step if transient chase-crowds still jam.

**Walk-animation continuity (FIXED 2026-06-16) + spawn facing.** Creatures rest on each tile (the deliberate
hop), which streams a walk -> stand -> walk action cycle; `entity::start_action` reset the animation phase on
every action CHANGE, so the legs snapped to frame 0 each tile (a per-tile stutter). Now the phase resets ONLY
for ONE-SHOT actions (attack/hit/dying); LOOPING actions (stand/walk/run) keep a CONTINUOUS phase across
changes - the 1999 client's single global frame counter - so the gait flows unbroken across the hops. The
per-STEP slide clock (`m_action_elapsed`) still resets each tile, so slide timing is untouched (server pacing
unaffected). Player looping animations get the same continuity (authentic; verified no regression at build).
**Spawn facing:** `creature_spawns.facing` (0-7; -1 = random, the monster default) lets a spawn pin a fixed
facing. Named keepers set it (gen_creature_spawns_seed): all shop/hall/warehouse keepers face SOUTH (4), the
blacksmith Tom faces his forge SOUTH-WEST (5). NOTE: the same humanoid SPRITES are reused by the original's
TOWN spot-mob generators (aresden type-24, elvine type-25, default type-26 = guards/townsfolk), which keep the
monster default (random facing) and - because `npc_humanoid` carries template wander 0 - currently stand still.
Making the town guards roam again would mean moving "stationary" from the template to a spawn-level override
(like facing); deferred unless the still town reads as dead.

**Creature move speed = original ATime (2026-06-16).** The original moves a creature one tile per
`m_dwActionTime` (HGServer Game.cpp:8989), loaded from NPC.cfg's ATime column (the "Action Time", parse case
16). We had been deriving `move_delay_ms = clamp(ATime/3*1.25, 375, 1125)` - a heuristic whose 1125 cap stripped
the slowness from slow monsters (Slime should be 2.1s/tile, ran at 1.4s). Now `move_delay_ms = clamp(ATime, 400,
8000)` IS the per-tile cadence, and the per-tile time == ATime: the creature slides for the short walk
animation (`step_interval`) then rests `move_delay_ms/1000 - step_interval`. To let even the fastest creatures
(ATime 400) hit their cadence rather than a glide-floor, the walk glide was shortened to ~320ms
(creature_action_timings[walk] 130->80 ms/frame; the 1999 move animation was this quick). The original's
chase/flee ACTION-TIME modifiers (Game.cpp:8972-8989: -100..-700ms when engaged, +50% idle, +rand 300 jitter)
are NOT modelled yet - a combat-time refinement. **Blocked fixed posts:** `pick_spawn_tile` now ring-searches
outward (radius 4) when the rect + anchor are blocked, so a keeper pinned to an object tile (the wizard on his
desk at wzdtwr (49,33)) spawns on the nearest open tile (48,34) instead of silently not spawning.

**Elvine town guards (user request, 2026-06-17).** The original spawns generic town males via spot-mob that
reuse the keeper sprites (aresden = Tom/type24, elvine = William/type25, default = Kennedy/type26). The user
asked that ONLY the William town figures wear the GUARD sprite, and only on town/exterior maps. All 5 William
spot-mobs are on `elvine`, so gen_creature_spawns_seed special-cases spot-mob display_id 15 -> resolve the
creature by `display_name = 'Guard-Elvine'` (display_id 11, guard.pak) instead of by display_id. The William
NPC-DIRECTIVE keeper in cityhall is resolved by name in a separate block, so it stays William. Result: 10
Elvine guards posted around elvine. NOTE: Guard-Elvine is `npc_humanoid` (wander 0) so these guards are
STATIONARY where the William townsfolk roamed; making them patrol is the same deferred spawn-level-wander
override as the town-guard-roam item. Aresden (Tom) and default (Kennedy) town figures are left as-is per the
"only william" scope.

**Phase 4 combat - design + first slice (2026-06-17).** The full combat design (factions/relationship,
engagement, criminal, stances, the 5 attacks, damage, HP/MP/SP formulas, zones, cursors, pickup, phasing) is
specced in `docs/combat_design.md` (the canonical plan; reviewed adversarially, all forks resolved). First
slice LANDED - the **vitals**: tunable `combat` block in `worldserver.json` (float-weighted optional-term
pool formulas + hand damage + regen + 200/610 stat caps), parsed by `projects/server/combat_config.h/.cpp`;
player.db migration `0004` adds the `hunger` column; `handle_world_enter` loads the character's stats, computes
max HP/MP/SP via the formulas (current == max for now), and streams HP/MP/SP/hunger (current+max) on the
extended `world_enter_response`; the client draws four drop-shadowed bottom-left bars (red/blue/green/orange)
with current/max values. The HUD was reorganized first (hover hotkey drawer under the minimap, resolution
line under the FPS, Esc hint top-centered) to clear the bottom-left. Also: player click-to-move repath
1s -> 0.5s.

**Phase 4a melee core - LANDED (2026-06-17).** The end-to-end PvE melee loop is live (deferred parts listed
below). Wire: three new messages on the world<->client port - `attack_request` (client: target id + attack
type), `attack_event` (server: attacker/target/hit/killed/damage, broadcast to everyone who can see either
tile; drives the swing animation + floating number + the killed target's dying animation), `entity_hp`
(server: an object's current/max HP, sent for the player's own bar). Server (`world_runtime`): `handle_attack`
validates the target (live, non-invulnerable creature within Chebyshev 1, attacker off cooldown), rolls
`hand_damage` minus the creature's rolled defense (min 1), applies it, broadcasts, and kills at <=0;
`creature_attack` (driven from `tick_npcs` when a chasing creature is within `attack_radius` on its own
`attack_delay_ms` cadence) rolls the creature's damage onto the player, pushes `entity_hp`, and respawns the
player on death; `kill_creature` sets the dying pose + `dead`/`dead_since`; `reap_dead_creatures` (run each
tick after `tick_npcs`) vanishes the corpse to observers and deletes its `spawned_creatures` row once the
dying animation duration (+0.25s) elapses; `respawn_player` resets HP to max, snaps the player to its enter
tile via a `move_reject` (no map reload), refreshes the bar, and re-broadcasts. Client (`in_game_screen`):
left-click a creature in reach -> predict the `attack_combat` swing + send `attack_request` (out of reach ->
walk to it); `attack_event` plays remote-attacker swings + spawns the damage number + triggers the dying
animation; `entity_hp` for the local player updates the HP bar; a finished one-shot swing returns the
player/creature to standing (dying excluded). **v1 simplifications (deferred):** PvE only (no PvP/relationship
yet, so `faction`/`invulnerable` columns exist but the seed leaves them at defaults 1/0 - every creature is
attackable and none invulnerable until the seed scripts are re-run for the relationship slice); always-hit
(no hit-ratio miss); no player VIT mitigation on incoming damage; basic attack only (dash/critical bonuses
not applied); creatures do NOT respawn after death yet (the slot just frees); respawn point is the character's
enter tile (faction-home town comes with relationship). Regenerated `world.db` + `gamedata.db` so the schema
carries `faction`/`invulnerable` (player.db preserved). Next: the rest of 4a (faction/engagement/criminal
relationship + the seed populating them, shop-keeper immunity in practice, stances gating, cursors +
ctrl-attack, nameplate factions, damage_allowed zones, pickup, dash/critical, HP regen, creature respawn,
guards attacking enemy creatures).

**Phase 4a melee polish - LANDED (2026-06-17).** Player-feedback pass on the melee core. (1) **Attack
gating:** the client no longer restarts a swing mid-animation - a click while a one-shot attack is still
playing (or while moving / out of reach) is QUEUED (`m_pending_attack_id/_type`) and fired by update() once
the player is settled, in reach, and not mid-swing, so rapid clicks chain into clean swings (the reported
"hiccup"). (2) **Stance:** Tab toggles peace<->combat (`m_combat_stance`); a basic swing uses `attack_peace`
in peace and `attack_combat` in combat, and the server zeroes damage for a peace basic (new `stance` byte on
`attack_request`; `stance_peace`/`stance_combat`). NOTE the peace swing is the **attack_peace pose (body pak
sprite 5)** - the swing just before the melee one - NOT a bow; corrected from the spec's "bow animation"
wording. (3) **Dash (attack_type 1) + critical (attack_type 2):** dash = Shift+click a creature within 2
tiles (the client runs adjacent, then strikes on arrival via the pending-attack queue); critical = Alt+click
(new Alt modifier plumbed through events/window/screen_context/game). Both add a flat bonus
(`combat.dash_bonus`/`critical_bonus` in worldserver.json, applied in `handle_attack`); dash/critical always
use the combat swing + land damage regardless of stance. The dash is a run-in-then-strike, NOT a true
mid-move attack (respects the on-tile rule; the spec's "sole mid-move attack" is relaxed for cleaner
animation). (4) **NPC strike timing:** a creature strikes only when BOTH it and its target are fully settled
on a tile - the player's `settled_at_seconds` (set in handle_move to the step's slide end) and the creature
past its own glide end - so an NPC no longer hits the instant the player COMMITS to entering a tile. (5)
**Impact-synced damage number:** the attack_event number is scheduled (`m_pending_impacts`) to appear at
`attack_impact_fraction` (0.45) of the attacker's swing duration, so it lands with the visual strike instead
of at the swing's first frame (the reported "swing then damage ~250ms later"). (6) **Corpse linger + fade:**
the server holds a corpse `combat.corpse_linger_seconds` (1.5s) before `entity_vanished`; the client then
fades the body out over `corpse_fade_seconds` (0.5s) via `entity_renderer::draw_with_alpha` (creature_renderer
uses `draw_tinted` with a white tint + alpha) instead of an instant pop - `remote_entity` gained `dead` +
`fade_elapsed`. **Terminology (user, binding):** "Bow" = the bowing/greeting animation (torso bends forward
45-90 degrees); "Archer Weapon" = the ranged bow weapon (deferred, needs the item system). Still deferred:
guards attacking the player unprovoked is correct only once faction/relationship lands (every creature is
currently neutral + attackable since the seed leaves faction/invulnerable at defaults); the Archer Weapon.

**Phase 4a melee polish 2 - server-authoritative swing speed, combat-stance walk, hold-to-attack (2026-06-17).**
Second feedback pass. (1) **Server-authoritative swing speed (fixes "swing twice, one lands"):** the swing
duration is now ONE value the server owns - `combat.attack_swing_ms` (renamed from attack_cooldown_ms;
default 600), streamed to the client in `world_enter_response.attack_swing_ms`. The client times its swing
ANIMATION to it (`player::set_attack_swing_seconds` re-times attack_peace/attack_combat in a new per-instance
`m_timings`, mirroring creature's per-instance table) and the mid-swing gate paces swings to it, while the
server cooldown IS that same value - so the visible swing and the landed hit are always in lockstep and the
client can never out-swing the server. Designed to vary per weapon/strength later (heavier = slower). (2)
**Creature swing speed:** `entity_appeared` now carries `attack_delay_ms`; the client times each creature's
attack animation to its own swing speed (`creature::set_attack_swing_seconds`, called after configure_entity),
so a slow monster visibly winds up slowly. (3) **Stance moved into the player model:** `player` now owns the
stance (`m_combat_stance` + `is_combat_stance`/`set_combat_stance`/`toggle_stance`); `walk_action`/`rest_action`
are stance-aware, so combat stance walks AND stands in the combat posture (user: the combat walk is body-pak
sprite 3 / `walk_combat`; peace attack is sprite 5 / `attack_peace`, confirmed via player_renderer indexing
the body pak directly by action()). The client reads `m_player.is_combat_stance()` (its own stance bool was
removed). (4) **Mid-tile stance switch (no delay):** `set_combat_stance` swaps the current stand/walk to the
same-timing stance variant via a new `entity::swap_action` that changes the action index WITHOUT resetting
the slide or animation clocks (start_action resets `m_action_elapsed`, which would restart the tile slide -
the bug swap_action avoids), so Tab takes effect instantly even mid-step. (5) **Hold-to-attack:** a left
click engages `m_attack_target_id`; update() re-launches a swing whenever the player is settled, in reach,
and not mid-swing, so holding the button produces a steady sequence at the swing cadence while a quick click
(target cleared on button-up) lands exactly one swing via the one-shot pending. Input map (user decisions):
Tab = stance, Shift+click (<=2 tiles) = dash, Alt+click = critical, hold = repeat.

**Phase 4a melee polish 3 - reach/timing tuned to the original (2026-06-17).** Adversarial check of the
original (HGServer/Client Game.cpp) settled four feedback points. (1) **Hit-count race fixed:** the swing
floor was exactly attack_swing_ms, so a follow-up swing landed just over/under the line depending on server-
tick quantization (~50ms) -> "sometimes twice, sometimes once." The server floor is now attack_swing_ms
minus a 150ms grace (constant attack_swing_grace_seconds), i.e. 600-150 = 450ms - which also equals the
ORIGINAL's anti-speedhack attack floor (Game.cpp:46914, dwTimeGap < 450). There is NO miss logic and defense
never zeroes damage (max(1,...)); the variability was purely the race. (2) **Melee reach = 1 tile
(original-faithful), configurable:** original bare-hand + standard melee = 1 tile Chebyshev (Game.cpp:10077,
(sAbsX>1)||(sAbsY>1) -> nullify); the special 2H weapon (item 845) = 4 tiles (10074); the user's "2 tiles"
is the DASH (DEF_OBJECTATTACKMOVE engages a target exactly 2 tiles away, Client Game.cpp:31478). So reach is
now data-driven [min,max] in worldserver.json combat.attack_range (default 1/1), streamed in
world_enter_response (attack_range_min/max) and validated server-side; the client mirrors it for targeting +
approach. (3) **Creature attack animation reverted to authored speed:** stretching the attack animation to
attack_delay_ms looked sluggish (Slime 2.1s swing). The animation keeps its authored creature timing; the
DELAY BETWEEN strikes is the cadence. The original uses ONE field (m_dwActionTime == move ATime) for both
move + attack with random variance subtracted (Game.cpp:8970-8989, floor 600ms), so creature_attack now sets
next_attack_time = now + max(0.6s, (attack_delay_ms - rand(0..700ms))/1000) - faithful + less robotic. The
client no longer calls creature::set_attack_swing_seconds (the method + the streamed entity_appeared.attack_
delay_ms remain, currently unused on the client). (4) **Dash widened to a usable charge:** Shift+click ANY
creature -> dash (run-in via Shift=running, then strike with dash_bonus), not just the exact 2-tile case, so
it reliably triggers. **Default-map guard sprite:** the 'default' map's roaming town-waypoint patrols were
display_id 16 (Kennedy keeper sprite); gen_creature_spawns_seed.ps1 now remaps display 16 spot-mobs ->
Guard-Neutral (like display 15 William -> Guard-Elvine), leaving the guild-hall Kennedy KEEPERS (npc-directive,
by name) untouched. Regenerated 0010 + world.db.

**Phase 4a melee polish 4 - dash/critical/reach/respawn + dev aids (2026-06-17).** Reach model (verified vs
original HGServer Game.cpp:10074-10089): bare-hand basic = 1 tile (constant `hand_melee_reach_tiles`); the
CRITICAL is the only attack that overrides that, reaching `combat.hand.crit_attack_range` (default 2,
streamed in `world_enter_response.crit_attack_range`); the DASH is a fixed 2-tile lunge. **Dash now a true
move+attack** (original DEF_OBJECTATTACKMOVE): client `engage_target` on Shift+click a target EXACTLY 2 tiles
away predicts `entity::start_lunge` - a one-tile slide that plays the attack action while sliding (new
`m_lunging` flag so `entity_render_center` interpolates during a non-moving attack = the original's blended
attack-move) - and sends a dash request; the server `handle_attack` dash branch steps the player 1 tile
toward the target (start_move + broadcast, settles over the swing) then strikes from adjacent (move-then-
attack). **Critical** = Alt+click, strikes from within crit range with no movement. **Skill-mastery
requirement nullified** (no skill system) - dash/critical trigger purely on Shift/Alt. **Right-click =
stationary attack** (`engage_target(false)`): strikes if in reach, never paths or dashes; right-click on
empty ground keeps facing/stop (suppressed while a target is engaged). **Stance kept through turning/
stopping**: the movement-stop + arrival settle call `start_rest()` (stance-aware) not stand_peace;
`face_cursor` only sets direction. **Respawn** now warps to the map's INITIAL spawn point via perform_warp
(traveler -> 'default' initial; faction-home towns come with relationships) instead of the death/enter tile.
**worldserver.json restructured** (user): `hand: { base_damage:{min,max}, crit_attack_range }` groups
hand-only stats; bonuses renamed `dash_flat_bonus`/`critical_flat_bonus` to mark them FLAT (the original
scaled by weapon-skill/level %, deferred). **Dev aids:** town guards temporarily pacified (gen_creatures_seed
sets `Guard*` is_aggressive 0 until factions decide friend/foe); a stationary harmless training **Dummy**
(wander 0, 0 damage, 20-90 HP) spawns near the 'default' initial point (134,37) via new migration
`0011_dev_dummy_spawn.sql` (rect excludes the spawn tile). Debug overlays default OFF. Regenerated 0009 +
world.db (schema v11).

**Phase 4a melee polish 5 - dash timing, swing recovery, damage-number font (2026-06-17).** (1) **Dash
arrives quickly + holds:** verified vs original (DrawObject_OnAttackMove, Game.cpp:9105-9129) - the dash
moves over attack frames 1-3 (26/16/0 px) and is AT the tile by frame ~4, then frames 4+ are a stationary
strike. So `entity_render_center` now completes the lunge slide in the first `lunge_slide_fraction` (0.375)
of the swing (ease-out settle), then holds at the destination for the strike, instead of sliding across the
whole swing. (2) **End-of-swing recovery hold:** the original has no explicit client recovery value (it is a
thin render layer; timing is server frame-driven), so we add a short tunable hold - the player is "busy"
(`m_swing_busy_seconds`) for the swing duration + `attack_recovery_hold_seconds` (0.12), holding the final
frame before settling to stand / the next swing; this replaced the old action_finished->start_rest and the
mid_swing gates (engage_target / pending / repeat now gate on busy). (3) **Crit/dash bonus visibility:** the
bonus was applied but the practice Dummy's original defense (15) floored every hit to 1; gen_creatures_seed
now gives Dummy/Attack-Dummy 0 defense so basic 1-5 / dash 6-10 / crit 11-15 read true (regenerated 0009 +
world.db). (4) **Damage-number font by value (user):** hits >= `damage_number_prominent_threshold` (12) use
the chosen prominent font (sprite/bold); below 12 use the plainer `font_regular` at `damage_number_low_scale`
(0.7), same gold color - in BOTH font modes (the small low-damage font carries into the TTF option too).

**Phase 4a melee polish 6 - dash 1:1, swing recovery, creature respawn, additive ghost trail (2026-06-17).**
(1) **Per-frame timing primitive:** `entity::hold_action_frame(frame, extra_periods)` makes the current
action dwell on one frame for extra frame-periods (cleared by start_action); animation_step remaps the
displayed frame to linger, action_duration + advance() account for the extra length, and `animation_phase()`
exposes the raw continuous frame (ignoring the hold). (2) **Dash 1:1 (verified DrawObject_OnAttackMove,
Client Game.cpp:9105-9129 - move over frames 1-3, strike from ~frame 4):** the dash holds its DOWN-STRIKE
frame (sprite index 4 = the user's "frame 5", 1-based) for +1 period (dash path only, via hold_action_frame),
and the lunge slide is driven off `animation_phase` from frame 2 (index 1) to the strike frame (index 4) so
the player lands on the tile exactly as the strike appears. The blanket end-of-swing recovery hold was
dropped; a plain swing's busy = action_duration, the dash's = action_duration WITH the hold. (3) **Additive
blending:** new `renderer::draw_tinted_additive` (sdl_renderer sets SDL_BLENDMODE_ADD then restores) +
`sprite::draw_tinted_additive` + `entity_renderer::draw_ghost` (no-op base; player_renderer draws the layered
body/underwear/hair additively in appearance colors at a given alpha). (4) **Dash ghost trail:** while it
SLIDES IN (before the down-strike frame), the client captures the player's moving pose (world pos + action +
frame) into `m_ghost_trail` (capped); drawn just under the player as an additive RANK gradient that is
BRIGHTEST at the launch end (oldest) and lightest toward the player (newest), peak intensity boosted. The
instant the animation reaches the down-strike frame (animation_step >= dash_strike_frame) - or the lunge
ends - the trail COLLAPSES fast (drops its oldest each ~10ms) so it snaps into the player BEFORE the recovery
frames, reading definitively rather than dimming as one (user's "collapse not collective fade"). (5)
**Creature respawn (was missing - kills never refilled):** `respawn_creatures` runs every 0.5s, counts
living instances per spawn, and once a spawn is under its cap counts down a jittered delay
(`m_roll.range(respawn_delay_ms, +3000ms)`) then rolls one fresh instance via the new `spawn_one` helper and
streams it to nearby observers. Data: general spot-mob/multi respawn_delay_ms 10000 -> 2000 (=> ~2-5s with
jitter), the dev Dummy 30000 -> 1000 (~1s), keepers stay 30000. Regenerated 0009/0010 + world.db (v11).
**Deferred:** a REMOTE player's dash/attack is broadcast (the move via entity_moved + attack_event carrying
attack_type) but observers do NOT yet render other players' swings/lunge/ghost - that is the PvP/remote-
attack-animation slice (pairs with relationships); to make a remote dash a true lunge the move would be
tagged as a dash (or inferred from the dash attack_event) and driven from the origin.

**Server-authoritative broadcast model (affirmed, user 2026-06-17 - binding).** Every player action is
validated by the server BEFORE it is broadcast to nearby clients; clients only predict locally and
reconcile to the server's verdict. Status by action: (a) MOVEMENT - fully in place: client predicts a step
+ sends move_request; handle_move validates (origin match, single-tile adjacency, standable, anti-speedhack
floor, tile-claim) then broadcast_move streams entity_moved to nearby observers, who render it via slide_to.
The dash move (handle_attack dash branch) and creature respawns go through the same validate-then-broadcast.
(b) ATTACKS - validated + broadcast on the wire: handle_attack validates (cooldown/target/reach) then
broadcast_attack sends attack_event (with attack_type) to everyone nearby. The remaining gap is purely
CLIENT-SIDE: the observer renders only creature swings + its own; rendering OTHER players' swing/lunge/ghost
is the deferred PvP/remote-attack-animation slice. No authority-model change is needed - only observer
rendering. A quick interim is available: drop the is_creature gate in the client attack_event handler so a
remote player's basic swing animates (the dash lunge + ghost for remotes still needs the move-as-dash tag).

**Phase 4a completion - identity/relationship, regen, zones, stat-caps, pickup scaffolding (2026-06-17).**
Closed out the rest of the 4a slice from docs/combat_design.md section 9 (the melee mechanics were already
done; this is the surrounding systems). **Identity model (shared):** `faction` (traveler/neutral/enemy/
aresden/elvine) on the base `entity`; `engagement` (civilian/combatant) + `criminal_count` on `player`;
`invulnerable` on the base entity (keepers). **`relationship()` (new `shared/game/relationship.{h,cpp}`):**
a PURE function over a flattened `combatant_identity` POD (team + is_player + invulnerable + criminal +
engagement), NOT entity pointers/RTTI - so the server (AI + permission) and client (cursor + nameplate)
compute the identical friendly/neutral/enemy verdict. Rule order mirrors combat_design section 2 and covers
all four viewer/target kind combos (player/creature x player/creature) including the guard-vs-player and
enemy-monster-vs-player AI cases. **Wire:** `entity_appeared` + `world_enter_response` gained faction/
engagement/criminal (+ invulnerable on entity_appeared); `attack_request` gained `ctrl_attack`; three new
SCAFFOLDING messages (`ground_item_appeared`/`vanished`, `pickup_request`). **Server:** the creature
template's faction/invulnerable now mirror onto the shared entity (roll_creature); guard/enemy AI acquires a
target only when `relationship()==enemy` (so guards are aggressive again but ignore travelers + their own
citizens - the blanket is_aggressive=0 pacify in gen_creatures_seed was removed); handle_attack gained a
zone gate (per-map `maps.damage_allowed` + per-tile `map_flags::nodamage` -> swing animates, zero damage,
like a peace basic); base HP regen wired into the tick (dice(1,VIT) every `regen_hp_interval_ms`, entity_hp
push); stat-cap validation at world-enter (reject over per-stat/total caps - reused `server_error` rather
than a new wire result). **Client:** identity stored on the sim entity (remote + local from the wire);
nameplate is TWO lines, 1:1 with the original `DrawObjectName` (Client/Game.cpp:29216): line 1 the NAME in
WHITE (we additionally redden it for a criminal player; the original keeps it white), line 2 the FACTION/
status text colored by the FOE relationship - **foe = red (255,0,0), neutral = BLUE (50,50,255), friend =
green (30,200,30)** (the original's exact `_iGetFOE` -> sRGB values; an earlier pass used invented pale/soft
colors - corrected after the user pointed at the source). Two later refinements (user 2026-06-17): the neutral
blue was brightened to azure **(96,156,255)** because the original's low-luminance (50,50,255) was unreadable
on dark/blue ground, and the shadow was deepened to near-opaque black (0,0,0,240) for contrast on any
background; and the nameplate colour is computed from the target's FACTION IGNORING the invulnerable keeper
flag (the nameplate identity sets invulnerable=false), so an invulnerable shopkeeper - a neutral NPC - reads
BLUE like every other neutral instead of friendly-green. The keeper flag still drives the cursor (actionable)
and attackability; it just no longer recolours the nameplate. The faction text mirrors the original labels:
"Traveler" / "Aresden Combatant"|"Aresden Civilian" (combatant = soldier, civilian = the original's Hunter)
/ the Elvine pair / "Criminal"|"Aresden Criminal"|"Elvine Criminal", plus "Neutral"/"Enemy" for creatures.
The plate sits a bit below the feet, each line centered on the entity. Strings live in lang.json. A
`screen::cursor_frame()` hook drives the cursor sprite
(sword over attackable, friendly/actionable over keeper, hourglass while warping) via the active screen;
ctrl-attack flag read from the live modifier in send_attack_request; pickup is click-your-own-tile ->
`pickup_request` gated by a 200ms cooldown. **DB:** player.db migration 0005 (faction/engagement/is_criminal,
default traveler/civilian/0), world.db 0012 (maps.damage_allowed default 1); 0009 creatures reseeded (guard
aggression). Regenerated world.db + gamedata.db (player.db preserved). **Deliberately inert until later
slices:** ground items + pickup (no item system), damage_allowed zones (no map is flagged 0, no tile carries
nodamage yet - the map compiler authors those later), ctrl-attack + criminal/engagement (no PvP). **Still
deferred (the PvP slice):** player-vs-player permission/kills, the criminal brand-on-kill + mutual-combat
window, faction selection + faction-home respawn, creature-vs-creature AI (guards attacking enemy MONSTERS
needs npc-targets-npc, not just npc-targets-player).

**Remote-player action rendering (interim + agreed design, user 2026-06-17).** The server already validates
then broadcasts every player action (movement via broadcast_move/entity_moved; attacks via broadcast_attack/
attack_event carrying attack_type). The CLIENT now renders a remote player's swing too: the `is_creature`
gate in the attack_event handler was dropped, so a remote player plays the combat swing (or the peace pose on
a no-damage blow); a CREATURE still plays its creature attack action. **Critical = a plain swing** - it is a
basic swing with extra reach; the future visual difference is added particle effects (deferred), so it needs
no special animation. **A remote DASH is INFERRED from its dash attack_event** (user decision: infer, do NOT
stream a dash tag) - on a dash attack_event the observer should drive the attacker as a lunge (the move+swing
blend + ghost trail) rather than a plain step + swing. That inference is the remaining piece and lands with
the PvP slice, where a second client can actually verify it (untestable solo); for now a remote dash shows as
the streamed step plus the swing.

**Corpse targetability (user 2026-06-17).** A CREATURE corpse is untargetable: `creature_at_cursor` skips a
remote whose `dead` flag is set, so a dead creature gets no hover nameplate, no attack cursor, and no click-
to-attack (the server already rejects attacks on a dead target - this is the matching client gate). PLAYER
corpses are deliberately left targetable for future resurrection spells; player death/corpse + the resurrect
targeting come with the PvP/death slice, so there is nothing to gate yet (player entities are a separate kind
that `creature_at_cursor` does not consider).

**Combat UI refinements (user 2026-06-17).** (1) **Cursor passivity:** the attack-sword cursor (frame 3)
shows ONLY over a relationship-enemy; neutral wildlife, town guards, and your own side are passive to a
traveler and get the plain pointer (an invulnerable keeper gets the actionable frame 6). Matches the original
- a traveler is at peace with guards/neutrals. (2) **Pickup on self:** clicking (or holding) the player's own
character with EITHER button now plays the pickup animation and never falls through to a move. Detection is
`pointer_on_self` - the cursor over the player's sprite box (approximate; no player hitmask yet) OR its foot
tile (clicking the body maps to a tile north of the foot, which was the "click passes through and walks" bug).
`begin_pickup` plays entity_action::pickup, holds the busy timer through it, then settles to stand, and
requests any ground item on the tile (inert until items exist). Critical-on-RIGHT-click already worked
(engage_target routes Alt->critical for both buttons; dash stays left-click only via allow_move). (3) **Vital
bars:** type labels (HP/MP/SP/FD) dropped; each bar shows only its value, drawn 12px, additively blended over
the bar, right-aligned with a small margin, vertically centered; the fill EASES toward its true value
(m_vital_fill, exponential) so a hit/heal slides rather than snaps. New `renderer::draw_tinted_scaled_additive`
+ `font::draw_text_scaled_additive` back the additive text; `font::get_pixel_height()` gives the exact 12px
scale. (4) **Overall UI text** dropped from 16px to 14px (`body_text_height`).

**Text baseline jitter fix (user 2026-06-17).** Glyphs were positioned by rounding `(baseline + y_offset)` in
LOGICAL space per glyph (font.cpp draw_text / draw_text_scaled / _additive). Since the atlas bakes at a
fractional `device_scale`, each glyph's logical `y_offset` (= baked_yoff / device_scale) is fractional, so the
per-glyph round landed each letter's baseline a different fraction of a pixel high/low - visible as wobbling,
uneven text (e.g. a character name where letters don't share a line). Fix: round the baseline + pen ONCE in
DEVICE pixels and add each glyph's baked offset (`y_offset * scale` recovers the integer stbtt yoff), so every
glyph on a line shares the exact same baseline and snaps to a real device pixel (also crisper). Sprite fonts
(scale 1.0, ascent 0) are unaffected. This is general - it improves all UI/nameplate/damage text, not just
the reported name box.

**Ctrl required for non-hostile attacks + peace dash (user 2026-06-17).** (1) **Ctrl gate:** a swing at a
non-hostile target (relationship != enemy: neutral wildlife/dummy, town guards, same-faction) now REQUIRES
Ctrl held - Alt (critical) or a plain click alone no longer attacks a neutral. A new client predicate
`attackable_target` (hostile OR Ctrl-held, never a keeper) is the single source of truth shared by the cursor
(sword), the click handlers (a non-attackable creature falls through to a walk/face instead of swinging), and
the hold/pending repeats (releasing Ctrl mid-hold on a neutral stops). The server enforces the same:
handle_attack computes `compute_relationship(attacker, target)` and drops the swing if it is non-enemy and
`ctrl_attack == 0` (authoritative anti-cheat). Hostile enemies are unaffected (no Ctrl needed). (2) **Peace
stance now zero-damages EVERY attack type, not just basic:** server `peace_attack = (stance == peace)`
replaces the old `peace_basic`, so a peace dash/critical also deals no damage; the client plays the peace pose
for all attacks in peace stance (begin_attack: `combat_swing = is_combat_stance`) and the dash lunge uses
attack_peace in peace stance (the lunge slide + impact hold are otherwise unchanged).

**Phase 4a loose ends closed (user 2026-06-17).** The four remaining 4a items from combat_design.md. (1)
**Neutral retaliation (sec.10):** handle_attack, on a surviving damaging hit, makes a creature with NO target
yet acquire its attacker and chase (single-target - the `target_id == 0` guard prevents tag-team; an already-
aggressive creature already has a target so it no-ops). Stationary fixtures (wander_radius 0 - the practice
dummy) are excluded so the dummy stays a passive target. The existing leash/return logic resets it when the
attacker is lost. (2) **HP/MP/SP persistence:** player.db migration 0006 adds cur_hp/cur_mp/cur_sp (default
-1 = "unset -> full"); handle_world_enter loads them (clamped to the freshly-derived max, -1 -> max) and the
world_enter_response now carries the CURRENT pools (not max); save_player writes them on logout + the periodic
world-save. A respawn's full heal is captured by the next save. (3) **Faction-home respawn (fork 2):**
respawn_player routes by faction - Aresden->'aresden', Elvine->'elvine', traveler (everyone for now)->the
starting map - with an `is_active` fallback to the start map if a home map is missing. Both town maps exist +
have spawn points. (4) **No-damage-zone cursor suppression (sec.10):** the per-map `damage_allowed` flag is
now streamed (world_enter_response + world_warp); the client stores it (m_map_damage_allowed) and cursor_frame
suppresses the attack sword when the map forbids combat OR the player's/target's tile is a per-tile no-damage
pad (m_map.is_nodamage). Cursor-only - the server still no-ops the damage as the authority. With Phase 4a's
items all now implemented (some inert pending items/PvP/map-authoring), the combat slice is complete; what
remains is the deferred PvP slice + the post-4a depth list (combat_design.md sec.9 Deferred).

**Resume-faction fix + creature-vs-creature aggression (user 2026-06-17).** (1) **Critical fix:** roll_creature
mirrored the template's faction/invulnerable onto the shared entity, but the RESUME path (gamedata.spawned_
creatures, run at every boot) did NOT - so after a reboot every creature streamed as faction traveler (wrong
nameplate) and, worse, compute_relationship saw enemy monsters as travelers -> neutral -> monsters stopped
aggressing the player. The resume path now sets entity.set_faction/set_invulnerable too. (2) **Town guards =
Combatant:** faction_label treats a faction-aligned CREATURE as a combatant (a guard), so Guard-Aresden/Elvine
read "Aresden/Elvine Combatant"; Guard-Neutral reads "Neutral". (3) **Guard retaliation:** the retaliation
gate is now `wander_radius > 0 || is_aggressive`, so a stationary aggressive guard fights back when struck (the
purely-passive dummy - wander 0 AND not aggressive - stays a still target). (4) **Creature-vs-creature
(combat_design sec.10):** the npc AI targeting was generalised to resolve a target that may be a PLAYER or a
CREATURE (decide_npc resolves position/map for either; tick_npcs strikes either via creature_attack or the new
creature_attack_creature). An aggressive creature now acquires the nearest HOSTILE player OR creature (new
nearest_hostile_npc), so guards hunt enemy monsters and a struck creature retaliates. (5) **relationship fix:**
compute_relationship's creature-target rule returned `enemy` for ANY enemy-faction target, which would make
enemy monsters attack EACH OTHER and read same-faction guards as foes; it now returns `friendly` for a
same-faction pair FIRST (two monsters, two same-town guards, an aresden player + aresden guard never fight),
matching sec.10's "same-faction creatures never hurt each other." This realises the previously-deferred
creature-vs-creature piece of the PvP/relationship work.

**/simplify cleanup pass (2026-06-17).** Code-quality consolidations after the combat work (no behaviour
change). (1) The resume-drift bug class is closed STRUCTURALLY: the template->instance init that roll_creature
and the resume loop both duplicated (the part that drifted and shipped the faction bug) is now one
`init_npc_from_template(npc&, tmpl, spawn)` factory that owns the entity faction/invulnerable mirror, so the
two paths cannot diverge again. (2) `npc.faction`/`npc.invulnerable` (duplicate state alongside the entity's
own) were removed - faction/keeper now live ONLY on the shared entity; the one reader (handle_attack) uses
`entity.is_invulnerable()`. (3) A shared `identity_of_player(const player&)` joins `identity_of_creature` in
relationship.h, replacing three hand-built player `combatant_identity` blocks (handle_attack, decide_npc,
client identity_of) so server + client cannot drift on what an identity contains. (4) The three near-identical
font glyph loops (draw_text / draw_text_scaled / _additive) collapsed to one private `draw_glyph_run` core +
thin forwarders, so the subtle device-space baseline-rounding logic lives in one place. Deferred (noted, not
fixed): abstracting an AI "combat target" over player-or-creature + merging creature_attack /
creature_attack_creature (settledness semantics differ; the PvP slice will reshape this anyway), and the
renderer's additive draw variants (inherent SDL blend-mode boilerplate).

**Combat feedback UI (client-only, 2026-06-16) - built BEFORE Phase 4 combat so the presentation channel
is ready.** All client-side (no wire/server change):
- **Floating DAMAGE NUMBERS** (`in_game_screen::spawn_damage_number` + a small rise list): anchored at the
  target's head world position, animated POP-in (ease-out-back scale overshoot, ~0.16s) -> graceful SLIDE
  up (ease-out-cubic) -> FADE over the tail, via a new `font::draw_text_scaled` (smooth sub-pixel scale).
  No combat yet, so a `DEF_CLAUDE_TESTING` click trigger (click a creature's silhouette) + an
  `HB_DAMAGE_DEMO` capture hook spawn test numbers; Phase 4 feeds real damage outcomes into the same call.
- **Colour (faithful, NOT red - user correction).** The original's damage text is colour-table entry [13]
  `RGB(85,85,8)` ("Yellow"), packed to RGB565, drawn at x2 brightness in 565-space (its colour "hack"):
  RGB(85,85,8) -> 565 components (10,21,1) -> x2 (20,42,2) -> bit-replicated to RGBA8888 = **(165,170,16)**,
  slightly alpha-blended (peak ~224/255). The 1:1 conversion preserves the original's luminosity loss; it
  is the authored value, not a guess (original/Client/Game.cpp:727, Misc.cpp ColorTransfer, DXC_ddraw.cpp).
- **FONT toggle:** the numbers render through the original sprite font (`sprite_fonts.pak`) OR the default
  TTF - a persisted `graphics_settings.damage_numbers_sprite_font`, toggled in-world with `u`.
- **NAMES:** a creature's `internal_name` (registry, by display_id) shown BELOW it and ONLY while the
  cursor targets it - the original's hover-to-see-the-name behaviour, kept faithful (the proper localised
  name cache is later; internal names for now).
- **PIXEL-PERFECT TARGETING:** `creature_hitmask` decodes each creature kind's entity pak into per-frame
  alpha masks (stb, lazy + cached per display_id) and tests the cursor against the actual SILHOUETTE with a
  >= 5px margin (the original used rect hit-boxes; this is the modernised version). It also yields the
  silhouette top, used to anchor labels/numbers above/below the sprite.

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

## object & entity shadows (BUILT 2026-06-15, user)

Map objects and entities cast a projected ground shadow that reproduces the original client's look.
User directives: match the original's angle, keep the shadow's base joined to the caster's base, offer
three modes (soft / crisp-soft / crisp) with a live visual toggle, and verify across multiple objects.

- **Faithful projection (exact port of `PutShadowSprite`).** The shadow is a runtime-projected silhouette,
  NOT authored shadow art. Each opaque source pixel `(ix, iy)` of a frame of height `szy` is placed,
  relative to the same draw anchor the sprite uses, at `x = pivot_x + ix + (iy - szy)/3` (a left-lean
  shear) and `y = pivot_y + (iy + 2*szy)/3` (a 3:1 vertical squash). The GEOMETRY is identical to
  `original/Client/Sprite.cpp` PutShadowSprite (C integer division truncates toward zero - matched
  deliberately). **One deliberate deviation (2026-06-15): sampling density.** The original darkened only
  every third source row (`iy += 3`) as a 1999 fill-rate shortcut; that subsamples thin features into
  DASHED, scribbly shadows for sparse/skeletal objects (carts, siege engines). Because we pre-bake the
  shadow texture, we sample EVERY source row and OR each group of three into one squashed shadow row (the
  true 3:1 downsample) - same geometry, but sparse objects read as SOLID shadows instead of dashes (a
  shadow inspector, `--start-screen shadow-test`, made this obvious on the catapult/siege objects).
  **Second deviation (2026-06-15): anchor the base to the CONTENT bottom, not the frame height.** Many
  object frames carry transparent padding below the art; the original's squash referenced the full frame
  height (`szy`), dropping the shadow `2*(szy - content)/3` px below the art - objects looked FLOATY (a
  full-set review of the first 8 inspector pages flagged dozens). So the shear/squash reference the lowest
  OPAQUE row instead of `szy`: the base lands on the art with zero shear, padding or not. Solid objects
  (content fills the frame) are unchanged.
  **Third deviation (2026-06-15): a longer, stretched-left cascade (art direction, user).** The original's
  1/3 squash + 1/3 shear (a 45-degree, 3:1 lean) reads too short and steep on non-tree objects - rocks
  looked "floating", A-frame legs looked unaligned. The shear/squash are now explicit tunable factors
  (`shadow_shear_factor` ~0.60 left-lean, `shadow_vertical_factor` ~0.42 band height) so the shadow
  cascades further UP and to the LEFT onto the ground (light assumed upper-right) - the look the user liked
  on trees, longer and more to the side, consistent across object types. Values are art direction, tuned by
  eye in the inspector.
  Consequence: the base (foot) rows have zero shear and the
  largest projected y, so the shadow's base coincides with the caster's foot anchor BY CONSTRUCTION (base
  connects to base), the silhouette squashes into a band under the feet, and it leans down-and-left (light
  from the upper-right) exactly as the 1999 client did. The PutShadowSpriteClip near-screen-edge variant
  is not needed (we do not clip to a tiny 800x600 backbuffer).
- **Faithful darken with NO new blend mode.** The original darkened the ground to ~1/4 (`(dst & mask) >> 2`).
  We deliver the identical result by drawing a PURE-BLACK sprite whose per-pixel alpha is the silhouette
  coverage scaled by `shadow_darkness_alpha = 191` (~0.75): under the existing SDL over-blend,
  `dst*(1 - 0.75*cov)` = `dst*0.25` at full coverage - mathematically identical to the 1999 math, so the
  user's "faithful darken" choice needed no renderer surgery (the earlier "needs a darken blend mode"
  assumption was avoided).
- **Three "contact-hardening" modes (user choice).** `shadow_mode` = off / crisp / crisp_soft / soft, a
  persisted `graphics_settings` field (default **crisp**, the authentic look). The base (contact point at
  the feet) is ALWAYS sharp; only the far tip softens, by a per-row blur radius that ramps from 0 at the
  base to the mode's maximum at the tip (crisp 0 px, crisp_soft 2 px, soft 5 px). This matches the user's
  "contact-hardening" model (sharp base, distance softens) rather than a uniform blur.
- **Scope: only UPRIGHT things cast; data-driven from the registry category (revised 2026-06-15 after
  review).** Whether a map object casts a shadow is a per-object property of its registry **category**:
  only `object` and `tree` cast; `decal` (grass/flowers/ground detail) and `building` (wall/roof/floor
  parts) do not, plus a small flat walk-on **override list** (bridges/platforms, e.g. 268/282) that share
  the size/pivot bucket of real upright objects and so cannot be told apart geometrically. This is baked
  from `object_registry.json` into a generated table (`object_shadow_table.h`, by
  `gen_object_shadow_table.ps1`) the client indexes by `display_id` - so the client needs no registry at
  runtime, and `object_casts_shadow(display_id)` is the single shared gate for the in-world draw and the
  inspector. Of 1462 objects, **613 cast** (573 object + 42 tree - 2 overrides). This REPLACED the first
  cut, which detected decals client-side by a 32x32/zero-pivot frame signature and kept a hand-curated
  flat-structure list - the category table is the general source of truth (a full-set review flagged the
  whole `building` class as wrongly casting). Regenerate the table when the registry grows; an id past the
  table casts by default. Trees use the projected silhouette, NOT the original's hand-authored TreeShadows
  art (that pak stays dropped). Entity body sprites cast from the BODY layer alone (the dominant
  silhouette; hair/equipment do not cast), matching the original's body-only shadow call site.
- **Client-only, runtime-built (follows the `tile_atlas` precedent).** Shadows are a pure presentation
  feature: NO server, protocol, or asset-pipeline change. `shadow_caster` (`projects/client/shadow.*`)
  decodes the source paks' alpha once (resident), then lazily projects + blurs + uploads a small black
  shadow texture per `(sheet, frame)` on first draw and memoizes it; a mode change drops the cache so it
  rebuilds lazily for the new mode (only on-screen shadows pay the rebuild, so the live toggle stays
  smooth). `in_game_screen` owns the object `shadow_caster` (from objects.pak); `entity_renderer` owns a
  per-sex body `shadow_caster`. Each caster's shadow is drawn just before its own sprite in the existing
  depth-sorted pass, reproducing the original's interleaved shadow-then-sprite order; positions ride the
  same camera/zoom transform.
- **Live visual toggle (user request).** A SHIPPING `o` key cycles off -> crisp -> crisp_soft -> soft,
  persists to client.json, and shows a brief on-screen "Shadows: <mode>" label (text in `lang.json`,
  `world.shadow.*`). (Distinct from the DEF_CLAUDE_TESTING debug overlays; the shadow feature itself is
  shipping, not gated.)
- **Verified by screenshot across multiple objects (user request).** Captured off / crisp / crisp_soft /
  soft on a live server-streamed scene: lamp-post props, a large cherry tree, the player entity all cast a
  correctly-angled (down-left, squashed) shadow joined at the base; grass decals cast none; the soft modes
  feather the tip while the base stays sharp. An off-vs-crisp pixel diff isolated the shadows to confirm
  shape and exclusion. (A back wall whose base sits at the screen top projects its shadow up-left off the
  view, which is correct.)
- **Known follow-ups (not blocking):** the source paks are decoded twice at load (once for the GPU sprite,
  once for the shadow alpha) - acceptable one-time cost, could share a decode later; the lazy shadow-texture
  cache is unbounded over a session (small, bounded by distinct frames seen); animated/additive objects are
  still v1-static; per-object Y-sort of shadows vs all entities is the existing player-row split.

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
