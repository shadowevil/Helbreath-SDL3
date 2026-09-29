# Working environment (read before running anything)

How to build, run, verify and inspect this project. Facts here are checked against the source, not
remembered - each one is cited so it can be re-checked when it rots.

## 1. Shells

Two shells are available and they are not interchangeable.

- **PowerShell** for builds, every `.ps1`, and anything touching Windows paths. The Bash tool mangles
  MSBuild's forward-slash switches (`/p:Configuration` reads as a path) and globs case-sensitively, so
  it undercounts mixed-case files. The mangling shows as `MSB1008: Only one project can be specified`;
  if a build must run from Bash, dash-prefixed switches (`-p:Configuration=Debug -nologo`) are not
  rewritten.
- **The PowerShell here is Windows PowerShell 5.1, which has no `&&` or `||`** - they are a hard parse
  error, not a fallback (checked 2026-09-29), so they never appear in a command run through the
  PowerShell tool or handed to the user for their terminal. Chain with `;` and gate a dependent step
  with `if ($?) { ... }`: `git add -A; if ($?) { git commit -F msg.txt }`. Only the Bash tool takes `&&`.
- **A PowerShell DOUBLE-quoted string eats backticks as escapes**: `` `a `` becomes BEL, `` `n `` a
  newline, `` `t `` a tab (checked 2026-09-29). Prose containing backtick-quoted words written through
  `Add-Content "..."` lands corrupted and the Edit tool then cannot match it. Use SINGLE quotes for any
  string with a backtick, or the Write tool instead of shelling out.
- **Bash** for POSIX text work - `grep`, `find`, quick `python` one-liners.
- **Python is `python`, never `python3`.** `python3` resolves to a non-functional Windows Store alias
  that just prints the install prompt.
- **Every write stays inside the repo** (user rule, 2026-09-28): "any write outside of the
  `C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath` is rejected" - "or in our case, the working
  directory claude has referenced". The root is the session's project directory (`$CLAUDE_PROJECT_DIR`),
  not a hard-coded path. A hook rejects a Write/Edit, and a shell command whose write target (redirect,
  copy/move/mkdir destination, `Set-Content`/`Out-File`, ...) resolves outside it. Stray folders at `C:\`
  from other sessions (2026-09-18, 2026-09-26) are what it guards against. Also allowed: the whole of
  `C:\Users\ShadowEvil\.claude` (user: "Memory folders should be allowed by default" and "this entire
  folder should be allowed"). Programs a command runs (MSBuild's temp files, git's own internals) are
  not typed writes and are out of scope. Hook: `W3`, enforced (`.claude/hooks/RULES.md`).
- Write temp scripts to `working/.claude-working/<role>/` (the PM's: `working/.claude-working/pm/`), never
  the system temp scratchpad. PowerShell quoting mangles inline Python
  with braces or quotes - put it in a file and run the file.
- **Delete by fully qualified path only** (user rule, 2026-09-28): "when we do `rm` commands we do fully
  qualified paths not static-unresolvable targets." Every target of a delete command you type - `rm`,
  `rmdir`, `del`, `rd`, `Remove-Item`, `rm -rf` - is a literal absolute path, readable as-is from the
  command: `rm -rf /c/Users/ShadowEvil/source/Helbreath-SDL/Helbreath/working/.claude-working/server/probe`,
  `Remove-Item -Recurse -Force 'C:\Users\ShadowEvil\...\probe'`. Never a relative path, a `$variable`,
  `~`, or `$(...)` or backtick substitution. **Wildcards only for files** (user, 2026-09-28: "wildcards
  are allowed, but only for files. Directories and paths up to the file need to be fully qualified"): a
  wildcard may appear in the FINAL, file-name segment only (`C:\...\probe\*.db`), never in a directory
  segment, and never with a recursive flag (`-r`, `-rf`, `-Recurse`, `/s`) or on `rmdir`/`rd`, since those
  would sweep directories too (PM reading). Hook: `W2`, enforced. To delete several directories, name each path. Scripts that delete computed paths
  internally (`backup.ps1 purge`, the verify scripts' throwaway directories) are unchanged; the rule is
  about the command line.

## 2. Build and deploy

```
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo
```

Output lands in `build/bin/x64/debug/`. `zstd.lib` LNK4099 warnings are pre-existing noise.

**Code change -> build AND deploy; asset-only change -> just deploy** (user rule, 2026-07-26). A build
is minutes of compile for nothing when the change is data inside a `.hba`: the client project's
`DeployClientAssets` runs `AfterTargets="Build"` (`client.vcxproj:309`), so building "to be safe" works
but only wastes the time. After editing a stage asset run `deploy_assets.ps1 -Side client -Dest
bin\client` (below) and hash `stage/client/data/*.hba` against `bin/client/data/*.hba`. Touch a
`.cpp`/`.h` and the build is required, since the client exe redeploys only on a real build.

**Build flags and hangs.** Append `/nodeReuse:false` to every build so no idle MSBuild worker lingers
holding file handles, and run the build with `run_in_background` - an interrupted foreground build is
what orphans its `cl.exe` children. A full client rebuild was ~22 seconds (16 parallel compilers, 20
cores; measured 2026-07-29 with `/clp:PerformanceSummary`, not re-measured since), so a build that
"takes minutes" is not compiling: cancelling one leaves `cl.exe` blocked forever on a dead output pipe,
holding locks the NEXT build inherits. Diagnose by CPU time, not wall clock: `Get-Process cl | Select
CPU` - near-zero CPU over minutes is an orphan, while a healthy build is ~7x parallel. To clear it, stop
the orphaned `cl`, `Tracker` and `MSBuild` processes (build tools, unlike `client.exe`) and rebuild.

**Never run two builds of `helbreath.slnx` at once.** Agents share one output tree
(`build/bin/x64/<config>`), so a build is a critical section across the team (found 2026-09-08). Two
concurrent builds corrupt each other's link step, and the error looks nothing like a race:
- `LNK1168` names `client.exe` or a server exe - something is RUNNING and holding the output. Ask the
  user to close it; never blanket-kill (sect. 3).
- `LNK1104` on `shared.lib` or an intermediate `.obj` - something is WRITING it, and that is another
  build. Do not go hunting for a build-configuration fault.

The PM builds between waves or dispatches one building agent at a time; a second concurrent agent
builds only its own project with the single-project command line below.

**Building ONE project needs the solution directory passed in.** The projects resolve their shared
props through `$(SolutionDir)`, which only the `.slnx` supplies, so a bare `client.vcxproj` build fails
with MSB4019. Pass it explicitly, trailing backslash included:

```
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" src\client\client.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:SolutionDir=C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath\ /m /v:minimal /nologo
```

**Every build stamps itself.** `shared.vcxproj`'s `GenerateBuildId` target runs
`src/tools/scripts/gen_build_id.ps1` before anything compiles, deriving the Build ID from the
current source state and writing `build/generated/build_id_generated.h`. It prints one line:

```
build id: DEV.36941+45247 (dirty source state, head 9ec8c67b)
```

`DEV` is the default and the only environment stood up - `$(HbEnvironment)` in
`src/props/common.props`. TEST and PROD builds stop unless the tree is clean, the configuration is
Release, and `/p:HbFreshSourceSwitch=" -FreshSource"` asserts a fresh checkout. Full rules and
wiring: `.claude/docs/versioning/` (start at `versioning_standards.md`, then `implementation.md`).

Two consequences worth knowing. The generated header is rewritten only when the id actually
changes, so an unchanged source state does not force a relink. And "dirty" is scoped to `src/`,
`stage/`, `external/` and `helbreath.slnx` - editing a doc or leaving scratch under `working/`
does not change the Build ID.

**The deploy is asymmetric, and this matters.**

| Side | What the build deploys | How the exe gets to `bin/` |
|---|---|---|
| client | exe + dlls + assets (`client.vcxproj` post-build) | every build |
| server | assets only (`server.vcxproj:101-102`) | ONLY when `dev_servers.ps1` restarts |
| loginserver | nothing (no post-build step) | ONLY when `dev_servers.ps1` restarts |

So running `bin/server/worldserver.exe` by hand after a build runs the OLD binary. Note the server
project's `<TargetName>` is `worldserver` - there is no `server.exe`, and its log is `worldserver.log`.

**Never replace a `.hba` in `bin/client` under a running client.** Archives are mounted lazily: the
directory is read at startup and each entry is read from disk on first use, so swapping the file under
a running client can break a sound (or any entry) it has not loaded yet (a client agent's reading of the
mount, 2026-09-10 - not yet reproduced). Check for a `client.exe` first; if one is running and you did not
launch it, ask the user to close it rather than copying.

**`stage/` -> `bin/client` can silently go stale.** The copy is the client project's post-build step, so
if the build is skipped (VS fast up-to-date check, or nothing under `src/` changed) an edited archive
never reaches the running game - and you then debug correct code. Force it with:

```
.\src\tools\scripts\deploy_assets.ps1 -Side client -Dest bin\client
```

The copy is robocopy `/E`, not `/MIR`, so deleted archives linger in `bin/client/data` forever. Anything
there without a `stage/` counterpart is dead weight and is not mounted. The client mounts archives once
at startup (`asset_archives.cpp:16-18`: general, items, entities, tiles, sounds, minimaps, effects), so
an asset change always needs a client restart.

After deploying, confirm the bytes actually moved - compare a hash of the `stage/` and `bin/client` copy
rather than trusting the build log.

## 3. Running the game

**Client flags** (`application.cpp:82-101`) - this is the complete list:

- `--asset-root <path>`
- `--start-screen <name>`, `--no-agent-bridge`, `--agent-bridge-port <n>` (all `DEF_CLAUDE_TESTING` only)

Anything else logs `unknown argument` - that list is exhaustive, so a flag not on it does not exist.
The only client testing path is the agent bridge; there is no capture flag or environment hook, and
none is coming back.

`--start-screen` takes a closed set (`helbreath_game.cpp`): `menu, loading, account, settings, exit,
login, charselect, charcreate`. There is **no value that boots straight into the world** - reaching it
always means login -> character select -> Start, with the servers up. An unknown name falls back to the
splash with only a log warning.

Launch from `bin/client` (not `build/`), or the asset root and HUD scale resolve wrong. It needs a
**real window**: `SDL_VIDEODRIVER=offscreen` no longer runs the renderer a player does. The client asks
for SDL's `gpu` backend on `vulkan` (`sdl_renderer.cpp:70,118-121`) and the offscreen video driver offers
only the SOFTWARE renderer (`sdl_renderer.cpp:287`), so creation falls back (`sdl_renderer.cpp:166-173`)
and the shader paths disable themselves (`sdl_renderer.cpp:1340-1347`). Nothing crashes - the client
starts and the bridge answers, which is exactly what makes it a trap. There is no headless mode.
**Minimizing is safe; minimize AFTER launch.** A minimized window used to crash inside the NVIDIA driver
(`nvoglv64.dll`, integer divide-by-zero) because the GPU swapchain was created or resized against a 0x0
drawable. Fixed 2026-09-11: the main loop skips resize, render and present while there is no drawable
area (the agent bridge keeps answering), and `window.cpp` forces a window that STARTS minimized back to
shown before the renderer exists. So `-WindowStyle Minimized` no longer keeps it hidden - launch it
normally and minimize it as a separate step once it is up.

**A running `client.exe` may be the user testing.** A build that fails with `LNK1168` is telling you the
exe is locked. Track the PIDs you launch yourself and stop only those - never a blanket
`Stop-Process -Name client`. If a client you did not launch holds it, ask the user to close it.

**Dev servers**: `src/tools/scripts/dev_servers.ps1` is a *supervisor*, not a launcher. It loops forever
(so a foreground call hangs until timeout - background it), writes nothing to stdout (everything goes to
`bin/server/supervisor.log`), copies the exes out of `build/bin/x64/<config>` at each restart, and on
startup force-kills any rival supervisor plus any running `worldserver`/`loginserver` - including a
session the user is mid-test on. Check whether they are already up before starting your own.

**The supervisor does not survive the session.** It runs as a background task of the Claude session, so
a session restart or a Windows reboot takes it and both servers down - it happened on 2026-09-11 after a
forced overnight update. There is deliberately NO Windows autostart (user rule, 2026-09-11): the PM checks
`bin/server/supervisor.pid` and the server processes at the start of every session and restarts the
supervisor itself, warming up single-threaded first if a migration is pending.

## 4. Verifying a change

There is no test project. What exists instead - each stands up isolated DBs under `build/` and exits
non-zero on failure:

- `db_migrate_verify.ps1` - schema migration
- `world_boot_verify.ps1` - the world server reaches a serving state
- `world_self_test_verify.ps1` - `worldserver --self-test`
- `handoff_verify.ps1` - the login -> world handoff

Seed data is regenerated by the seven `src/tools/scripts/gen_*.ps1` scripts.

For anything in the client, the agent bridge is the only route - see `agent_bridge_playbook.md`. It can
log in, walk, fight, read state, drive a drag, click a control BY NAME (`hb_widgets` /
`hb_click_widget`), HOLD a modifier (`hb_modifiers` - so Alt criticals and Shift run are reachable
since 2026-09-05), and cast a spell in two clicks: the spell row arms it and starts the wind-up, the
target click aims DURING that wind-up (it is no longer swallowed), and the server resolves at the end
of its own `cast_ms`.
Still hand MOVING-VISUAL checks to the user rather than claiming them verified - a screenshot proves a
frame, not an animation.

A cheap check that catches most data mistakes without a full session: launch the client, drive it to the
world, and read `bin/client/client.log` for the `loaded N effect(s)` / `loaded N spell(s)` lines and any
warnings. That proves the parse path in the real engine.

## 5. Reading the server databases

`bin/server/data/{player,world,gamedata}.db` are SQLite. **Open them with their `-wal` and `-shm`
sidecars present.** The main `player.db` file is months stale; all recent state lives in the WAL. Opening
a copied file, or with `immutable=1`, silently returns the old data - this has already produced one
confident, wrong conclusion.

Second trap (changed 2026-09-29, MySQL plan P1): every map and spell reference is now an INTEGER id -
`gameobjects.map_id`, `map_teleports.source_map_id` / `dest_map_id`, `character_position.map_id`,
`character_spells.spell_id`, `ground_items.map_id`, `sky_state.map_id` - and `spawned_creatures` stores no
map at all (a creature's map is its spawn's). Query by id, or join `maps` / `spells` in world.db for the
name; a `where map = 'default'` from older notes finds no such column.

Editing a spawn definition in `world.db` does not touch already-spawned instances persisted in
`gamedata.db` - stop the server, delete the stale `spawned_creatures` rows, restart.

**A live session OVERWRITES what you write to `player.db`, about once a minute.** `save_all_players`
runs `save_player` for every entered session at each world save, writing `cur_mp`, `cur_hp` and
position from the session's own memory. So editing a character's row while ANY session holds that
character - including a forgotten raw-wire probe from an earlier task - is silently reverted, and the
row you read back is whichever session saved last. Measured 2026-09-06: three mana top-ups were each
undone within a minute by a leftover probe process nobody remembered starting. **Before writing to
`player.db`, check for entered sessions in `worldserver.log` and for stray `python`/`client`
processes.**

**`player entered:` now prints CURRENT/MAXIMUM for all three pools**, e.g.
`[hp 62/80 mp 12/239 sp 54/54 hunger 88/100]` (`world_runtime.cpp:855`). It used to print the maxima
under bare `hp`/`mp`/`sp` labels, which produced one confident wrong reading of a live session's mana
(2026-09-06) and is why the labels were changed on 2026-09-08. So the line now DOES answer whether a
character has the mana to cast something - read the first number.

## 6. MCP servers

Registered in `.mcp.json`; each only answers while its backing process runs.

- **`helbreath-client`** - the agent bridge into a running debug client (port 8791).
  See `agent_bridge_playbook.md`.
- **`hba-workbench`** - the archive editor. See `hba-workbench-mcp.md` and `assets.md`.

Their tools load into the agent's toolset only at session start. If they are absent, you do not need a
restart: both speak a documented raw protocol you can drive from a script - a newline-delimited JSON
socket for the client bridge, JSON-RPC over HTTP for the workbench. The client bridge's is written up in
`agent_bridge_playbook.md` (sect. 1 bullet and sect. 8 snippet). The workbench's is NOT written up as a
procedure: `hba-workbench-mcp.md` sect. 1 gives only the endpoint and bearer token and says to call it as
JSON-RPC over HTTP (checked 2026-09-29; the upstream `hba-workshop` copy of that doc has no such section either).

One caveat on the client bridge: it accepts a **single** connection at a time. If the MCP server is
already attached, a second raw socket just waits.
