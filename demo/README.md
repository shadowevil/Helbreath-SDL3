# helbreath offline demo (HB-0568)

One exe that plays the beginner map `default` with the REAL client and the REAL world server, and no login server,
no MySQL and no saves on the recipient's machine. Closing it erases all progress: everything lives in memory, and
the only files it writes are config files and logs.

## architecture

```
demo.exe
  real client (src/client, compiled in place)        -- talks TCP to 127.0.0.1 through its own world_connection
  real world server (src/server, compiled in place)  -- minus main.cpp, app.cpp, schema_identity.cpp, self-tests
  login server's world_link (src/loginserver)        -- the inter-server hello + preload, unchanged
  demo/src/world_host.cpp       -- app.cpp's boot over the snapshot; volatile_persistence_backend; the character
                                   made by shared character_creation from content/demo_config.json
  demo/src/login_link.cpp       -- the login server's enter-game step: preload_request -> ticket
  demo/src/main_menu_screen.cpp -- LINK-TIME replacement: waits for the world, enters it with the ticket
  demo/src/main.cpp             -- starts the world thread beside the client
  demo/src/db/*                 -- LINK-TIME replacements of shared/db/connection.cpp, database.cpp, both
                                   schema_identity.cpp and the two hb_schema calls the world makes: the facade
                                   read from content/snapshot.json; single-row inserts only, every other write
                                   fails loudly
```

Nothing under `src/` is edited. `tools/gen_project.py` generates `demo.vcxproj` from the client and server projects.

## content

- `content/snapshot.json` - hb_world's rows plus the empty player/gamedata tables, baked read-only by
  `tools/bake_snapshot.ps1` (self-checked against every table name src/server uses).
- `content/demo_config.json` - the account and the character creation request (name, look, stats).
- `content/worldserver.local.json` - over bin/server/worldserver.json: loopback bind, demo ports, assets under
  `server/`, no chat log.
- `content/demo_lang.json` - the window title ("Helbreath SDL Demo" + client release and Build ID).

## build, package, run

1. `python demo/tools/gen_project.py` (when the client or server file list changed).
2. `powershell -File demo/tools/bake_snapshot.ps1` (read-only against the dev databases).
3. Build `demo/demo.slnx`, Release x64, `/nodeReuse:false`, never alongside another build of the repo.
4. `powershell -File demo/tools/package.ps1` -> `demo/published`, with a before/after size per archive.
5. Run `demo/published/demo.exe`, or zip `demo/published` and send it.

`tools/trim_archive` copies a .hba keeping only what `default` references (the rules are in package.ps1).
