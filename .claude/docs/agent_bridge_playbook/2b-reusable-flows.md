# agent bridge playbook sect. 2b - reusable flows (`hb_driver`, `hb_flow.py`)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before writing any driver script, logging in, logging out, walking by click, muting, or asking the PM for a pool account. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

Do not write a scratch driver. Import `src/tools/agent_mcp/hb_driver` or run the CLI `python
src/tools/agent_mcp/hb_flow.py <flow> --port N` (`--help` lists the flows; the README section "Reusable
flows" lists the API). With the MCP host, the `hb_flow` tool runs the same flows on a registered client.
- **One connection per client** (user decision, 2026-10-05: this stays - `agent_bridge.h` keeps one `m_client`).
  The CLI and the MCP server therefore cannot share a client: once the MCP has registered a port, the CLI
  fails with `bridge did not answer 'ping' within 5s` (HB-0182, HB-0236). **Once a client is registered, use
  the MCP `hb_flow` tool**; use the CLI only for a client the MCP never touched, or `hb_clients forget` it first.
- **MCP `hb_flow` arguments** are top-level (`identity_file`, `x`, `y`, `direction`), never an `args:{}` wrapper;
  a key the flow does not take is REFUSED with the list it does take. Flow
  names take `_` or `-` (`click_tile` / `click-tile`). It is batchable (`step -> journal -> screenshot` is one
  `hb_batch`). Aiming a click starts from the client's `tile_to_screen` (three calls, exact) and falls back to a
  probe-measured calibration - cached per client connection, `recalibrate:true` re-measures it after a camera
  zoom - for an off-screen tile or a client without the command. A CLI path argument (`--backup-dir`, `--pid-file`, `--proof-file`, `--identity`) may be
  relative: it resolves against the repo root. So may the MCP `identity_file` (HB-0625): relative = from the repo
  root, e.g. `hb_flow {flow:"login", identity_file:".claude/scratch/<role>/<task>/pool02.json"}`.
- **`logout` ends on the main menu by default; `to:"login"`** (CLI `--to login`) goes on to the login screen
  (HB-0625).
- `click_tile` / `step` judge a walk by its progress and report `ended` (`arrived` / `stopped` / `timeout`),
  `moves` and `tiles_short`, so a walk that ends one tile short reads as such; they REFUSE a target a window,
  modal or the minimap covers (the probe's `covered_by`, named in the error) or that has no clickable point
  (HUD, under the player's click-on-self box), instead of returning `no_answer`. **`step` is a real click**, and a
  single step is judged by the walk events like any walk (`judged_by: event`, `walk_end`, a stop's `reason`;
  without them the journal and the probe decide, and 2 s with no progress is a stop with reason `no_progress`).
  Only ONE case falls back to the `walk_to` command on its own: the tile directly north, which lies under the
  click-on-self box (a click there is a pickup). The result then says `via: walk_to`, `click_blocked` and
  `click_blocked_reason: self_box` - a fallen-back step is NOT evidence about a click. A tile covered by a window
  or the HUD, off screen or blocked FAILS with its reason, so a click test is never silently turned into a walk.
  `walk_fallback:true` forces the walk for every such failure, `false` never walks. To go to a tile on purpose use
  `hb_walk_to` (sect. 3c), not `click_tile` chains; there is no `walk_to` flow over MCP any more (the CLI keeps
  `hb_flow.py walk-to`).
- **The logout-save proof works over MCP** (HB-0361). `hb_flow {flow:"logout"|"switch", proof_file:".claude/scratch/...", name?, save_timeout?}`
  marks the world log, runs the flow, waits for the character's logout save and writes the proof there; it comes back
  as `logout_proof` / `logout_proof_file`. `name` defaults to the character being played. `proof_file` must be a path
  under `.claude/scratch/` (relative = from the repo root) and is checked BEFORE the logout, so a path outside `.claude/scratch/` is
  refused and costs no logout. Only `logout` and `switch` take it.
- `running.launch_client(port)` launches the debug exe from its existing path with stdout and stderr to
  null (otherwise the Bash tool hangs), mutes through `client.json`, and on any exit stops only that PID and
  restores `client.json` and `remembered_account.txt` byte-identical.
- Identities (account + password) live in a JSON file under `.claude/scratch/` and are never printed.
- Enter-world readiness is `screen_changed {to: in_game_screen}` plus `get_state.object_id`, never
  `window_closed entering` (it fires up to 83 ms before the in-game screen is active). The client also journals
  the `ui.screen` markers `screen_active` (the fade-in ended), `first_frame_presented` (first present after a screen
  change) and `world_ready {map, tile_x, tile_y}` (the end of the first drawn world frame, once per world entry);
  `hb_flow time_entry` reports all three as milestones with their spans and uses `world_ready` as its ready marker.
- **Mute.** `hb_flow mute` / `unmute` on a logged-in client uses the bridge's `set_audio` with no logout (the result
  says `via: set_audio`); on the main menu it clicks the Settings tick (`via: settings`); `leave_session:true`
  forces the Settings route by logging out first. The launch mute proof reads the Settings tick on the main menu; on
  a logged-in start screen (`charselect`, `charcreate`) a config mute is proven from `client.json`'s
  `audio.master_muted` and a bridge mute is made with `set_audio`.
- Traps the flows already handle: Enter on character select enters the world, so never press it to dismiss
  a message (an overlay message is dismissed by clicking `overlay.ok`); editing the login account field
  deletes `bin/client/remembered_account.txt`.

**Test accounts (HB-0205).** Do not make an account per run: ask the PM (SendMessage to `main`: purpose, how
long) for one of the pool's `pool01`..`pool10` (one plain, un-kitted character each, `Pool01`..`Pool10`; equip it with the bot chat commands, `8-test-fixtures-and-direct-wire.md`). The PM
replies with the names; log in with `python src/tools/test_accounts/test_accounts.py password --account
<name> --identity-file <absolute .claude/scratch/... path>` then `hb_flow.py login --identity <that file>` (relative = from the
repo root) or MCP `hb_flow {flow:"login", identity_file:".claude/scratch/..."}`, or from Python
`test_accounts.identity_for("<name>")` - the password is never printed. Log out and tell the PM when done.
The store `.claude/scratch/test_accounts/accounts.json` is gitignored and the PM's alone. PM side, for reference:
`provision --pm` / `checkout --pm --by "<who: why>"` (the character must be logged out) /
`release --pm --account <name>`; `list` shows the leases.
