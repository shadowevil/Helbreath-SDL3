# helbreath remake — decisions & design directions

Living ledger of every decision made for the ground-up remake. Updated as decisions land.
Last updated: 2026-06-13.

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
| `projects/` | **all our MSBuild projects**: `shared/` (static lib: net, game, util), `client/`, `server/`, `loginserver/` (deliberately separate), `tools/` (paktool, asset compiler to come), `props/common.props` (shared MSBuild settings) |
| `external/` | third-party libs; opt-in only via per-lib `external/<lib>/<lib>.props` import |
| `assets/` | restructured assets — the new source of truth, **compiled** from originals by tools |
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

## server data architecture (settled 2026-06-11)

**Three SQLite databases** (vendored amalgamation in `external/sqlite`, public domain):

| database | owner / writer | contents |
|---|---|---|
| `player.db` | loginserver (accounts), game server (characters) | accounts, characters, items on characters, stats — ACID transactions make character saves atomic (kills dupe/corruption classes by construction) |
| `gamedata.db` | edited offline via DB editors; servers read at boot | static game content: item/NPC/magic/skill tables, drop tables, + per-map static config (spawns, mob gen, limits, BGM/location, day-night) keyed by internal name — user ruling: DB over JSON files (Excel-like editing, queryable) |
| `world.db` | game server | persistent world state: ground items, spawned NPCs — survives reboots/shutdowns; also the map-derived **objects and teleport tiles** imported from the conversion sidecars (see *map data & .map format*) |

- WAL mode; one writer per table domain; same-host multi-process access is safe.
- **Schema versioning from day one**: every db carries `schema_version`; idempotent
  migrations run in code at boot.
- **Access layer (user spec)**: no raw SQL at call sites — a structured wrapper
  (`shared/db`) with explicit insert/update/remove/select methods taking field maps and
  condition structures; SQL is constructed internally with bound parameters (predefined
  DDL lives only inside the migration module).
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
  only shared timing constant is the request timeout (`shared/net/timing.h`). Players
  feel genuine network and server time, nothing staged.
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
  spiral of death). The network pump and the DebugAgent harness command pump live here,
  pumped once per frame.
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
- Later: SDL3 `SDL_SetRenderLogicalPresentation` for upscale-to-any-window (equivalent of the
  old SFML render-texture approach). Aspect-ratio policy deferred.
- **Main loop**: fixed-timestep accumulator; non-blocking network pump every frame; present is
  the only blocking point. Rendering must never starve simulation/networking.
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
  (`_CalcMinValue`: `dst - src` floored at 0). All map to SDL3 blend modes
  (ADD + alpha-mod 64/128/179 reproduces 25/50/70 exactly; custom compose for subtract).

## asset pipeline

- **Runtime image format: PNG** (lossless, alpha baked in). PNG decode dependency: stb_image
  suggested (fits header-only external pattern); not finalized.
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

Claude must be able to drive the running game for testing: click UI, move character, equip
items, screenshot the window, query state. Constraints and design:
- **Invisible to user builds**: separate build configuration (e.g. `DebugAgent`); harness shim
  compiled only under that config's define. Debug/Release contain zero harness code.
- Thin in-game command server on local IPC (named pipe / loopback TCP), pumped once per frame
  next to the network pump. All logic lives in a separate `tools/gamedriver` CLI.
- Capabilities: framebuffer screenshots → PNG; semantic state queries (JSON); input injection
  at the game's input-event layer (not OS-level); frame-step/seed control for determinism.
- Server gets the same pattern later (spawn/teleport/give-item test commands).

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

- All 326 original paks swept with paktool: 322 parse with empty-sprite tolerance
  (all 8bpp BMP); 4 invalid-signature anomalies flagged in place (`MHelm3`, `NWHelm2`,
  `NWHelm4`, `WFireBow`). All 323 PNG paks parse (all PNG).
- Structure 1:1 verified for 316/317 comparable pairs (sole mismatch: Wyvern frame count).
- Sweep tooling + CSVs: `build/pakverify/` (incl. `pakerrors.log` from the resolved quarantine).

