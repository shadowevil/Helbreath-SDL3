# Working environment (read before running anything)

*SPLIT 2026-10-20 (HB-0701): this file is the INDEX; the rules live in `.claude/docs/environment/`, one sidecar per topic. Judgment (documentation_standards.md sect. 1): readers arrive for ONE section (a delete rule, the build line, a DB query), and the sections stand alone, so a lookup now costs this index plus one target instead of 30 KB. Section 6 is small and stays here in full. **Section numbers are unchanged** - "environment.md sect. N" still resolves, to the sidecar named below. Binding rules stay in full in `CLAUDE.md` or the global `~/.claude/CLAUDE.md` (the two auto-loaded files; `documentation_standards.md` sect. 4); the sidecars carry the mechanism.*

How to build, run, verify and inspect this project. Facts in the sidecars are checked against the source,
not remembered - each one is cited so it can be re-checked when it rots.

## Contents

**Sect. 1 - shells, write scope, backups, deletes** (four sub-sidecars; a brief can name just one)

- **1.1 shells** - PowerShell 5.1 has no `&&` / `||`, double-quoted strings eat backticks, the Bash tool mangles MSBuild switches. Read before your first command of a session, or when a command fails for a parse or quoting reason.
  -> [`environment/1.1-shells.md`](environment/1.1-shells.md)
- **1.2 write scope** - writes stay inside the repo (global write guard), nothing under `working/` or `.claude/scratch/` is tracked, scratch goes in `.claude/scratch/<role>/<task>/` (gitignored). Read before writing, copying or moving anything outside `src/` and `stage/`, or when a hook rejects a write.
  -> [`environment/1.2-write-scope.md`](environment/1.2-write-scope.md)
- **1.3 backups and leftover databases** - `backup.py` verbs (`save` / `list` / `purge` / `restore`) and the restore caveat, the 48 h set purge, `__pd_` copies and `hb_verify_*` schemas. Read before editing or deleting an existing file, at a checkpoint, or on spotting a stray schema.
  -> [`environment/1.3-backups.md`](environment/1.3-backups.md)
- **1.4 deletes** - fully qualified paths only, wildcards in the final file-name segment only, single-quoted targets are literal (global write guard), and the `.claude*` protected-path refusal with its Bash `rm` workaround. Read before typing any `rm` / `rmdir` / `del` / `Remove-Item`, or when the global write guard refuses one.
  -> [`environment/1.4-deletes.md`](environment/1.4-deletes.md)

**Sect. 2 - build and deploy** (two sub-sidecars)

- **2.1 building** - the MSBuild command lines (solution and single project), `/nodeReuse:false` and background builds, orphaned `cl.exe`, never two builds at once, `LNK1168` vs `LNK1104`, the Build ID stamp. Read before running MSBuild or when a build hangs or fails.
  -> [`environment/2.1-build.md`](environment/2.1-build.md)
- **2.2 deploying** - code change = build AND deploy, asset-only = deploy only, the asymmetric client / server / loginserver deploy, a running client locking `.hba` archives, the stale `stage/` -> `bin/client` copy and `deploy_assets.py`, checking for a running client yourself. Read after building or editing an asset, or when the running game does not show your change.
  -> [`environment/2.2-deploy.md`](environment/2.2-deploy.md)

**Sect. 3 - running the game** (two sub-sidecars)

- **3.1 the client** - the complete client flag list, `client_d.exe` (Debug, bridge) vs `client.exe` (Release, no bridge), `--start-screen` values, real window required (no headless), minimize after launch, never blanket-kill a client. Read before launching a client or passing it a flag.
  -> [`environment/3.1-running-the-client.md`](environment/3.1-running-the-client.md)
- **3.2 the servers** - `dev_servers.py` as a supervisor, the two-file server config (`worldserver.json` generated + `.local.json`) and the exit-78 refusal, the MySQL DLL and connection requirement, the supervisor not surviving the session. Read before starting or restarting servers, editing a server json, or when they will not come up.
  -> [`environment/3.2-running-the-servers.md`](environment/3.2-running-the-servers.md)

**Sect. 4 - verifying a change**

- **4 verifying** - the verify scripts (`db_migrate_verify`, `world_boot_verify`, `world_self_test_verify`, `handoff_verify`, `load_measure`) and their throwaway `hb_verify_*` schemas, world content as data migrations, what the agent bridge can and cannot prove, the cheap `client.log` check. Read before claiming a change works or picking a verify script.
  -> [`environment/4-verifying-a-change.md`](environment/4-verifying-a-change.md)

**Sect. 5 - the server databases** (three sub-sidecars)

- **5.1 access and snapshots** - MySQL 8.4 schemas `hb_world` / `hb_player` / `hb_gamedata`, `db_schemas.py --query` read-only by default, `db_snapshot.py` and its DEV-only restore guard. Read before any query, snapshot or restore.
  -> [`environment/5.1-database-access.md`](environment/5.1-database-access.md)
- **5.2 contents and rebuilding** - what each schema holds, proving `hb_world` still holds the seed, rebuilding in DEV by dropping the schema, `--allow-destructive-schema`, the integer map/spell id trap, stale spawned creatures. Read before a query joining maps / spells / spawns or before dropping a schema.
  -> [`environment/5.2-database-contents-and-rebuild.md`](environment/5.2-database-contents-and-rebuild.md)
- **5.3 writing player data** - a live session overwrites `hb_player` every save, the `player entered:` current/maximum line, checking online state from the world log. Read before ANY write to `hb_player`.
  -> [`environment/5.3-writing-player-data.md`](environment/5.3-writing-player-data.md)

**Sect. 6 - MCP servers** - below, in full (too small to earn a hop).

## 6. MCP servers

Registered in `.mcp.json`; each only answers while its backing process runs.

- **`helbreath-client`** - the agent bridge into a running debug client (port 8791).
  See `agent_bridge_playbook.md`.
- **`hba-workbench`** - the archive editor. See `hba-workbench-mcp.md` and `assets.md`.

Their tools load into the agent's toolset only at session start. If they are absent, you do not need a
restart: both speak a documented raw protocol you can drive from a script - a newline-delimited JSON
socket for the client bridge, JSON-RPC over HTTP for the workbench. The client bridge's is written up in
`agent_bridge_playbook/2-launch-a-client.md` (the raw-socket bullet) and
`agent_bridge_playbook/8-test-fixtures-and-direct-wire.md` (the snippet). The workbench's is NOT written up as a
procedure: `hba-workbench-mcp/1-connect.md` gives only the endpoint and bearer token and says to call it as
JSON-RPC over HTTP (checked 2026-09-29; the upstream `hba-workshop` copy of that doc has no such section either).

One caveat on the client bridge: it accepts a **single** connection at a time (kept by user decision,
2026-10-05). If the MCP server is already attached, a second raw socket just waits, and so does the
`hb_flow.py` CLI (it times out on `ping`): once a client is registered, run flows with the MCP `hb_flow` tool
(`agent_bridge_playbook/2b-reusable-flows.md`).
