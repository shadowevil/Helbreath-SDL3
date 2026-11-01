# agent bridge playbook sect. 8 - test fixtures and the direct-wire check

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before using a test account or fixture, planning a faction or multi-client test, or driving the raw socket without the MCP tools. Section numbers cited inside are the playbook's (the index maps each to its file).*

- **Test logins come from the PM's pool** (HB-0205, 2026-09-30). `hb_player` was built empty on 2026-09-29, so
  the old accounts (`wave2test`, `syncacc01`..`08`, `botprobe`) are gone; `pool01`..`pool10` (characters
  `Pool01`..`Pool10`) replace them. **Request one from the PM** (SendMessage to `main`): it checks one out
  (a plain character, not kitted), and replies with the names; read the password through
  `src/tools/test_accounts/test_accounts.py password` (flags: `2b-reusable-flows.md`, "Test accounts"). Make your own account through the client's
  **New Account page** (or over the wire: `account_create_request` / `character_create_request`) only when the
  PM says the pool is exhausted, and say so in your report. Passwords are hashed, so an existing account's
  cannot be recovered. Never touch `ShadowEvil` if it exists - it is the user's.
- **Every pool character is a GM** (user, 2026-10-31: "Any bot can have GM - since we are in debug, bots can only
  exist in debug, so no harm"): `accounts.is_gm_available = 1` and `character_roles.role_level` 50 (Pool07: 100),
  so the whole GM command set (teleport, `/spawn`, ...) works. A re-provisioned pool account gets the same grant.
- **Kits are retired** (HB-0732, 2026-10-23): the test-kit and item-granting fixtures are gone, and the pool
  characters are not kitted. After entering the world, equip your character with the **bot chat commands**.
  A client driven by an MCP agent is flagged as a bot (HB-0723, Debug builds only); on a Debug world server a
  bot may run these with no GM role, targeting only itself or another bot (a GM, role 50, has them on any
  server): `/createitem` (items), `/setlevel <level> [player]` (clamped to the level cap, 19 for a traveler),
  `/setstats <str> <vit> <dex> <int> <mag> <spi> <agi> [player]` (each 10..200; refused if the level has not
  earned the points), `/learnspell <spell|all> [player] [--force]` (INT/SPI enforced unless `--force`),
  `/forgetspell <spell> [player]`. Chat commands share a rate limit: 3 at once, then one every 2 s, so space
  them out. Say in the report that level, stats, items and spells were granted, not earned.
- **Faction tests use a hand-run fixture.** A new character has no faction (faction selection is unbuilt,
  `characters.faction` has no writer, and no command sets one), so a faction test uses
  `stage/server/db/dev/player_chat_faction_fixture.sql` (the only fixture left; two Elvine and one Aresden character
  on one account, two of a side on purpose - a lone member only ever sees its own echo). It is MySQL since P6: run it
  with `python src/tools/scripts/db_schemas.py --allow-write --schema hb_player --input-file <file>`, PM only.
- **Shops are a walk away.** Every interactable NPC (`tom`, `gandalf`, `marta`)
  lives on an interior; the town map's spawns are all `interactable=0`. Route from the spawn:
  `default` -> `arefarm` via tiles (80-82,75-76), then `arefarm` -> `bsmith_1f` via (73-75,86-87)
  (`hb_world.map_teleports`, which references maps by id - see the Server DBs bullet).
- **Attack target:** GM `/spawn` a creature next to you, or use a weak creature. The crossroads `training_dummy` was
  removed (user, 2026-10-30, HB-0795: its entry in `stage/server/dev/test_spawns.json` is gone); creature 101 still
  exists in `hb_world`, so `/spawn training_dummy` gives a stationary target when one is wanted.
- **A first-character-sensitive behaviour needs that character in its OWN `hb_text` call.** A
  multi-character `hb_text` arrives as ONE text-input event, so per-keystroke logic never runs on the
  head of the string: `hb_text "!hello"` leaves a literal bang in the chat field on the SAY channel,
  while `hb_text "!"` then `hb_text "hello"` consumes it and flips to FACTION. This has produced a
  false "invoker consumption is broken" finding twice now. The same trap applies to anything keyed on
  position zero, and to paste.
- **There is no way to inject a raw WIRE packet into a connected GUI client.** The bridge injects
  synthetic input only, so a server message the client cannot be provoked into causing - a
  `chat_rejected` whose reason the client gates locally - can be seen on a raw socket but never seen
  RENDERING. A standalone game-wire client is the workaround:
  `.claude/scratch/test/raw_wire_client.py` is one (untracked; moved 2026-10-20, HB-0704), built by reverse-engineering the login ->
  enter_game -> world_enter handshake and the `fixed_string` vs length-prefixed `string` framing out
  of `protocol.cpp`.
- **Character-select slot order is NOT the order anyone lists the characters in.** Read it from
  `character_select_screen.cpp::entry_rect()` - slot0 (136,142), slot1 (319,142), slot2 (502,142),
  slot3 (136,222) - and confirm the name on screen before entering: on the old four-character
  account the third and fourth were the other way round from every prose list, and a wrong pick
  silently changes the faction, which invalidates a whole routing test.
- **An extra client is addressed through the MCP tools now, not a hand-rolled socket.** Launch it on
  its own `--agent-bridge-port`, `hb_clients {action:'discover'}`, then pass `client:'c2'` (section
  2a). The MCP server holds one long-lived connection per client. This supersedes the old advice to
  drive extras from a private script - which stood only because the tooling could address one client;
  the underlying point still holds, that a `python -c` per command costs real seconds and once ate
  into a say bubble's 6-second life, producing false "the bubble is already gone" readings.
- **Multi-instance testing: never share a screenshot between clients.** Two clients launched with
  identical arguments came up at DIFFERENT window sizes (1440x1080 and 1920x1080; cause unidentified,
  possibly `bin/client/client.json` being absent). A `space:"window"` pixel measured off one client's
  screenshot therefore aims at the wrong logical point in another, silently - it does not error, it
  just clicks the wrong thing. That is what produced a wrong character selection and, from there,
  bug 0004. Take a screenshot PER CLIENT (with several registered, `hb_screenshot` puts the handle in
  the filename - `trio_c2.png` - so a capture can always be attributed), or use bare LOGICAL
  coordinates for menu screens: `character_select_screen.cpp::entry_rect()` gives the slot centres as
  slot0 (136,142), slot1 (319,142), slot2 (502,142), slot3 (136,222). The same trap makes
  `hb_parallel`'s `clients` + shared `steps` shorthand wrong for anything with a coordinate in it -
  use the `groups` form and give each client its own measured point.
- **Server DBs:** MySQL schemas `hb_world`, `hb_player`, `hb_gamedata` (2026-09-29; the old SQLite
  files are archived under `working/reference/historical/databases/`). Read them with `db_schemas.py --query` from
  `src/tools/scripts/db_schemas.py`, SELECT only - `environment.md` sect. 5. There is no WAL trap any
  more. Every map and spell reference is an INTEGER id (`gamedata` `spawned_creatures` stores no map;
  `map_teleports` uses `source_map_id` / `dest_map_id`), so `where map = 'default'` finds no such column -
  join `hb_world.maps` for the name.

Drive the bridge directly (no MCP host), e.g. to smoke-test after a change. **Each client accepts ONE
connection at a time** - if the `helbreath-client` MCP server has that client registered it holds that
client's socket for its whole process lifetime, so this snippet will just wait. Use one or the other
for a given client (a client the MCP server has never touched is free; a scan is what makes it touch
one). The `hb_flow.py` CLI is one such connection too (sect. 2b). Remember the wire argument names (`value`, `name`, `path`) differ from the tool schemas - see
section 5.
```python
import json, socket
s = socket.create_connection(("127.0.0.1", 8791), timeout=5); buf = b""
def call(cmd, args=None, _id=[0]):
    global buf; _id[0] += 1
    s.sendall((json.dumps({"id": _id[0], "cmd": cmd, "args": args or {}}) + "\n").encode())
    while b"\n" not in buf: buf += s.recv(65536)
    line, _, buf = buf.partition(b"\n"); return json.loads(line)
print(call("ping"))
print(call("get_state"))
print(call("probe_point", {"x": 960, "y": 540, "space": "window"}))
```
`call()` returns the whole wire reply `{id, ok, result}`: the journal and frame-time fields (and every other payload) are nested under `result`, so read `call(...)["result"][...]`, not the top level.
Client-side command names map to the tools (`probe_point` = `hb_probe`, `set_text` = `hb_set_text`,
`kill_player` = `hb_kill_player` (no arguments; replies `{"sent": true}`),
`mouse_move`/`click`/`wheel`/`key`/`text`/`screenshot`/`get_state`/`ping`).

## Gotchas

*Moved here from sect. 7 (HB-0703): the map, account-password and practice-dummy gotchas.*

- **Grass look (HB-0823):** a Debug client applies the active preset in `bin/client/dev/grass_look.local.json` from its
  first frame, in place of the archive's look; grass captures and grass timings follow that file whenever it exists, so
  a brief that needs the shipped look checks the file is absent first, or says which preset is active.

- **Getting back to town:** cast the Recall spell (grant it with the bot spell command if missing), or create a
  Recall Scroll with the bot item command and use it, instead of walking (user, 2026-10-24: "Much faster"). End a
  field test in town before logging out.

- **Town vs monster maps.** The starting spawn (map 1, "Traveler Zone") is a safe town with NPCs (for an attack
  target see "Attack target" above). Real monsters
  (slime/orc/skeleton/...) spawn on OTHER maps (see `hb_world.creature_spawns`).
- **Passwords are hashed** in `hb_player` - you cannot recover an existing account's password. Make a
  fresh account via the New Account page when you need known credentials.