## entity architecture (2026-06-12)

- **Shared simulation core** (`projects/shared/game/`): `entity` base class owns all
  general entity logic - identity, tile position, direction, the action state machine
  and animation clock. `player` derives from it; future npcs/monsters likewise. The
  client and server compile the SAME code, so action timing and frame math can never
  drift between them (user requirement: the math must line up).
- **One action enum** (`entity_action`, 12 values = the 12 sprite action sheets)
  replaces the original's ~5,000-line per-action `DrawObject_On*` region; the enum ties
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

- **Compiled `.map` format** (`assets/maps/<name>.map`, produced by assetc; one shared
  reader in `shared/`). Fixed little-endian header: magic `HBM1`, format version, internal
  name, width/height `u16`, content hash, section table `{id, flags, offset, stored size,
  raw size}`; then per-section deflate (compress via stb_image_write zlib, decompress via
  stb_image zlib — zero new dependencies).
- **Tiles and tile attributes only (user directive 2026-06-13).** Planar sections:
  `floor_id` (`u16`), `floor_frame` (`u16`), `attributes` (`u8`, named flag bits), and
  `provenance` (JSON: source file, MD5, assetc version). **No object plane, no region plane,
  and no teleport flag** — the `.amd` object id/frame data is read only for provenance during
  conversion, never emitted into the `.map`.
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
  Display names live in `lang.json` (`map.<name>`); numeric wire ids live in the map registry
  cache blob (id ↔ name ↔ content hash), never in map files — mirrors the item-system pattern.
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

**DB role correction (SUPERSEDES the table in *server data architecture*, user direction).**
The roles of `world.db` and `gamedata.db` are swapped from the earlier description:
- `player.db` - durable player data: accounts and characters, plus per-character /
  per-account **sub-tables** (position now, items/skills later) so no single table bloats.
  Every child table carries `<parent>_id ... ON DELETE CASCADE`. Owned by loginserver
  (accounts) and the world server (characters + sub-tables).
- `world.db` - durable **developer-authored static definitions**: item store, NPC store,
  game-object store, general data logic, and the **map registry**. Written rarely (admin/dev
  "subtle changes", e.g. toggling a map active). The imported static map object/teleport
  definitions from the conversion sidecars belong here too.
- `gamedata.db` - the **live runtime game state**: currently spawned NPCs, ground items,
  current server time. Written constantly; it is a cache/override layer over world.db's
  definitions and is **regenerated from world.db when absent** (it can be deleted safely).

**Schema as versioned `.sql` files (user directive).** All schema (and required seed data)
lives in versioned `.sql` files under `assets/db/<database>/` (e.g. `0001_accounts.sql`).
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
converted -> `assets/maps/default.map` (283 KB -> 17 KB, ~94% smaller); the remaining 78 maps
are added one at a time later (the code is general, only default is exercised now). The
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

Known follow-ups, separate from the enter-game logic: (1) full map-tile rendering (needs the
floor-id -> sprite registry + tile renderer); (2) a player-sprite layer-offset in the shared
entity compositor at certain stand frames (a rendering/asset detail surfaced on the in-world
screen - the test screen is the place that validates general player rendering); (3)
duplicate-login enforcement and save-on-logout position writeback; (4) login<->world channel
auth hardening (shared secret).

## map tile registry + single tile_id encoding (2026-06-13)

Map tile storage is decoupled from the original sprite load order via a stable **tile
registry** (the same indirection the item system uses for `"full_helm"`-style ids). User
directive: 1:1 faithful `.amd -> .map`, a registry that is the single source of truth, and
a conversion table so converted maps stay true to the source.

