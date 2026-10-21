# agent bridge playbook sect. 5 - end to end: log in -> world -> combat

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before logging in by hand, creating an account, or driving a first fight; also holds the wire-argument-name table. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

The verified sequence (menu-screen coords are logical; in-world uses `space:"window"`).

> **Wire argument names differ from the MCP tool names.** Driving the socket directly (section 8), the
> arguments are what `agent_bridge.cpp` parses, NOT what the tool schemas show: `set_text`/`text` take
> **`value`** (not `text`), `key` takes **`name`** (not `key`), and `screenshot` takes an absolute
> **`path`** (the MCP layer is what maps a friendly name to a path and creates the directory - the
> client will not). `set_text` also accepts `clear`, the backspace count. There is no `wait` command at
> the wire level at all; `hb_wait` is a sleep in the MCP server.

1. **Login** (`--start-screen login`): the account field is prefilled with a remembered username, so
   use `hb_set_text` to replace it. Click account field (320,234) -> `hb_set_text "<acct>"`; click
   password (320,276) -> `hb_set_text "<pass>"`; `hb_key enter` (submits). Wait ~3 s; `hb_get_state`
   should read `character_select_screen`. A bad credential shows "account name or password is
   incorrect" - a real server round-trip.
2. **(If no account)** create one via `--start-screen account`: fields at x-centre 460, y 156/204/252/290
   (account / password / confirm / email); password must equal confirm; **Create** at (374,382). Then
   log in with those creds.
3. **Character create**: on char-select click **New Character** (196,447) -> `character_create_screen`.
   Click the name field (245,117), `hb_text "<name>"` (3-10 letters/numbers). You MUST spend all stat
   points - click an **archetype preset** (bottom band) to auto-fill them. The pixel positions drift
   (2026-09-29: `char_create.preset4` was at (168,430), not the old ~(85,417)), so find the preset by
   its `hb_widgets` id and `hb_click_widget` it - the wrong preset yields a silently wrong-statted
   character (the
   hint turns green "Everything is set"). Click **Create** (434,438). A "character created" dialog
   appears - `hb_click_widget overlay.ok` to return to char-select (HB-0316 gave every overlay a button).
4. **Enter world**: click the character slot (slot 0 = 136,142) then **Start** (72,447). Wait ~5 s for
   the login->world handoff + map load; `hb_get_state` -> `in_game_screen`. Back to char-select from the
   world: `hb_click_widget hud.settings`, then `settings.switch_character` (Escape does nothing in-world).
   On char-select, **Log Out (`char_select.log_out`) and Escape go to the MAIN MENU, not the login screen**
   (`character_select_screen.cpp`, `button_back`; HB-0182), so a re-login starts from `main_menu`.
5. **Move**: to reach a tile, `hb_walk_to {x, y, wait:true}` (any tile on the map, no pixel; ARRIVED / STOPPED /
   TIMED OUT, sect. 3c). To test what a real click does, left-click ground with `space:"window"`. Read position
   from the HUD ("Traveler Zone (x,y)") or `hb_probe` `player_tile`. The camera scrolls; the player stays centred.
6. **Combat**: press **Tab** to enter combat stance (the HUD stance button turns RED). `hb_entities {kinds:
   ["creature"]}` lists what is near with its `object_id`; `hb_click_entity {object_id}` clicks a point on it that
   the client says reaches it - the player auto-paths into reach and swings, and green damage numbers pop over the
   target. (Probing a pixel, `creature_id` + `attackable:true`, still works for a hand-aimed click.)

## Gotchas

*Moved here from sect. 7 (HB-0703): the stance and login-field gotchas.*

- **Peace vs combat stance.** Peace stance plays a BOW motion and deals ZERO damage; only combat stance
  lands hits. Toggle with **Tab** (or the HUD stance button). Confirm via `hb_probe` `combat_stance`.
- **Prefilled login field** -> `hb_set_text` (not `hb_text`, which appends and a full field ignores).
