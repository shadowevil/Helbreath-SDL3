# Client migration: .pak -> .hba

Research + implementation plan for replacing the 1999-ported `.pak`/`.epak` sprite loading
in the game client with the new `.hba` archive format, updating the map path to the new
`data/maps` layout, and folding `assets/client_new` into `assets/client` as the single,
hba-only client asset folder.

Status: **plan only** (no code changed yet). All findings below were verified read-only
against the current tree.

---

## 1. Target end state

Runtime layout (`run/client`, which is also the deployed asset root):

```
run/client/
  client.exe
  SDL3.dll
  client.json
  data/
    items.hba
    entity.hba
    tiles.hba
    minimaps.hba
    sound.hba
    general.hba
    maps/               <- the .map files (moved here from run/client/maps)
```

Source-of-truth layout (`assets/client` becomes hba-only; `assets/client_new` is retired):

```
assets/client/
  data/*.hba            <- the six archives (produced by the hba build step)
  data/maps/  ...        (optional; maps still live in assets/shared/maps and are copied in on deploy)
```

The loose `assets/client/{sprites,fonts,sounds,music,data}` trees are removed from the
deliverable. The authored *sources* (assetc recipes in `projects/tools/assetc/recipes/`, PNG
frames in `build/png_sprites/`) are unchanged; only the *baked output* stage moves.

---

## 2. The addressing problem (the crux) and how .hba solves it

`.pak` is addressed by **numeric slot index within a pak**, where slot order == assetc recipe
order. Every runtime addressing rule depends on that order:

- `asset_ids.h` enums (`ui_screens::login=1`, `ui_widgets::hud_set=1`, frame-range enums).
- Item atlas slots `0/1/2` = ground/pack/equip.
- Player worn-model slot = `action + sex*entity_action_count` (0-11 male, 12-23 female).
- Tiles: `sprite=(tile_id-1)/1000, frame=(tile_id-1)%1000`.
- Objects: `sprite=(display_id-1)/256, frame=(display_id-1)%256`.
- Entities: draw slot == `action`, frame == animation frame.

`.hba` is **path-addressed** (xxHash3 hash table). The converter (`hbacs convert-client`,
`Hba.Cli/Program.cs`) bridges the two by storing **one hba spritesheet entry per pak sprite**,
named with the sprite's original numeric index:

- `ImportPak(pak, prefix)` -> entry `"<prefix>/<i:D2>"` for each sprite `i`
  (`Program.cs:400`), e.g. `sprites/ui_widgets/00`, `sprites/ui_widgets/01`, ...
- `ImportPakDir(dir, base)` -> `"<base>/<pakStem>/<i:D2>"`, e.g.
  `sprites/entities/slime/03`, `sprites/items/sword01/07`.
- Each entry's `Raw` = **raw RGBA** pixels (PNG decoded at convert time via SkiaSharp);
  `Sheet.Frames` = the original `(x,y,w,h,pivot_x,pivot_y)` table; `Sheet.SheetW/H` = pixel dims.

So a logical pak becomes a **path group**: enumerate entries under `"<prefix>/"`, order them
by the parsed integer suffix, and you reconstruct the exact sprite-ordered list `load_pak`
needs. Split paks (`tiles1.pak`+`tiles2.pak`, stitched by `pak::load_split`) become two
adjacent groups `sprites/tiles1/*` and `sprites/tiles2/*` that are concatenated in that order.

### Two correctness details the loader MUST honor

1. **Gaps are real.** `ImportPak` skips sprites whose image is empty
   (`Program.cs:387-390`) but the entry name uses the *original* loop index `i`
   (`:400`), not a running counter. So an empty slot 5 produces no `.../05` entry while
   `.../04` and `.../06` exist. The pak format treats a 0-frame / short sprite as a legit
   placeholder ("no art this action", handled by `player_renderer` and by
   `sprite_collection::operator[]` returning a shared empty sprite). Therefore the hba loader
   must build a **dense vector of size `max_suffix + 1`**, place each present entry at its
   parsed index, and leave the gaps as default (empty) sprites -- NOT pack them densely, or
   every slot after a gap shifts and all addressing breaks.