- **Tile registry (source of truth), built MAP BY MAP (user directive).** The registry
  (`assets/maps/tile_registry.json`) is the persisted, **append-only** source of truth,
  grown one map at a time rather than in a single global sweep. Processing a map enumerates
  its distinct ground tiles - a distinct tile = a unique `(original floor_id, frame)` pair -
  and appends any newly-seen pairs as the next free **`tile_id`** (reusing ids for pairs
  already registered, so tiles dedup across maps). Each entry is
  `tile_id -> { floor_id, frame, pak, sprite, category }`; the `pak`/`sprite` (provenance) is
  resolved from the original load order (a clean-tile band table mirroring `MakeTileSpr`).
  Stability comes from the file being persisted - existing `tile_id`s never move; new maps
  only append. This replaces the 1999 client's hardcoded load-order array with explicit,
  ownable data. (Totals across all 79 maps, for scale: 258 distinct floor sprites, ~43,581
  distinct `(floor_id, frame)` pairs; `default` alone uses 20 floor ids / 2,131 pairs.)
- **32x32 only; non-32x32 ignored (user directive).** Only frames that are exactly 32x32
  are tiles. A floor cell whose source sprite is not a 32x32 tile - a building/object part
  the original chopped into the floor layer (e.g. the `Tile370-381 / 382-387 / 422-429`
  building paks) - is **ignored**, stored as `tile_id` 0 ("no tile"), and revisited when
  objects are tackled. The clean-tile band table excludes the object/tree/shadow ranges and
  those building paks; overlapping superseded paks (`Tile462-475 / 474-488 / 523-532`) were
  never in the original load order, so they are discarded. `default` has zero ignored cells.
