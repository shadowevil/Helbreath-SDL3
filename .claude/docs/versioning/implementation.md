# How This Repo Implements The Versioning Standards

The files beside this one are the standard. This one is how the standard is wired into the
Helbreath build, and what to touch when something needs to change.

Read [`versioning_standards.md`](versioning_standards.md) first. **DEV is the only environment
stood up today** - TEST and PROD are implemented and enforced, but there is nothing to build for.

## Where The Two Halves Live

| Half | Assigned by | Lives in |
|---|---|---|
| `Major.Minor.Patch` + `alpha`/`beta`/stable | a human, deliberately | `src/shared/util/version.h` |
| Channel + Build ID | the build, automatically | `build/generated/build_id_generated.h` |

The generated header is never tracked: `build/` is gitignored and fully regenerable, which is
exactly what [`build_id.md`](build_id.md) demands of an injected Build ID.

The exes' Windows VERSIONINFO (HB-0814) follows the same pattern: `src/tools/scripts/gen_version_info.py`
parses the release out of `version.h` and writes `build/obj/<project>/.../version_info.rc` (the
`GenerateVersionInfo` target in `src/props/common.props`, before ResourceCompile); `client.rc`, `server.rc`
and `loginserver.rc` include it. Client uses `client_release`; both servers use `server_release`.

## The Moving Parts

```
src/tools/scripts/gen_build_id.py         derives the id, writes the generated header
  ^ run by
src/shared/shared.vcxproj (GenerateBuildId, BeforeTargets=ClCompile)
  v produces
build/generated/build_id_generated.h      channel, High, Low, clean flag, commit sha
  v consumed only by
src/shared/util/version.cpp               builds every displayed form once
  v exposed by
src/shared/util/version.h                 component, the three releases, version_string(component), ...
```

Every project in the solution references `shared`, so generating in `shared.vcxproj` covers the
client and both servers with no parallel-build race. The generator rewrites the header **only when
the value changes**, so an unchanged source state does not force a recompile and relink.

`version.cpp` includes the generated header unconditionally. A missing header is a hard build
error on purpose - a binary must never ship an invented Build ID.

## Build Commands

DEV needs no extra switches; `$(HbEnvironment)` defaults to `DEV` in `src/props/common.props`:

```
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo
```

The generator prints one line per build, e.g.:

```
build id: DEV.36941+45247 (dirty source state, head 9ec8c67b)
```

TEST and PROD, once either exists, additionally require a Release configuration and an explicit
fresh-source assertion:

```
/p:HbEnvironment=TEST /p:Configuration=Release /p:HbFreshSourceSwitch=" --fresh-source"
```

`HbFreshSourceSwitch` is appended verbatim to the generator's command line. It exists because
nothing on disk can prove a checkout is fresh - the operator has to assert it, and without the
assertion the build stops. That is the one required check from
[`environment_test.md`](environment_test.md) / [`environment_prod.md`](environment_prod.md) that
cannot be verified mechanically; every other one is.

## The Release Seed (HB-0573)

A Release server admits a client only when its Build ID AND release seed both match; Debug servers
admit everyone, and a Debug client (seed 0) never matches a Release server. The seed lives in
`build/generated/release_seed_generated.h` (gitignored), written by
`src/tools/scripts/gen_release_seed.py`. It changes only on a FULL Release build:

```
python src/tools/scripts/build_release.py [extra MSBuild switches, e.g. the TEST properties above]
```

That wrapper rolls the seed once, then builds the client, world server and login server in Release.
Every other Release build (the IDE, a single project) goes through `shared.vcxproj`'s
`EnsureReleaseSeed` target, which writes a seed only when none exists, so it reuses the current one. Its Build
ID still changes when the source did, so it is still refused by servers from the last full build.
The seed is plain in the binary: this keeps builds in step, it is not anti-tamper.

## Clean And Dirty, Precisely

A clean build takes the first 8 hex characters of `HEAD` and splits them into `High`/`Low`, so the
id decodes straight back to a commit prefix `git show` accepts.

A dirty DEV build hashes `HEAD` together with the status letter, path and SHA-256 content hash of
every changed file, in sorted order. Same state, same id; change anything, the id changes; revert
exactly, the previous id returns. It is reproducible but not reversible - the id cannot be turned
back into the uncommitted files.

**"Dirty" is scoped to what actually produces a build**: `src/`, `stage/`, `external/` and
`helbreath.slnx`. Editing a design doc or leaving scratch under `working/` does not churn the
Build ID, because those are not part of the source state a binary was made from. That scoping is
DEV-only - the TEST/PROD clean-tree requirement covers the **whole** tree, exactly as the standard
demands, and is checked separately.

## Where The Version Is Displayed

