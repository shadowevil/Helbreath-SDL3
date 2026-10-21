# environment sect. 4 - verifying a change

*Part of [`environment.md`](../environment.md) (the index). Read before claiming a change works, when choosing which verify script to run, or when you need to know what the agent bridge can and cannot prove.*

There is no test project. What exists instead - each stands up throwaway MySQL schemas and exits
non-zero on failure (2026-09-29, MySQL switch):

- `db_migrate_verify.py` - the schema and data-migration system, all three schemas
- `world_boot_verify.py` - the world server reaches a serving state
- `world_self_test_verify.py` - `worldserver --self-test`
- `handoff_verify.py` - the login -> world handoff
- `load_measure.py` - server latency against bot count (`performance_measurement.md`)

Each run owns its own schemas, `hb_verify_<tag>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata}` (tag
1-8 of `[a-z0-9]`, all lower case, at most 43 characters), created by the run, dropped at its end (on
failure too) and swept when older than 24 hours. The helpers are `db_schemas.py` (names, the drop and
sweep guards, `invoke_mysql`) and `verify_servers.py` (starts and stops the throwaway server pair). A
test never touches `hb_world`, `hb_player` or `hb_gamedata`; the drop and sweep helpers refuse every name
outside the `hb_verify_` shape. `--no-build` reuses the existing build output. The two servers start
together in these runs too - a world alone never serves, since it waits for the login server's
`player` schema - except `world_self_test_verify.py`, whose `--self-test` boot ensures the world
schema alone.

World content is data, not a script's output: it rides in the data migrations in
`stage/server/db/world/data/`, and `extract_world_seed.py` writes a new one from a live `hb_world`
(`stage/server/db/world/data/README.md`). The hand-run dev fixtures `stage/server/db/dev/*_fixture.sql` are MySQL (P6, 2026-09-30): each is its
own transaction, run with `python src/tools/scripts/db_schemas.py --allow-write --schema hb_player --input-file <file>` (a fixture writes, so
it needs `--allow-write`; see sect. 5.1), and its header says what it needs and what it refuses.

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