- **Single `tile_id` per tile in the `.map`.** The compiled `.map` stores ONE `tile_id`
  (u16) per tile instead of the original two values (`floor_id` u16 + `floor_frame` u16) -
  lossless via the registry, and **2 bytes smaller per tile**. `u16` suffices (~43,581 used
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
- **Re-working tile art is then a pure registry/art job.** The ~258 underlying tile sprites
  can be re-skinned or reorganized without touching any map: maps key on stable `tile_id`s,
  the registry binds `tile_id -> (sprite, frame)`, and only the art binding (and the atlas)
  changes. Maps never break; `tile_id`s never move.

**H1 BUILT (2026-06-13).** The shared `tile_registry` module (append-only load/save +
`(floor_id,frame)<->tile_id` lookup, `category` field) and the registry-driven `.amd -> .map`
converter are done; the `.map` format is now HBM1 v2 (single `tile_id` plane). `default` is
converted map-by-map: 28,900 tiles, 2,131 registered, 0 ignored, round-trips tile-for-tile,
283 KB -> 14.5 KB (95% smaller). Gated by `projects/tools/scripts/map_convert_verify.ps1`.

**H2 BUILT (2026-06-13).** Runtime tile art is one compact pak (`assets/sprites/tiles.pak`)
built from the registry by `assetc tiles <registry> <out.pak> [tiles_dir]`: exactly the
registered tiles, in `tile_id` order, each a 32x32 **opaque** cell (no colorkey - tiles are
solid ground), split across sprites of at most `tiles_per_sheet` (= 1000, the pak frame cap)
and grid-packed. A `tile_id` resolves to its `(sprite, frame)` cell arithmetically via
`hb::shared::game::tile_sheet_cell_of` (shared by the tool and the client, in `tile_registry.h`)
- no extra table. Chosen over an opaque 1:1 copy of whole source paks because that shipped the
non-tile cells we explicitly ignore (~32 MB vs ~6.6 MB; e.g. `maptiles4` carried 5.9 MB to
deliver 36 tiles). `default`: 2,131 tiles across 3 sheets, 6.6 MB (smaller than the 8.7 MB of
raw tile pixels, thanks to PNG), every `tile_id` verified to round-trip to a 32x32, fully
opaque, pixel-identical cell. Gated by `projects/tools/scripts/tile_art_verify.ps1`.

**H3 BUILT (2026-06-13).** The client draws the ground. `tile_atlas` (client) builds the per-map
GPU atlas: from `assets/sprites/tiles.pak` and the distinct `tile_id`s a map uses, it decodes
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
overlay showing vsync-capped frame rate, the real per-frame *draw* time measured inside `render()`
(uncapped by vsync, so it reflects true cost), and the tile-draw count; and a whole-map overview
(toggle `v`, default off) that scales the entire map to fit via a new debug-only renderer
`set_render_scale` (SDL_SetRenderScale) and draws every tile - the worst case. Perf finding on
`default` (170x170): normal radial play draws 613 tiles in ~0.32 ms; the whole map is 28,900 tiles
in ~15.6 ms (~0.54 us/tile, ~47x tiles -> ~49x time, i.e. linear in unbatched draw calls). So the
radial viewport has ~50x headroom, and the whole-map worst case nearly fills a 60 Hz frame - a flag
that batching would matter only if a single frame ever needs to draw on that scale (it does not).

**Minimap (REAL_MINIMAP feature flag).** A WoW-style, player-centered, zoomable minimap in the
top-right corner, entirely behind a C-style `#define REAL_MINIMAP` (`projects/client/real_minimap.h`)
so it can be compiled out / scrapped cleanly (the renderer's `draw_scaled`, the `mouse_wheel` event +
window translation, the in-world wiring, and the whole `minimap` module are all `#ifdef`-guarded;
verified the client builds with the flag defined AND undefined). v1 is the **baked-overview tier**:
`minimap::build` bakes the whole map once into a single overview texture, box-downsampled from the
runtime tile cells at an auto-resolution `pixels_per_tile = clamp(2048 / longest_map_side, 1, 32)` -
so the overview is bounded to <=2048x2048 (~16 MB); a map larger than 2048 tiles/side is declined
(logged) rather than baked unbounded. `default` -> 2040x2040 @ 12 px/tile. Each frame `draw()` blits
the part of the overview around the player into the widget, clamped to the overview bounds and clipped
to the widget (only the relevant area, never the whole image); the player sits at the widget center.
Mouse-wheel zoom (on-screen px/tile, clamped to [1, bake px/tile] so the bake never upscales into
blur) fires only when the cursor is over the widget. **Why not full-res / single 8k bake:** full 32px
detail for the 500x500 worst case is ~1 GB and at the GPU texture-size ceiling; a single 8k bake is
~64-256 MB and mostly wasted. The bounded bake + a future **live-from-atlas detail tier** (render the
visible tiles straight from the per-map atlas when zoomed in - the finest "chunk", already GPU-resident,
seamless, pixel-perfect) gives accurate-at-max-zoom with ~16 MB; explicit chunked pyramids are only
needed beyond this scale. The live-tile tier is the planned v2. Built with an adversarial multi-agent
review pass (4 confirmed findings fixed: an OOB-read guard on malformed cells, the unbounded-large-map
budget guard above, cursor-gated wheel zoom, and named marker constants).

*Bake perf + downsample decision (measured 2026-06-14 on a temporary `middleland` 524x524 test bed,
then reverted).* The minimap **draw** is ~free (~0.02 ms, one scaled blit), but the **bake** is the
cost: ~2.3 s on a 524x524 map (the box-average reads every source pixel of all ~274k cells). A
side-by-side of **box-average vs point-sample** downsampling settled the method: at high bake
resolution (small maps, 12 px/tile) they are indistinguishable, but at low resolution (big maps,
3 px/tile - exactly where the bake hurts) point-sample is visibly grainy with distortion/tile-line
artifacts. So **box-average is kept** (fidelity wins; point-sample rejected). Speed is therefore a
*future*, quality-preserving job, in preference order: **(1) disk-cache the baked overview, invalidate
on map/tile change** (makes the ~2.3 s a one-time-ever cost per map - the chosen future direction);
(2) lazy per-chunk baking near the player + a background-baked coarse whole-map base; (3) share the
tile-sheet decode between the atlas and the minimap. None implemented yet - v1 bakes box-average,
synchronously, on map entry.

**Minimap REWORKED to 3 modes + incremental coarse base + live-atlas (2026-06-14).** Supersedes
the v1 single-overview/continuous-zoom design above. Now: **three discrete zoom modes** cycled by the
wheel - **one chunk** (closest), **2x2 chunks** (default), **full map** (a "chunk" = `minimap_chunk_tiles`
= 32 tiles). Zoomed-in modes are **player-centered** and drawn **live from the per-map atlas** (the
chunk-sized window slides with the player, straddling up to four chunks seamlessly - no per-chunk
textures, nothing pre-baked). Full-map mode shows the whole map **fit to the widget** (no black bars
on square maps) with the **cursor moving freely** to the player's real position, drawn from the coarse
base. The **coarse base** (whole map at <=8 px/tile, box-averaged) is baked **incrementally** - a band
of rows per frame (`coarse_fill_frames` = 150) with progressive re-upload - so **map entry never
freezes**: the ~2.3 s middleland bake became ~12 ms/frame filling in ~2.2 s in the background while the
live near-view is instant. **Shared decode** (a `tile_sheet_set` decoded once, used by the atlas then
moved into the minimap for the coarse bake) cut the total bake to ~1.45 s and removed the double
decode. Memory: coarse base capped ~4 MB (freed once baked) + the atlas (already resident); no per-tile
textures. Box-average kept (point-sample rejected). Verified on `default` and `middleland` (524x524)
via the DEF_CLAUDE_TESTING server-less `ingame-test:<map>[,<mode>[,<x>,<y>]]` entry. Adversarial review
pass: 8 low findings fixed (free coarse buffer, guard `<chrono>`, named literals, no zoom sentinels).
Future: a true worker-thread bake and on-disk cache (invalidate on map/tile change) remain options.
**The REAL_MINIMAP feature flag was removed (2026-06-14)** once the approach was confirmed: the minimap
is now unconditional client code (the `draw_scaled` renderer primitive and the `mouse_wheel` event are
likewise permanent). Verified the client builds and renders without it.

**Objects - future plan (designed, not built).** The map object layer (the `.amd` object
ids/frames, currently split to the `<name>.mapobj.json` sidecar at conversion) gets the
SAME treatment when objects are tackled: an **object registry** that is the stable source of
truth, with objects referenced by a stable **display id** that maps directly to the desired
object - mirroring the item system's display ids. The object sidecars / world.db object rows
will key on the display id, decoupled from the original `object_id` load order, and an
object atlas can be built the same way. Not built now - tiles first; this note exists so the
intent is clear when objects come up.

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

**Movement build plan (phased).** Part A (no net): P0 interpolation-alpha plumbing; P1 entity move-state
+ direction enum + `direction_to` (cardinal-biased); P2 camera class + continuous slide; P3 smooth
camera follow + attach/detach (+ debug free-cam). Part B (no net): P4 input (click-to-move + right-click
facing ~100ms) + shared A\* pathfinder + debug path viz (path=light green, sliding-into=dark green,
requested=light red, confirmed=yellow). Part C: P5 move protocol + server per-step validation + tile
ownership + optimistic prediction/reconcile (+ scaffold AOI + tile-claim hooks). Part D: P6 remote
entities + interpolation + AOI/interest-center + tile-claim race layer; P7 NPC AI track. Verify gates at
end of P2 (slide), P3 (camera), P4 (controls+pathing), P5 (networked). Phases 1-4 verify solo via the
DEF_CLAUDE_TESTING `ingame-test:` harness; 5-7 via the server harness.

**Movement build status (2026-06-14).** P0 BUILT: `interpolation_alpha` is computed by the main loop
and plumbed to screens via `screen_context`. P1 BUILT: `shared/game/direction.h` (8-way enum 0-7
clockwise, south=4 default facing; `direction_delta`; cardinal-biased `direction_to`); `entity` gained
`start_move`/`is_moving`/`move_progress` and a slide origin (`from_tile_x/y`) - the destination tile is
authoritative immediately (tile-true) and the slide is render-only; the old `direction()` getter was
renamed `facing()` to free the type name. P2 BUILT: a single client-side `camera` (`projects/client/
camera.h/.cpp`) owns the world<->screen transform (`origin_x/y` for seam-free tile blits,
`to_screen`/`to_world`); `in_game_screen` centers it on the player's interpolated position each frame
and draws ground + entity through it, so the character slides smoothly tile to tile at 0.544 s/tile
walk with the view scrolling to follow. Sim-tick constants now live in `screen.h` (one source of
truth). Verified via the `ingame-test:default,autowalk` harness (12 even-paced tile steps; world
scroll + centered walk confirmed in screenshots). The walk sprite faces east during an eastward walk
(direction enum -> sheet facing looks correct). NOTE (not a movement bug): a prone/booted "fallen
figure" appears on the ground near spawn - isolating it by disabling the entity draw shows it is
GROUND-TILE DECORATION baked into the converted map art (several are scattered across `default`), not
the player sprite and not the camera. It is visible in the baseline `enter_world.png` too. Tracked as a
tile-art/asset-pipeline question for later (some original ground tiles depict objects/debris); does not
block movement. P3 BUILT: the `camera` gained a follow target - `follow(entity&)` / `set_free_position`
/ `pan_free` - and a framerate-independent eased follow (exp smoothing, responsiveness ~25/s ->
~2-4px trail while walking, settles to dead-center on stop) with a snap guard for teleport-sized jumps
(>1.5 tiles). The entity render-center math moved into a shared `entity_render_center` free function so
the camera (follow) and the screen (entity draw) agree; each entity draws at its own interpolated
position, so the eased camera may trail it by a pixel or two (player leads slightly in the travel
direction). Debug free-cam (DEF_CLAUDE_TESTING): `c` detaches/re-attaches, arrow keys pan. Verified via
the autowalk harness (player tracks centered, world scrolls seamlessly). FEEL DECIDED (2026-06-14, user):
follow uses AUTHENTIC HARD-LOCK - the player stays dead-center while the world slides (no off-center
lead); the eased follow + snap guard is retained ONLY for the detached free-cam / observer. P4 BUILT: shared
`shared/game/pathfinding.h/.cpp` - a `passability` oracle (injected) + `find_path` (8-connected A*,
octile heuristic, integer 10/14 costs, FAITHFUL corner-cutting, node-budget cap, path-to-nearest when
the goal is unreachable) + greedy `next_step_toward`; `direction_from_delta` added for exact path
steps. Client: `map_passability` (in-bounds AND not blocked AND NOT water - the deviation), left-click
-> `tile_at_screen` -> `issue_move_to` (A* path) -> `advance_along_path` walks it one tile per slide;
left-hold re-paths toward the cursor each ~1s (skips when the goal tile is unchanged; full prefix-splice
optimization still deferred); right-click/hold faces the cursor (cardinal-biased, ~100ms throttle);
proactive re-validate re-paths when the next tile turns unwalkable. Debug path overlay ('p'): planned
tiles light green, the tile being entered darker green (requested/confirmed colors arrive with the
network in P5). Verified via `ingame-test:default,pathto[,gx,gy]`: clear paths == straight-line,
REACHED-with-detour around obstacles (e.g. 25-tile goal -> 28-step route), and partial-to-nearest for
walled-off far goals. P5 BUILT: networked server-authoritative movement. Protocol adds `move_request`
(client: stepping from one tile to an adjacent one - sequence, from, to, direction, running),
`move_confirm` (server: step accepted), `move_reject` (server: snap-back to the authoritative
tile/facing). A shared `map_data::is_passable` (in-bounds AND not blocked AND not water) is used
identically by the client pathfinder/prediction and the server validation so reachability can never
disagree. Server (`world_runtime::handle_move`): validates origin-matches-authoritative, single-tile
adjacency, facing matches the step delta, destination passable, and an anti-speedhack floor (0.18 s,
below the run cadence), then advances its authoritative entity and confirms - else rejects with its
tile. Client: predicts each step immediately (optimistic), reports it, caps unconfirmed steps at 6 (the
in-flight window), retires them on confirm, and on reject SNAPS (not lerps) to the authoritative tile
and stops. Tile-ownership / broadcast hooks are marked TODO in handle_move (need remote entities - P6).
Verified end-to-end via `move_protocol_verify.ps1` (login+world+real client through enter+auto-walk):
8 steps accepted, 0 rejects, 0 snap-backs. NOTE: networked tests must run the client in REAL TIME (not
--frames) - a frame-limited capture advances the sim faster than wall-clock and trips the server's
real-time anti-speedhack floor. P6 BUILT: remote entities + AOI streaming + tile-claim. Protocol adds
`entity_appeared` (object id, tile, facing, appearance, name), `entity_moved` (object id, destination
tile, facing, running), `entity_vanished` (object id). Server keeps a per-connection interest set
(`known_ids`); the interest CENTER is locked to the player's own authoritative position (anti-maphack;
role-gated open center for admin/observer is the documented future hook), with a 20-tile Chebyshev
interest radius (past the client's 14-tile render margin). `broadcast_move` reconciles every other
session on each accepted step (appeared when newly in range, moved while known, vanished when it leaves);
`announce_enter`/`announce_leave` handle spawn/disconnect. Tile-claim: `handle_move` rejects a step whose
destination is occupied by another entity (two movers racing one tile -> first serviced wins, second
snaps back). Client: `entity::slide_to` (absolute-destination slide) drives a map of remote entities
advanced by the same move-state machine, so remotes slide between tiles exactly as smoothly as the local
player, drawn through the camera at their interpolated positions. Verified via
`move_two_clients_verify.ps1` (two real clients): mutual appearance + the stationary client received all
8 of the mover's streamed steps. The tile-claim/occupancy branch is implemented and code-verified (a
deterministic two-mover collision is impractical to orchestrate with diverging auto-walkers headlessly,
so it is not independently integration-tested). P7 BUILT: server-driven NPC AI (server-only - NPCs
broadcast through the same entity_appeared/moved/vanished messages clients already render). New
`projects/server/npc.h` (data struct: shared `entity` + spawn anchor, wander/aggro/leash radii, pacing,
ai_state {wander, chase, returning}, target id, current path). `world_runtime` owns `m_npcs` + a seeded
PRNG and a behaviour tick: dormancy culling (an NPC only thinks while a player is within
activation range), a re-decision interval (~0.5 s), and a walk-cadence step gate. State machine:
WANDER (random reachable tile within wander_radius of spawn via shared A*) -> acquire nearest player in
aggro_radius -> CHASE (re-path toward the target each decision) -> RETURNING (target lost / leashed
beyond leash_radius / NPC strayed too far -> A* back to spawn -> wander). NPCs pathfind with the SAME
shared A* and respect terrain + tile occupancy (generalized `tile_occupied` now covers players AND
npcs; player moves are blocked by npc tiles and vice-versa). AOI generalized: `stream_to` reconciles
any subject (player or npc) into a client's interest set, so npcs appear/move/vanish for nearby players
exactly like remote players. Spawn data is a first-cut hardcoded handful near the start map's spawn
(per-type world.db authoring + the dev waypoint route are the documented follow-ups; the behaviour is
the substance and scales via dormancy + throttled re-path + the node-capped A*). Verified via
`move_npc_verify.ps1` (one standing client): 2 NPCs spawned, chased the player (4 acquisitions across
two distinct targets), client streamed both and saw 8 NPC moves - and the chase->target-lost->return->
re-acquire path was exercised for real when the seeding probe's transient session disconnected mid-test.
All 7 movement phases (P0-P7) are now BUILT and verified. Remaining movement follow-ups (not blocking):
data-driven NPC authoring in world.db + dev waypoint routes; the full tile-claim contention integration
test; the re-path prefix-splice optimization; NPC crowd spacing (combat-era); running/stamina.

