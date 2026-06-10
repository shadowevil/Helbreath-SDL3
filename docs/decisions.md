# helbreath remake — decisions & design directions

Living ledger of every decision made for the ground-up remake. Updated as decisions land.
Last updated: 2026-06-10.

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

## scope: fork features and modernized systems (user directive, 2026-06-10)

`original/` is community-fork lineage (Snoopy 3.51/3.82 client, modified HGServer 2.24b), not
vanilla 1999 — see `docs/analysis/readme.md` provenance note. The remake wants **the logic,
not the bells and whistles**:

- **Cut (fork additions, non-standard)** — initial list, grows as refined docs tag more:
  enchanting system, NPC health bars, ground item names. Refined analysis docs tag every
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

- **Wire-protocol byte compatibility: YES.** The 1999 binaries are the correctness oracle.
  TCP kept (UDP analyzed, rejected — genre mismatch). Permitted improvements: TCP_NODELAY,
  one coalesced send per tick, framing+version, rate limiting. `shared/net` API is
  messages-with-delivery-class so transport stays swappable.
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

## open questions

- git init timing; assets tracking strategy (LFS vs untracked) — heavy `reference/` items
  currently gitignored pending the same decision.
- `assets/` starting state (copy originals vs converted-only).
- Tests project (yes/no/when).
- PNG decoder final pick (stb_image vs SDL3_image).
- Wyvern's 64 missing frames: recover from original or accept.
- Diagnose the 4 invalid-signature paks (in `original/Helbreath/SPRITES/`, flagged above).
