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
- **Nothing under `working/` is tracked** (user rule, 2026-10-06: "all of working should be untracked by git";
  the `working/` rule in `.gitignore`). Never `git add -f` there. Hook `G1` (log-only, `RULES.md` sect. 31)
  flags a typed git command that names a path under it.
- Write temp scripts to `working/.claude-working/<role>/` (the PM's: `working/.claude-working/pm/`), never
  the system temp scratchpad. PowerShell quoting mangles inline Python
  with braces or quotes - put it in a file and run the file.
- **Backups** (rule in CLAUDE.md): `src/tools/scripts/backup.ps1 save -Label <task> -Files <paths...>` (track
  created files with `-NewFiles`) writes a change set to `.claude/.backups/` (gitignored). `list` shows the set names;
  `purge -Set <name|all>` removes one (bare `purge` throws). `restore -Set <name>` rolls back and stamps restored
  files with the current time, so a restore that touches a header still needs a full rebuild of its consumers
  (HB-0232). At checkpoints, `list` and purge each set older than 48 hours by name.
- **Leftover databases** (rule in CLAUDE.md): a destructive boot's `hb_*__pd_<stamp>z` copy is kept only until its
  change is confirmed; the verify scripts' sweep (`db_schemas.ps1` `Remove-StaleLiveCopies`) drops copies older than
  48 h, and stray `hb_verify_*` schemas go after 24 h. One spotted by hand goes the same way.
- **Delete by fully qualified path only** (user rule, 2026-09-28): "when we do `rm` commands we do fully
  qualified paths not static-unresolvable targets." Every target of a delete command you type - `rm`,
  `rmdir`, `del`, `rd`, `Remove-Item`, `rm -rf` - is a literal absolute path, readable as-is from the
  command: `rm -rf /c/Users/ShadowEvil/source/Helbreath-SDL/Helbreath/working/.claude-working/server/probe`,
  `Remove-Item -Recurse -Force 'C:\Users\ShadowEvil\...\probe'`. Never a relative path, a `$variable`,
  `~`, or `$(...)` or backtick substitution. **Wildcards only for files** (user, 2026-09-28: "wildcards
  are allowed, but only for files. Directories and paths up to the file need to be fully qualified"): a
  wildcard may appear in the FINAL, file-name segment only (`C:\...\probe\*.log`), never in a directory
  segment, and never with a recursive flag (`-r`, `-rf`, `-Recurse`, `/s`) or on `rmdir`/`rd`, since those
  would sweep directories too (PM reading). Hook: `W2`, enforced. **A target wholly in single quotes is literal**
  (HB-0172, 2026-10-06): a `$` or backtick inside `'...'` is a plain character, so `'C:\...\data$d.db'` passes -
  but it must still be absolute. To delete several directories, name each path. Scripts that delete computed paths
  internally (`backup.ps1 purge`, the verify scripts' throwaway directories) are unchanged; the rule is
  about the command line.
  **The PowerShell tool refuses `Remove-Item` under `.claude*` as a `protected path`, even for a literal
  absolute path** (reported by the test agent 2026-09-30, HB-0182; not re-measured). Delete scratch there
  with the Bash tool's `rm` on the literal absolute path (the same W2 rule applies). The same refusal was seen
  for `Remove-Item <dir>\*` with the wildcard in the final segment of a subdirectory, which reads stricter than the
  rule above. Measured 2026-10-05 (removing `binclient/`): `Remove-Item -Path '<abs>\data\maps\*'` outside `.claude`
  was refused the same way, while the Bash tool's `rm -f /c/.../data/maps/*` then `rmdir` per level worked.

## 2. Build and deploy

```
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo
```

Output lands in `build/bin/x64/debug/`. `hba.lib` and `zstd.lib` LNK4099 warnings are known noise (HB-0204): 34 lines per hba consumer and configuration.

**Code change -> build AND deploy; asset-only change -> just deploy** (user rule, 2026-07-26). A build
is minutes of compile for nothing when the change is data inside a `.hba`: the client project's
`DeployClientAssets` target runs `AfterTargets="Build"` (`client.vcxproj`), so building "to be safe" works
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
the orphaned `cl`, `Tracker` and `MSBuild` processes (build tools, unlike `client_d.exe` / `client.exe`) and rebuild.

**Never run two builds of `helbreath.slnx` at once.** Agents share one output tree
(`build/bin/x64/<config>`), so a build is a critical section across the team (found 2026-09-08). Two
concurrent builds corrupt each other's link step, and the error looks nothing like a race:
- `LNK1168` names `client_d.exe`, `client.exe` or a server exe - something is RUNNING and holding the output. Ask the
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
| server | assets only (`server.vcxproj`, the `DeployServerAssets` target) | ONLY when `dev_servers.ps1` restarts |
| loginserver | nothing (no post-build step) | ONLY when `dev_servers.ps1` restarts |

So running `bin/server/worldserver.exe` by hand after a build runs the OLD binary. Note the server
project's `<TargetName>` is `worldserver` - there is no `server.exe`, and its log is `worldserver.log`.

**A running client holds its `.hba` archives open** (hba-lib `d323be6`, HB-0242, 2026-10-01). Each mounted
archive is a snapshot with its files held for the life of the client, so replacing one in `bin/client` is
REFUSED with a sharing violation instead of breaking later reads. An unchanged archive deploys fine with a
client running (robocopy skips it); a changed one makes the deploy fail in about a second with "client asset
deploy failed while client.exe or client_d.exe is running ... Close the client and build or deploy again", and nothing is
copied. If the running client is not one you launched, ask the user to close it.

**`stage/` -> `bin/client` can silently go stale.** The copy is the client project's post-build step, so
if the build is skipped (VS fast up-to-date check, or nothing under `src/` changed) an edited archive
never reaches the running game - and you then debug correct code. Force it with:

```
.\src\tools\scripts\deploy_assets.ps1 -Side client -Dest bin\client
```

Run it from **PowerShell**, never Git Bash: Bash eats the backslash and `-Dest bin\client` becomes `binclient`, a
~790 MB stray copy at the repo root (seen 2026-10-03).

The copy is robocopy `/E`, not `/MIR`, so deleted archives linger in `bin/client/data` forever. Anything
there without a `stage/` counterpart is dead weight and is not mounted. The client mounts archives once
at startup (`category_names` in `asset_archives.h`: general, items, entities, tiles, sounds, minimaps, effects), so
an asset change always needs a client restart.

After deploying, confirm the bytes actually moved - compare a hash of the `stage/` and `bin/client` copy
rather than trusting the build log.

**Check for a running client yourself, never ask blind** (user rule, 2026-10-14: "You keep asking me to close my
client, you can fully check if my client is open."): before a deploy that needs `bin/client` free, run
`Get-Process client -ErrorAction SilentlyContinue | Select-Object Id,Path` and ask the user only if one is running from
`bin\client`. Clients you launched are yours to stop, by PID.

## 3. Running the game

**Client flags** (`parse_arguments` in `application.cpp`) - this is the complete list:

- `--asset-root <path>`
- `--start-screen <name>`, `--no-agent-bridge`, `--agent-bridge-port <n>` (all `DEF_CLAUDE_TESTING` only)

Anything else logs `unknown argument` - that list is exhaustive, so a flag not on it does not exist.
The only client testing path is the agent bridge; there is no capture flag or environment hook, and
none is coming back. **The Debug build makes `bin/client/client_d.exe` and the Release build makes
`bin/client/client.exe` (HB-0683); both live side by side, and Release has no bridge**: `client.exe`
answers `--agent-bridge-port` with `unknown argument`. For bridge work run `client_d.exe` (or, if it is
missing, `build/bin/x64/debug/client_d.exe`) with the working directory
`bin/client` and `--asset-root bin/client` (`agent_bridge_playbook.md` sect. 2).

`--start-screen` takes a closed set (`helbreath_game.cpp`): `menu, loading, account, settings, exit,
login, charselect, charcreate`. There is **no value that boots straight into the world** - reaching it
always means login -> character select -> Start, with the servers up. An unknown name falls back to the
splash with only a log warning.

Launch from `bin/client` (not `build/`), or the asset root and HUD scale resolve wrong. It needs a
**real window**: `SDL_VIDEODRIVER=offscreen` no longer runs the renderer a player does. The client asks
for SDL's `gpu` backend on `vulkan` (`preferred_gpu_driver`, `sdl_renderer.cpp`) and the offscreen video driver
offers only the SOFTWARE renderer (`log_backend_capabilities`), so creation falls back ("falling back to the
default") and the shader paths disable themselves (`m_probe_failed`). Nothing crashes - the client
starts and the bridge answers, which is exactly what makes it a trap. There is no headless mode.
**Minimizing is safe; minimize AFTER launch.** A minimized window used to crash inside the NVIDIA driver
(`nvoglv64.dll`, integer divide-by-zero) because the GPU swapchain was created or resized against a 0x0
drawable. Fixed 2026-09-11: the main loop skips resize, render and present while there is no drawable
area (the agent bridge keeps answering), and `window.cpp` forces a window that STARTS minimized back to
shown before the renderer exists. So `-WindowStyle Minimized` no longer keeps it hidden - launch it
normally and minimize it as a separate step once it is up.

**A running `client_d.exe` or `client.exe` may be the user testing.** A build that fails with `LNK1168` is telling you the
exe is locked. Track the PIDs you launch yourself and stop only those - never a blanket
`Stop-Process -Name client`. If a client you did not launch holds it, ask the user to close it.

**Dev servers**: `src/tools/scripts/dev_servers.ps1` is a *supervisor*, not a launcher. It loops until it
is stopped, hits a crash loop or a refused config (so a foreground call hangs until timeout - background it), writes nothing to stdout (everything goes to
`bin/server/supervisor.log`), copies the exes out of `build/bin/x64/<config>` at each restart, and on
startup force-kills any rival supervisor plus any running `worldserver`/`loginserver` - including a
session the user is mid-test on. Check whether they are already up before starting your own.

**The server config is two files, and comments are allowed** (2026-10-01, HB-0262). `bin/server/worldserver.json`
is tracked and GENERATED: every key at its default with a `//` comment giving its range and how it reloads -
regenerate it with `build\bin\x64\release\worldserver.exe --write-default-config <file>` after a key or a default
changes, never by hand (run from `build/`, the exe needs `bin\server` on `PATH` for the MySQL DLLs, or it exits
`0xC0000135`; measured 2026-10-05, HB-0367). Your own values go in `bin/server/worldserver.local.json` (untracked, `.gitignore`), which holds only the
keys you change and lies over the first; `loginserver.json` / `loginserver.local.json` work the same way. The world
server re-reads both files about 2-4 s after a save and logs one `config: <key>: <old> -> <new> [<class>]` line per
changed key; a file with a mistake is refused whole (`config reload REFUSED: <file>: ...`) and the running values
stay. **At boot a mistake stops the server**: it logs `config REFUSED`, exits with code 78, and the supervisor logs
`CONFIG REFUSED` and exits WITHOUT restarting - fix the file, then start the supervisor again. Scripts never parse
these files with a bare `ConvertFrom-Json` / `json.load` (comments break both) and never rewrite them: PowerShell
dot-sources `src/tools/scripts/server_config.ps1` (`Get-HbServerConfig`), Python uses
`hb_driver.common.read_server_config` or `extract_world_seed.py`'s `read_database_block`. Why:
`.claude/design/decisions/server-tuning.md` (first section).

**The servers need MySQL** (2026-09-29, MySQL switch). The supervisor refuses to start, with one line in
`supervisor.log`, unless the three MySQL client DLLs (`libmysql.dll`, `libssl-3-x64.dll`,
`libcrypto-3-x64.dll`) sit in `bin/server` (`deploy_assets.ps1 -Side server -Dest bin\server` copies them)
and the server named by the `database` block of `bin/server/worldserver.json` accepts a TCP connection;
it checks MySQL again before every restart, so a MySQL that went away does not become a crash loop. The two
servers start TOGETHER: each waits, bounded by `database.ready_wait_seconds` (default 300), for the schemas
the other ensures, and neither listens until all three are ready. So there is no start order and no
single-threaded warm-up step.

**The supervisor does not survive the session.** It runs as a background task of the Claude session, so
a session restart or a Windows reboot takes it and both servers down - it happened on 2026-09-11 after a
forced overnight update. There is deliberately NO Windows autostart (user rule, 2026-09-11): the PM checks
`bin/server/supervisor.pid` and the server processes at the start of every session and restarts the
supervisor itself. The supervisor never starts MySQL - it exits with a logged line when it is down.

## 4. Verifying a change

There is no test project. What exists instead - each stands up throwaway MySQL schemas and exits
non-zero on failure (2026-09-29, MySQL switch):

- `db_migrate_verify.ps1` - the schema and data-migration system, all three schemas
- `world_boot_verify.ps1` - the world server reaches a serving state
- `world_self_test_verify.ps1` - `worldserver --self-test`
- `handoff_verify.ps1` - the login -> world handoff
- `load_measure.ps1` - server latency against bot count (`performance_measurement.md`)

Each run owns its own schemas, `hb_verify_<tag>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata}` (tag
1-8 of `[a-z0-9]`, all lower case, at most 43 characters), created by the run, dropped at its end (on
failure too) and swept when older than 24 hours. The helpers are `db_schemas.ps1` (names, the drop and
sweep guards, `Invoke-HbMysql`) and `verify_servers.ps1` (starts and stops the throwaway server pair). A
test never touches `hb_world`, `hb_player` or `hb_gamedata`; the drop and sweep helpers refuse every name
outside the `hb_verify_` shape. `-NoBuild` reuses the existing build output. The two servers start
together in these runs too - a world alone never serves, since it waits for the login server's
`player` schema - except `world_self_test_verify.ps1`, whose `--self-test` boot ensures the world
schema alone.

World content is data, not a script's output: it rides in the data migrations in
`stage/server/db/world/data/`, and `extract_world_seed.py` writes a new one from a live `hb_world`
(`stage/server/db/world/data/README.md`). The hand-run dev fixtures `stage/server/db/dev/*_fixture.sql` are MySQL (P6, 2026-09-30): each is its
own transaction, run with `Invoke-HbMysql -AllowWrite -Schema hb_player -InputFile <file>` (a fixture writes, so
it needs `-AllowWrite`; see sect. 5), and its header says what it needs and what it refuses.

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

*Rewritten 2026-09-29 for the MySQL switch.* The three databases are MySQL 8.4 schemas, `hb_world`,
`hb_player` and `hb_gamedata`, on the server at `127.0.0.1:3306` that the `database` block of
`bin/server/worldserver.json` and `loginserver.json` names. The schema names are the same in every
channel (`<server>.hb_<kind>.<table>`, user decision 2026-09-29): DEV, TEST and PROD are separated by
separate MySQL servers, and each schema carries a `database_environment` stamp table that the servers
check before any write - a schema stamped for another channel, or with tables and no stamp, is refused.
DEV connects as `root` / `root` (user decision, tracked in the dev json); TEST and PROD read credentials
only from `HB_DB_USER` / `HB_DB_PASSWORD` and refuse `root`.

**Read with `Invoke-HbMysql`, and only SELECT.** It is READ-ONLY by default (HB-0130, 2026-09-30): the session
runs `SET SESSION TRANSACTION READ ONLY`, so the server refuses any INSERT / UPDATE / DELETE / DDL with error 1792
(the message says to pass `-AllowWrite`), and a `-Query` that changes a server setting (`SET GLOBAL`) or undoes
read-only is refused before it is sent. Only an owner's write passes `-AllowWrite` (a fixture, a restore, a
verify schema's setup and drop - the scripts already do). The guard stops accidents, not intent: an
`-InputFile` script is not scanned. Dot-source the helper and query:

```powershell
. C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath\src\tools\scripts\db_schemas.ps1
Invoke-HbMysql -Query 'SELECT id, internal_name FROM maps ORDER BY id' -Schema 'hb_world'
```

It runs `mysql.exe` (from `C:\Program Files\MySQL\MySQL Server 8.4\bin`, else `PATH`), takes the
credentials from the json `database` block (or `HB_DB_USER` / `HB_DB_PASSWORD`), and passes the password
through the child process's environment, never a command line. Anyone but the owner (PM or `sql`) issues
read-only SELECTs. There is no file to copy; a query on the wrong schema is still possible, so always
name `-Schema`. Snapshots before
hand work are `src/tools/scripts/db_snapshot.ps1` (`mysqldump` into a `.claude/.backups` set).

**`db_snapshot.ps1 restore` is for the local DEV server only** (HB-0141). The schema names are the same in every
channel, so the guard reads the server and the `database_environment` stamp, not the name: a restore is refused,
and `-Force` does not override it, when the host is not loopback, when the target's stamp or the dump's own stamp
names a channel other than `DEV`, or when the target holds tables but no stamp (an `hb_verify_` scratch target is
exempt from that last one). After a restore the foreign keys that start or end in the schema are checked for
orphan rows (HB-0142; a dump replays `FOREIGN_KEY_CHECKS = 0`), and orphans fail the restore;
`db_snapshot.ps1 orphans -Schema <schema>` runs the same read-only check on any schema.

**What is in them.** `hb_world` holds the game's authored content (maps, creatures, items, spells, the
dialogue tree, localization), carried by the data migrations in `stage/server/db/world/data/` - the
newest baseline is `0020_seed_world_content.sql` (HB-0391, map-bound random spawns; like 0017 before it for
HB-0388, it needed one DEV `--allow-destructive-schema` boot). `hb_player` (accounts, characters, their items and
spells) and `hb_gamedata` (runtime state: ground items, spawned creatures, sky, buy-back) start empty and
are throwaway. The proof that an `hb_world` still holds the seed's content:

```
python src/tools/scripts/extract_world_seed.py --hash --mysql hb_world --config bin/server/worldserver.json
```

**Rebuilding in DEV is dropping the schema.** There is no "delete the `.db` file". Stop the servers, drop
the schema, start them, and they recreate it from the models; only `hb_world`'s rows matter and they come
back from the seed. `--allow-destructive-schema` (DEV only) is the other route, for a model change that
loses data: the world server applies it to `hb_world` and `hb_gamedata`, the login server to `hb_player`,
and each first copies the schema to `<schema>__pd_<UTC>z`. The SQLite files the switch retired are
archived under `working/reference/historical/databases/` (P6, 2026-09-30); a json still carrying the old
`databases` block loads and the block is ignored.

**The servers embed the schema library** (`hb_schema`, `src/schema/`): the world server ensures `hb_world`
and `hb_gamedata`, the login server `hb_player`, in the cold-start order world -> player -> gamedata with
the bounded waits described in sect. 3. The login <-> world link compares a hash of the built
`hb_schema.lib` (messages `0x0105` / `0x0106`) and refuses on a mismatch, so a Debug and a Release server
cannot be mixed; start both from one configuration. Detail: `versioning/database_versioning.md`.

Second trap (changed 2026-09-29, MySQL plan P1): every map and spell reference is an INTEGER id -
`gameobject_spawns.map_id`, `map_teleports.source_map_id` / `dest_map_id`, `character_position.map_id`,
`character_spells.spell_id`, `ground_items.map_id`, `sky_state.map_id` - and `spawned_creatures` stores no
map at all (a creature's map is its spawn's). Query by id, or join `maps` / `spells` in `hb_world` for the
name; a `where map = 'default'` from older notes finds no such column.

Editing a spawn definition in `hb_world` does not touch already-spawned instances persisted in
`hb_gamedata` - stop the server, delete the stale `spawned_creatures` rows, restart. (Deleting the spawn
itself cascades to them, through the cross-schema key.)

**A live session OVERWRITES what you write to `hb_player`, every few minutes.** `save_all_players`
runs `save_player` for every entered session at each world save (every `world_save_interval_seconds`, 240 s, in
`world_runtime.h`, and `save_player` also runs on a death, a map move and a leave), writing `cur_mp`, `cur_hp` and
position from the session's own memory. So editing a character's row while ANY session holds that
character - including a forgotten raw-wire probe from an earlier task - is silently reverted, and the
row you read back is whichever session saved last. Measured 2026-09-06 (when saves came about once a minute):
three mana top-ups were each undone within a minute by a leftover probe process nobody remembered starting. **Before writing to
`hb_player`, check for entered sessions in `worldserver.log` and for stray `python`/`client`
processes.**

**`player entered:` now prints CURRENT/MAXIMUM for all three pools**, e.g.
`[hp 62/80 mp 12/239 sp 54/54 hunger 88/100]` (`world_runtime_sessions.cpp`). It used to print the maxima
under bare `hp`/`mp`/`sp` labels, which produced one confident wrong reading of a live session's mana
(2026-09-06) and is why the labels were changed on 2026-09-08. So the line now DOES answer whether a
character has the mana to cast something - read the first number.

**Check whether a character is online yourself before asking** (user rule, 2026-10-11: "you can also check instead of
asking me"): the world log writes a DEBUG `traffic: '<name>' on '<map>' ...` line every 10 s while a character is
online; if the last one is minutes old, it is out. `hb_player` has no online column (only `last_login_at`). Still
snapshot `hb_player` (`db_snapshot.ps1`) before the write.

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

One caveat on the client bridge: it accepts a **single** connection at a time (kept by user decision,
2026-10-05). If the MCP server is already attached, a second raw socket just waits, and so does the
`hb_flow.py` CLI (it times out on `ping`): once a client is registered, run flows with the MCP `hb_flow` tool
(`agent_bridge_playbook.md` sect. 2b).