2. **`:D2` zero-padding is only 2 digits.** Any pak group with >= 100 present sprites yields
   suffixes `100, 101, ...` that sort *before* `99` lexicographically. Because
   `archive::entries()` returns entries in ascending *path* order, the loader must **parse the
   numeric suffix and sort numerically**, never rely on lexicographic entry order. (Also worth
   a follow-up: widen the converter to `:D4` for headroom/readability -- see Section 8. Today
   most client paks are well under 100 sprites -- tiles sheets hold up to 1000 *frames* per
   sprite, so tiles1.pak is only ~tens of sprites -- but body/hair/entities could approach the
   limit, so numeric sort is mandatory regardless.)

### Category -> archive map (from `convert-client`)

| Archive        | Contents (hba path prefixes)                                                                 |
|----------------|-----------------------------------------------------------------------------------------------|
| `items.hba`    | `data/items.json`, `sprites/item_atlases/*`, `sprites/items/<model>/*`                         |
| `entity.hba`   | `sprites/entities/<name>/*`, `sprites/body_*/*`, `sprites/hair_*/*`, `sprites/underwear_*/*`, `sprites/equip_doll_*/*` |
| `tiles.hba`    | `sprites/tiles1/*`, `sprites/tiles2/*`, `sprites/tiles_<season>/*`, `sprites/objects/*`, `data/{tiles,map,light}*.json` |
| `minimaps.hba` | `sprites/minimaps/<map>/*`                                                                     |
| `sound.hba`    | `sounds/*`, `music/*` (audio, stored uncompressed), `sounds/music.json`                        |
| `general.hba`  | `sprites/ui_screens/*`, `sprites/ui_widgets/*`, `sprites/sprite_fonts/*`, `sprites/npc_portraits/*`, `fonts/*.ttf`, `data/lang.json` |

Paths are unique across archives, so a mount-all VFS can resolve any path without ambiguity.

---

## 3. The hba read API the client will use (confirmed)

From `projects/hba/include/hba/archive.h` + `src/archive.cpp` (agent-verified):

- `archive::open(path, key={})` -> loads and **fully decodes on open**: reverses
  encrypt/zstd so `entry.raw` holds the final decompressed bytes (raw RGBA for
  image/spritesheet entries). No PNG/zstd work remains for the client (`archive.cpp:753-772`).
- `find(path) -> const entry*` (O(1) hash lookup), `contains(path)`, `entries()` (ascending
  path order), `size()`, `empty()`.
- `entry` = `{ string path; vector<uint8_t> raw; entry_meta meta (variant); content_digest
  content_hash; ...; entry_type type(); }`.
- For spritesheet entries: `std::get<spritesheet_meta>(e->meta).frames` gives the
  `frame{x,y,w,h,pivot_x,pivot_y}` table; `sheet_w/sheet_h` give pixel dims.
- Client uses no keys (client archives are unencrypted). `bcrypt.lib` is auto-linked via a
  `#pragma comment` in `codec.cpp`; only that TU is Windows-only, which the Windows client
  already tolerates.

### Prerequisite: the C++ reader must handle SPANNED archives (DONE)

The converter splits large categories into a primary `name.hba` plus `name.hbap1`,
`name.hbap2`, ... sidecar data files (`spec.md` section 11, `conversion.md` section 4);
`minimaps.hba` splits by default. **`hb::hba` now handles this** (`archive::open` +
`archive::save_split`): it reads the footer `parts_len`, parses the parts table, loads and
size-checks each `name.hbapN` sidecar (clear error on a missing/wrong part), and maps each
entry's logical data offset to the right (volume file, physical offset) - single-file archives
stay byte-identical. Cross-validated byte-for-byte against the C# writer both directions
(`hbacli selftest` and `hbacli/hbacs splitwrite`+`splitread`). So the client can mount the
shipped split set as-is; no further C++ format work is needed before wiring.

