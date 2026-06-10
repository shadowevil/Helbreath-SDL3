# run

Per-application test environments. Each subfolder is the debugger **working directory**
for its project (set via `LocalDebuggerWorkingDirectory` in the vcxproj), so configs,
logs, and runtime state persist across rebuilds and never mix with compiler output.
Binaries stay in `build/bin/` — wiping `build/` never touches this folder.

- `client/` — client settings, logs
- `server/` — game-server configs, world data, logs
- `loginserver/` — account store, configs
