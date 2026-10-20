# .hba asset archive format + toolkit (BUILT + game wired 2026-07-08, user-directed)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


A custom MPQ-style binary archive, `.hba` (magic `HBA1`), to eventually replace the 1999-ported
`.pak`/`.epak` containers. The format spec, toolkit architecture, and asset-conversion docs now
live in the standalone **hba-lib** / **hba-workshop** repos - the format and tooling were decoupled
out of this monorepo (2026-07-08); Helbreath consumes the library as a prebuilt static lib + headers
under `external/hba/`. The plan to load it in the game is in
`working/reference/historical/docs/hba/client_migration.md` (that migration is now executed). This records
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
the format + toolkit are built AND the game is wired onto them (new runtime layout `client.exe` (Release; Debug is `client_d.exe`) +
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
retired to `working/reference/historical/` - `assetc` (pak/tile/object baker + `.amd`->`.map` compiler), `paktool`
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
in `foundations.md`): `projects/` -> `src/`, `assets/` -> `stage/` (durable source asset tree), `run/` -> `bin/`
(self-contained runtime), `docs/` split into `.claude/docs/` (stable working rules) + `.claude/design/`
(living decision docs), and `original/` + the analysis notes + retired `historical/` folded under
`working/reference/`. `build/` stays throw-away and each build's deploy pulls the freshly built exe + dlls
into `bin/`, so the runtime is self-contained without committing binaries. No code behavior changed;
build stays green and the in-world enter verify passes.

## the client-side lazy sheet slots (2026-09-29 pass, `asset_archives.*`)

- **Geometry without pixels.** `load_group_slots` / `sprite_sheet_slot` carry a sheet's frame table and dimensions - all from the
  archive's mounted DIRECTORY (entry meta) - plus the handle to decode its pixels on demand (`materialize_pixels()`, not cached: each
  call re-reads). A whole group of these costs no pixel read, which lets a consumer needing only some of a group pay only for those
  (the 44-sheet tile group decodes to ~194 MB of RGBA while one map references at most 19; see `tile-registry/runtime-tile-art.md`).
  `load_group` stays EAGER on purpose - a consumer that uploads or scans a whole group wants its pixels up front, and deferring would
  turn a load cost into a stall inside a frame; use the lazy form only when the consumer knows which sheets it needs and asks during a
  load. The eager loader IS the lazy one materialized immediately, so the slot scan (indices, gaps, ordering) has exactly one
  implementation and the two paths cannot drift.
- **GAP and NOT-YET-DECODED are different facts and must stay different.** `is_gap()` (the converter skipped that slot, so there is
  no entry to read) answers without touching pixels; "pixels not fetched" is just the caller not having called `materialize_pixels()`.
  Never test a pixel buffer for emptiness to detect a gap - `loaded_sprite::empty()` may mean that only because a `loaded_sprite` is
  always eagerly decoded.
- **The mount list is built once, in the constructor, and never mutated**, because `sprite_sheet_slot::source` is a NON-OWNING
  pointer into it (null exactly for a gap slot): an insertion afterward would dangle every outstanding slot. This is also why live
  pivot reload opens files independently rather than re-mounting (`agent-test-harness.md`).
- **The slot-index rule is shared, not re-derived**: a sprite-group leaf ("00", "07", "100") maps to a slot, or -1 when not a plain
  non-negative integer; the pivot reload reads the same mapping back out of a `.hba` on disk and a second copy would be free to drift.
  A logical pak `X.pak` is the GROUP `<prefix>/NN` in one archive, and a split pak (tiles1/tiles2) is the concatenation of adjacent
  groups (falling back to the plain group when there is no "1"); the converter keeps each sprite's ORIGINAL index even when it skips
  an empty slot, so a dense, gap-preserving list preserves the slot order the whole client addresses by (`asset_ids.h`, tile/object
  arithmetic, player action layout) exactly. A single sheet at an EXACT path (effects.hba stores one sheet per effect at
  `sprites/effects/<id>`) is separate from a numbered group; first mount holding it wins. Group-existence tests scan entry paths only.
  The mount is file-backed and lazy: mounting every archive, including the ~450 MB split minimaps, costs kilobytes of RAM and the
  directory only until an entry is materialized. The .hba stores raw RGBA sheets, so pixels arrive ready to upload (the client once
  got an undecoded image blob per pak sprite and ran it through stb_image).