---

## 4. Build wiring: link hb::hba into the client

`hba.vcxproj` currently lives only in the separate `hba.slnx`. To build it inside the game:

1. **`helbreath.slnx`** -- add two `<Project>` entries (reuse the GUIDs already assigned in
   `hba.slnx` so the solutions stay consistent):
   - `external/zstd/zstd.vcxproj` (Id `a1b2c3d4-0002-4a5b-8c7d-200000000003`)
   - `projects/hba/hba.vcxproj` (Id `a1b2c3d4-0002-4a5b-8c7d-200000000001`)
2. **`projects/client/client.vcxproj`** -- add a `ProjectReference` to `hba.vcxproj`
   (zstd links transitively through hba's own ProjectReference).
3. **Include dir** -- a ProjectReference does not propagate include paths, so add
   `$(SolutionDir)projects\hba\include` to the client's `AdditionalIncludeDirectories`
   (or, cleaner, add an `hba.props` that emits it and import it, matching the sdl3/stb pattern).
4. No extra props imports (xxhash/zstd) and no explicit lib entries needed -- the client only
   includes `hba/archive.h` + `hba/format.h`, whose transitive third-party headers are confined
   to the hba lib's own TUs.

Toolset/standard/platform (`v145`, `x64`, `common.props` `stdcpp20`) already match across
client, hba, and zstd -- no config mismatch.

---

## 5. The loader seam (client code)

### 5a. New abstraction: an archive-backed asset source

Add a small client module (e.g. `projects/client/asset_archives.{h,cpp}`, `hb::client`) that:

- On boot, opens all `data/*.hba` once (`archive::open`) and holds them (mount set / VFS).
- Exposes a **loaded-sprite** result shaped for the existing consumers. Define:
  ```cpp
  struct loaded_sprite            // one former pak sprite, already decoded
  {
      std::vector<hb::shared::pak::sprite_frame> frames;  // reuse existing frame struct
      std::vector<std::uint8_t> rgba;                     // sheet pixels, RGBA8
      int width = 0;
      int height = 0;                                     // empty (rgba.empty()) == placeholder slot
  };
  ```
- Provides:
  - `std::vector<loaded_sprite> load_group(prefix)` -- enumerate `"<prefix>/NN"`, parse
    suffix, **sort numerically**, size the vector to `max_index+1`, fill gaps empty.
  - `std::vector<loaded_sprite> load_split_group(base)` -- concatenate `base+"1"`, `base+"2"`,
    ... (mirrors `pak::load_split`; falls back to `load_group(base)` if no `1` group exists).
  - `std::span<const std::uint8_t> read_data(path)` -- json/ttf bytes (e.g. `data/items.json`).
  - `const entry* find_audio(path)` -- ogg bytes for the sound system.

Note the key shape change vs `pak::sprite`: hba hands back **RGBA + w/h** instead of an
**undecoded image blob**. This is a net win (drops the per-open `stbi_load_from_memory` in
`sprite_collection::load_pak` and in every raw consumer), but it means the ~half-dozen
consumers below adapt to consume RGBA directly rather than decoding themselves.

### 5b. Consumers to adapt (all fan out from `pak::load` / `load_split` / `load_pak`)

| Consumer | File | Change |
|---|---|---|
| GPU sprite loader | `sprite_collection::load_pak` (`sprite_collection.cpp:44-95`) | Take a `load_group` result; drop the stb decode; keep the `render_density` design-size math (`:71-81`); `create_texture(rgba,w,h,smooth)` as today. |
| Tile sheets (split) | `tile_sheet_set` (`tile_sheet_set.cpp:15`) | Replace `pak::load_split` with `load_split_group("sprites/tiles")`; keep lazy CPU decode cache but its input is now already-RGBA (drop the decode). |
| Tile overlays | `tile_variant.cpp:37` | `load_group("sprites/tiles_<tag>")`. |
| Sprite fonts | `font` ctor (`font.cpp:132`, called `helbreath_game.cpp:95`) | `load_group("sprites/sprite_fonts")` -> RGBA sheets instead of `pak::load`. |
| Minimap | `minimap.cpp:41` | `load_group("sprites/minimaps/<map>")`. |
| Creature hitmask | `creature_hitmask.cpp:45` | Consume RGBA directly (previously decoded the blob). |
| Shadows | `shadow.cpp:75`, body shadow `player_renderer.cpp:100` | Consume RGBA directly. |
| Player/avatar layers | `player_renderer.cpp:95-98,148` | `load_group` for `sprites/body_*`, `underwear_*`, `hair_*`, `sprites/items/<model>`. |
| Paper-dolls | `character_create_screen.cpp:408`, `character_sheet_dialog.cpp:300`, `portrait.cpp:48,55` | `load_group("sprites/equip_doll_<sex>")`. |
| NPC portraits | `npc_dialogue_bar.cpp:96` | `load_group("sprites/npc_portraits")` (keep bake_density). |
| Item catalog / masks | `item_catalog.cpp`, `inventory_*`, `character_sheet_dialog.cpp:349`, `item_hitmask.cpp:33` | `read_data("data/items.json")` for the catalog; `load_group("sprites/item_atlases")` for masks. |
| Objects | `loading_screen.cpp:84`, `in_game_screen.cpp:1370` | `load_group("sprites/objects")`. |

`asset_ids.h` enums, the tile/object arithmetic, item-slot 0/1/2, and player action+sex*12
layout **do not change** -- they are preserved by the numeric-index-with-gaps reconstruction.

### 5c. Where to open the archives

`asset_root` is resolved in `application.cpp:31-61` (`resolve_asset_root`). Threaded as
`screen::asset_root`. Open the VFS once in `helbreath_game::initialize` (alongside the current
boot pak loads at `helbreath_game.cpp:82-118`) and hang it off `screen_context` so every
screen/renderer reaches it the same way they reach `asset_root` today.

---

## 6. Map path change (client-only)

The client builds the map path directly (no `map_repository`):

- `in_game_screen.cpp:1236` -- change `m_context.asset_root / "maps"` to
  `m_context.asset_root / "data" / "maps"`. That is exactly `<runtime>/data/maps`.
- `map_file.cpp` / `map_repository.*` need **no** change (they take caller-supplied paths).
- Server is independent (`worldserver.json` `assets_dir` -> `run/server/maps`); do not touch it.

Maps stay authored in `assets/shared/maps` (shared with the server) and are copied into the
run dir at deploy time -- see Section 7.

---

## 7. Build + deploy pipeline changes

Current chain: `assetc` (recipes -> `.pak`/`.map` into `assets/client/...`) ->
`deploy_assets.ps1` (robocopy `assets/client` + `assets/shared/maps` -> `run/client`) ->
client resolves `run/client` and loads by path.

New chain (assets/client becomes hba-only):

1. **assetc output moves to an intermediate.** assetc keeps producing loose `.pak`/`.map`, but
   into a build-only stage (e.g. `build/client_stage/sprites/...`) instead of `assets/client`.
   Root/asset-tree hygiene per CLAUDE.md: intermediates under `build/`, durable output under
   `assets/`.
2. **New hba build step** converts the stage into the deliverable:
   `hbacs convert-client build/client_stage assets/client --level 9` writes
   `assets/client/data/*.hba`. (This is exactly what already produced `assets/client_new/data`;
   we retarget the output to `assets/client` and delete `assets/client_new`.)
3. **`deploy_assets.ps1`** -- replace the loose-tree robocopy of `assets/client` with a copy of
   `assets/client/data/*.hba` -> `run/client/data`. For the **client** side, mirror
   `assets/shared/maps` -> `run/client/data/maps` (currently `:59-60` mirrors to `<dest>/maps`
   for both sides; branch on `$Side` so only the client moves to `data/maps`; server stays at
   `run/server/maps`).
4. `client.vcxproj:244` `DeployClientAssets` AfterTargets="Build" still calls the script; the
   script's internals change, not the hook.

---

## 8. Asset-root marker + converter follow-ups

- **Asset-root marker.** `resolve_asset_root` (tier 2) treats the CWD as the root iff a
  `fonts/` dir exists (`application.cpp:39`). With the loose `fonts/` gone, change the marker to
  the presence of `data/` (or `data/general.hba`). The repo-walk fallback still returns
  `<repo>/run/client`. Consider also making it truly exe-relative (`SDL_GetBasePath`) rather
  than CWD-relative so a double-click from any CWD works; today it is CWD-relative.
- **Converter padding.** Widen `ImportPak`'s `{i:D2}` to `{i:D4}` (`Program.cs:400`) for
  headroom and stable lexicographic *display* order. Not required for correctness once the C++
  loader sorts numerically, but cheap and clearer. (C# `hbacs` change only -- no format change.)
- **Sound path prefixes.** Confirm the exact `sounds/`,`music/` prefixes the converter emits vs
  what `sound_manager.cpp:585-586` expects, and adapt the sound loader to read ogg bytes from
  `sound.hba` via `find_audio` (miniaudio can decode from a memory buffer).

---

## 9. Suggested phase order (each independently buildable/testable)

1. **Wire the lib** (Section 4) -- add hba+zstd to `helbreath.slnx`, ProjectReference +
   include dir in `client.vcxproj`. Build the client unchanged; confirm it still links.
2. **Introduce `asset_archives`** (Section 5a) -- VFS + `load_group`/`load_split_group`/
   `read_data`/`find_audio`, with the gap-filling + numeric-sort logic. Unit-exercise it
   against `assets/client_new/data/*.hba` behind `DEF_CLAUDE_TESTING`.
3. **Cut over the GPU sprite path** (`sprite_collection::load_pak` + the boot loads in
   `helbreath_game::initialize`) to the VFS; leave everything else on `.pak` temporarily by
   keeping both loaders compiled. Screenshot the menu/login/HUD to verify ordering.
4. **Cut over tiles/objects/minimap/entities/player/dolls/portraits/items** consumer by
   consumer (Section 5b), screenshotting after each.
5. **Map path** (Section 6) -- one-line change + deploy branch.
6. **Pipeline** (Section 7) -- retarget assetc to `build/client_stage`, add the hba build step,
   rewrite the deploy copy, fold `client_new` into `assets/client`, delete `assets/client_new`.
7. **Retire `pak::load`/`load_split` from the client** once no consumer references them (the
   shared `pak` module stays for assetc/tools).

Backups: every existing file edited in phases 1,3-7 goes through
`projects/tools/scripts/backup.ps1 save` first (binding rule). New files (`asset_archives.*`,
this doc) are created, not backed up.

---

## 10. Open decisions (recommend, then proceed)

1. **Loader shape** -- new `loaded_sprite{frames,rgba,w,h}` (recommended, drops PNG decode and
   fits hba directly) vs. shoehorning RGBA into the existing `pak::sprite.image_data`
   (less churn but muddies the shared type and still forces consumers to special-case).
   *Recommend the new struct, client-side only; shared `pak` untouched.*
2. **VFS scope** -- mount all six archives globally at boot (simple, ~small handles; minimaps
   are opened lazily per-map today so keep `minimaps.hba` lazy) vs. open per-category on demand.
   *Recommend: open general/items/entity/tiles/sound at boot, minimaps lazily.*
3. **assets/client cutover timing** -- do the loose-tree -> hba-only swap in phase 6 (after the
   client actually reads hba), so a rollback is always possible until then. *Recommend deferring
   the physical folder swap to last.*