| Surface | Shows |
|---|---|
| client window title | `Helbreath 0.0.1-alpha:DEV.36941+45247` |
| main menu footer | `client 0.0.1-alpha:DEV.36941+45247` |
| loading screen footer | the same line |
| `client.log` | the CLIENT version, then the commit sha and clean/dirty |
| `worldserver.log` / `loginserver.log` | the SERVER version, the commit sha and clean/dirty, then the SQL release |
| `worldserver.log` / `loginserver.log`, per schema | `hb_<kind>: ready (DEV, model <fingerprint>, N data migration(s) recorded)` - the channel the schema is stamped for, the model's fingerprint and the data migrations Schemata has recorded; and `hb_schema <hash>` once at startup ([`database_versioning.md`](database_versioning.md)) |
| `runtime_error.log` (crashes) | version, commit, clean/dirty, then the fault |
| agent bridge `ping` | `build`, `release`, `channel`, `build_id`, `source_clean`, `commit` |

The menu footer matters specifically because the window title is invisible in fullscreen, and
[`version_display.md`](version_display.md) requires a DEV or TEST build to expose its environment
so it cannot be mistaken for production.

**Both footers anchor to the WINDOW, not the 4:3 view.** Both are one draw, `draw_version_stamp`
(`src/client/version_stamp.h`, [`version_display.md`](version_display.md)), which draws inside a
`begin_overlay()` scope at output-pixel coordinates, its margin scaled by `logical_scale()`. The main
menu keeps the classic centred view, which is pillarboxed on a widescreen window; a stamp pinned inside
it would float in from the true edge. Do not "simplify" this back to logical coordinates
(`coding_standards.md` section 15).

One trap when checking this: the agent bridge's screenshot is `SDL_RenderReadPixels` with logical
presentation still active, so on a pillarboxed menu it captures the **presentation rect**, not the
window - at 1920x1080 that is the centre 1440x1080, and the footer's left end falls in the 240px
pillar the capture drops. The footer is on screen; the screenshot just cannot see that far left.

`player_version_line(component)` / `player_build_line()` return the two-line player-facing pair
(`Version 0.0.1-alpha` / `Build 36941+45247`) for a Settings or About surface. Nothing calls them
yet - there is no About panel.

## How The Databases Carry It

Updated 2026-09-29 for the MySQL switch; the full mechanism is [`database_versioning.md`](database_versioning.md).
The three databases are MySQL 8.4 schemas (`hb_world`, `hb_player`, `hb_gamedata`), and three identities
sit beside the release and the Build ID:

| Identity | Where it lives | What it answers |
|---|---|---|
| **Model fingerprint** | `__schemata_meta` in each schema; computed from `src/schema/models/` | which model the schema was last aligned to |
| **Migration `content_hash`** | `__schemata_migrations`, per data migration: a hash of the file's raw bytes (Schemata's `Migration::content_hash`, FNV-1a 64, set up by `collect_data_migrations` in `src/schema/data_migrations.cpp`) | whether an applied migration was edited - it is refused, fatally |
| **`hb_schema` library hash** | `build/generated/<Configuration>/hb_schema/hb_schema_hash.h` (one per configuration), from `hash_library.py` in `hb_schema.vcxproj`'s post-build step | whether the login and world servers were built from the same schema code |

- The library hash is compiled into both servers (`schema_identity.cpp`) and compared over the
  inter-server link (messages `0x0105` / `0x0106`); a mismatch is refused. The generated header is
  untracked, like the Build ID's, and is rewritten only when the hash changes. Debug and Release hash
  differently, so a server pair is one configuration.
- The channel (`DEV`, `TEST`, `PROD`) is stamped into each schema's `database_environment` table, and the
  servers check it before any write. Schema names are `hb_<kind>` in every channel; the channels are
  separate MySQL servers. TEST and PROD take credentials from `HB_DB_USER` / `HB_DB_PASSWORD` only and
  refuse `root`; DEV names `root` / `root` in the tracked json.

## Changing A Release Version

The three components are versioned separately
([`release_versioning.md`](release_versioning.md)), and each is one line in
`src/shared/util/version.h` (values as of 2026-10-06):

```cpp
inline constexpr release client_release{0, 3, 1, version_maturity::alpha};
inline constexpr release server_release{0, 2, 2, version_maturity::alpha};
inline constexpr release sql_release{0, 1, 2, version_maturity::alpha};
```

Edit them by hand. Nothing else derives from them, nothing increments them automatically, and
bumping one does not touch the others.

Every accessor that returns a release takes the component it means -
`release_version(component::client)`, `version_string(component::server)`. There is no no-argument
form, deliberately: shared code that reports a version has to say whose. `log::initialize()` takes
the component its executable is, so a crash report quotes the right release; every data migration Schemata applies records the SQL release as its note and the
SQL component's version string (release plus Build ID) as `applied_by` in `__schemata_migrations`.

The Build ID half is not per-component - see [`build_id.md`](build_id.md).

**Note on the starting value.** The project carried `0.1.0` with a non-standard `-dev` suffix before
this standard landed. `dev` is a *channel* under the new scheme, not a maturity, so the suffix
became `-alpha`, and the release itself was reset by hand to the standard's starting point,
`0.0.1-alpha` (see [`versioning_standards.md`](versioning_standards.md), Starting Point). The
progression from here is `0.0.1-alpha -> 0.x.x-alpha -> 0.x.x-beta -> 1.0.0`.