**Post-P7 refinements (2026-06-14, user).** (1) Authentic right-click: the right button no longer turns
the character mid-move. While MOVING, every tile boundary checks whether the right button is held - if
so the walk STOPS at that tile (path cancelled); facing is only changed once the character is at rest
(then a held right button turns it to face the cursor, throttled). Standing still + right-click turns in
place immediately. (A held LEFT button no longer re-issues movement while the right button is held, so a
stop command always wins.) Implemented in `advance_along_path` (the per-tile stop) + `update`/
`handle_event` (facing gated on not-moving). (2) NPC spawning is currently DISABLED (the `spawn_npcs()`
call in `world_runtime::run` is commented out) to focus on single-player movement feel - the AI is
intact and re-enables in one line. Also flagged for re-enable: a remote entity that stops keeps looping
its walk animation (the entity stream has no "stopped" signal yet) - fix before NPCs/other players
return. (3) Stop backtrack fixed: `entity_render_center` now returns the entity's tile position
directly when it is NOT moving, instead of lerping from_tile->to_tile. The old code lerped using the
freshly-started stand action's clock (elapsed 0 -> progress ~0), so on any stop the view snapped back a
tile and re-slid forward over the stand duration (a visible camera/player bounce, reported by the user
on right-click hold; it affected every stop, including normal arrival). Verified: ground is static
across the just-stopped and settled frames (18/4900 px differ = noise). Also made the local test player
stay drawn after it stops (`m_local_player_visible`) so stops are observable headlessly. (4) Running
with the original's hotkeys: HOLD SHIFT runs, CTRL+R toggles running without shift. Both obey
"activates on full tile arrival" - the effective run state (`shift_down || run_toggle`) is read ONLY
when a step starts (in advance_along_path / the autowalk driver), so a mid-slide change never flips the
tile in progress (no sub-tile toggle). Shift is HELD state with no usable key event (mouse events carry
no modifiers, there is no key-up event), so it is POLLED each frame: `window::current_modifiers()`
(SDL_GetModState) -> `game::set_input_modifiers` (new virtual, called by the application loop) ->
`screen_context::shift_down/ctrl_down`. Ctrl+R is a discrete key-down combo (added key_code `r`; uses
the event's ctrl flag). The run step picks `entity_action::run` (0.304 s/tile) vs walk_peace (0.544);
the networked move carries the running flag and the server's anti-speedhack floor (0.18 s) already
admits the run cadence. Verified via local `autowalk` vs `autorun` step cadence (~330 vs ~190 ms/step,
ratio 1.74 ~ the 1.79 action-duration ratio). (5) Run/walk animation now uses a CONTINUOUS animation
clock. Previously `entity` drove BOTH the per-tile slide and the animation frame from one clock
(`m_action_elapsed`) that resets every tile-step; combined with the 60Hz boundary overshoot, frame 0
was re-held ~2x at each tile seam (~11% of the short 304ms run cycle), reading as a per-tile
hitch/"flip to a stop pose" - much more visible on run than walk. Fix (diagnosed by a workflow,
confirmed against the 1999 client's continuous `m_cOwnerFrame`): added `entity::m_anim_elapsed`, a
second clock that advances every tick but resets ONLY on a genuine action change (or any one-shot
entry), guarded by `next != m_action || !timing_of(next).loops` in `start_action`; `animation_step()`
now reads it while `move_progress()` keeps the per-step `m_action_elapsed` (slide unchanged). Purely
cosmetic + shared (client/server byte-identical; server never calls animation_step, so the
authoritative sim is unaffected). Verified: the run step sequence flows continuously across tile seams
with no frame-0 re-hold (only the uniform 60Hz quantization remains).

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

## open questions

- git init timing; assets tracking strategy (LFS vs untracked) — heavy `reference/` items
  currently gitignored pending the same decision.
- `assets/` starting state (copy originals vs converted-only).
- Tests project (yes/no/when).
- PNG decoder final pick (stb_image vs SDL3_image).
- Wyvern's 64 missing frames: recover from original or accept.
- Diagnose the 4 invalid-signature paks (in `original/Helbreath/SPRITES/`, flagged above).
