# agent bridge playbook sect. 2 - launching a client to drive

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before launching a debug client for the bridge, or when the client comes up minimized, stale or without a bridge. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

1. Build debug: `& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo`
2. Run it **from `bin/client`**, in a **real window** - there is no headless mode any more:
   ```powershell
   Start-Process -FilePath '.\client_d.exe' -ArgumentList '--start-screen','login' `
     -WorkingDirectory (Resolve-Path '.\bin\client') -PassThru
   ```
   **Do not set `SDL_VIDEODRIVER=offscreen`.** The renderer asks for SDL's `gpu` backend on `vulkan`
   (`sdl_renderer.h:191-192`, `sdl_renderer.cpp:88-92`) and the offscreen video driver offers only the SOFTWARE renderer
   (`sdl_renderer.cpp:187-188`), so renderer creation falls back (`sdl_renderer.cpp:125-134`) and every
   shader path switches itself off (`... exposes no GPU device`, `sdl_renderer.cpp:1131`). It does
   not crash - **that is the trap**: the client starts, the bridge answers, screenshots come back, all
   off a backend no player runs. Minimize the window once it is up, or park it behind another; nothing hides it. Do not rely on
   `-WindowStyle Minimized`: a window that starts minimized is forced back to shown before the renderer
   exists (a 0x0 start used to crash the NVIDIA driver), so minimize it as a separate step after launch.
   **Restore it before any screenshot you mean to look at, and before any click or probe you mean to
   trust:** a minimized client skips render and present (`.claude/docs/environment.md` sect. 3.1), so
   `hb_screenshot` returns the last frame from BEFORE it was minimized, with no error (measured
   2026-09-15 - a capture of weather that had not been drawn yet). The same stall can also break the COORDINATE
   transform, which reads the presentation rect: in one run `hb_probe` reported `ui_width` 640 on a
   1920x1080 16:9 window while minimized and returned `world_tile`s that matched no real arrival, so
   click-to-move wandered, and restoring put `ui_width` back to 853 and made `world_tile` exact again; a
   second run the same day found `hb_probe` STAYING correct while minimized. So the probe is unreliable,
   not reliably broken - do not trust a coordinate taken while minimized either way. **A plain
   `Start-Process` launch can come up minimized on its own** (`IsIconic` true with no minimize step), and
   the first screenshots then come back byte-identical and stale with no error, so check the window state
   right after launch and restore before you read anything (both measured 2026-09-15).

   Launch from `bin/client` so the asset root + HUD scale are correct. `--start-screen <name>` boots
   straight to a screen. The set is CLOSED - `menu, loading, account, settings, exit, login, charselect,
   charcreate` - and there is no value that boots into the world; reaching it always means login ->
   char-select -> Start with the servers up. An unknown name silently falls back to the splash.
   **The loading screen IS reachable** (HB-0361 - the ticket's premise, "the bridge starts only after
   `assets_ready`", was wrong). The bridge starts right after `game.initialize()`, before any loading stage, so
   `--start-screen loading` has a live bridge for the whole ~3 s load (measured: `loading_screen` at t~0.5 s,
   `main_menu` at t~3.5 s). Any OTHER start screen runs the stages inside `initialize()`, before the bridge is up.
   The loading screen has no widgets (`hb_widgets` reports nothing); read it with a screenshot.
   The bridge is compiled ONLY into DEBUG builds, so the DEBUG client must be what's deployed.
   **Fallback when `bin/client/client_d.exe` is missing** (only `client.exe`, the Release build, is
   there; it has no bridge and answers `--agent-bridge-port` with `unknown argument`). Run the Debug exe
   where it was built and point it at the deployed assets, keeping the working directory at `bin/client`:
   ```powershell
   $root = Resolve-Path '.\bin\client'
   Start-Process -FilePath (Resolve-Path '.\build\bin\x64\debug\client_d.exe') `
     -ArgumentList '--asset-root',"$root",'--start-screen','login' `
     -WorkingDirectory $root -PassThru
   ```
   This leaves the deployed `bin/client` exes alone. The same launch works per port in sect. 2a.
3. **Rebuilding while a client runs fails** the deploy copy (the exe is locked). Stop the client first.
   Also: BOTH Debug and Release deploy to `bin/client` (last build wins), and Release has NO bridge - so
   if you build Release, build Debug again afterward or `bin/client` will hold a bridgeless exe (or use the
   fallback above).
4. Login / gameplay needs the **dev servers up** (`src/tools/scripts/dev_servers.ps1`), and those need
   **MySQL** running (2026-09-29, MySQL switch: the supervisor refuses to start without it and without the
   three MySQL DLLs in `bin/server` - `environment.md` sect. 3.2). It is a blocking
   supervisor, not a launcher: it loops forever (background it, or a foreground call hangs to timeout),
   prints nothing to stdout (see `bin/server/supervisor.log`), and on startup force-kills any rival
   supervisor AND any running `worldserver`/`loginserver` - including the session the user is testing on.
   Check whether they are already running before starting your own. It also copies the server exes out of
   `build/` at each restart, so a rebuilt server only takes effect after a supervisor restart.

**MCP registration (both connectors).** Repo-root `.mcp.json` registers two project MCP servers:
`helbreath-client` (this bridge; stdio `py -3 src/tools/agent_mcp/agent_mcp.py`) and `hba-workbench`
(edit `.hba` archives live - http, bearer token; see `.claude/docs/hba-workbench-mcp.md`). Their tools
appear as `mcp__helbreath-client__hb_*` and the workbench tools. Key facts:
- Tools load into the agent toolset **only at Claude Code session start** - after editing `.mcp.json`,
  **restart** (and approve on first use). They do NOT show in the desktop app's "Connectors" settings pane
  (that pane is for remote/OAuth connectors); project MCP servers surface as tools instead.
- Each server only answers while its backing process runs: `helbreath-client` needs a **debug client** on
  8791; `hba-workbench` needs the **Workbench app running, launched with `--mcp`**.
- To exercise the client bridge WITHOUT the MCP host loaded, open a socket to `127.0.0.1:8791` and send
  one JSON object per line (see section 8). (Direct-wire is a fallback, not the normal path - drive via
  the `mcp__helbreath-client__*` tools once they are loaded.)
