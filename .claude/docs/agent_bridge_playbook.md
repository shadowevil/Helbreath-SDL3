# Driving the game client via the MCP bridge (agent playbook)

*SPLIT 2026-10-20 (HB-0701): this file is the INDEX; the playbook lives in `.claude/docs/agent_bridge_playbook/`, one sidecar per section, each carrying its own gotchas. Judgment (documentation_standards.md sect. 1): it was read start-to-finish before a session, but nearly every task needs ONE area (launching, the journal, casting, a fixture), and the sections stand alone, so an agent now reads this index plus the area it needs instead of 89 KB. **Section numbers are unchanged** - "playbook sect. N" still resolves, to the sidecar named below. Sections 4 and 7 are the ones that cost time when skipped; section 1 is the shared context and stays here in full.*

How to drive and inspect the **running** client for testing - screenshots, synthetic input, live
state - without relaunching it per check. This captures the hard-won specifics (coordinate model,
combat quirks, screen layouts, test fixtures) so you do not rediscover them.

- **Tool reference** (schemas, install): `src/tools/agent_mcp/README.md`. Read when you need a tool's exact arguments or the MCP install steps.
- **Architecture / why**: `.claude/design/decisions/agent-test-harness.md`. Read before changing the bridge or adding testing capability.
- This file is the **operational playbook**: launch -> log in -> create a character -> play.

## Binding rules (stated here in full; the sidecars carry the detail)

- **Run `client_d.exe` from `bin/client` in a real window**, never `SDL_VIDEODRIVER=offscreen` (sect. 2).
- **Mute every client you launch** with `hb_set_audio` right after it connects (user rule, 2026-10-11; sect. 3).
- **Go god mode the moment the character is in the world** (`hb_set_god`, or `/god`), unless the test is about taking
  hits or combat (user rule, 2026-10-24: "when bots log in they should be using the /god command anyway immediately
  unless they are testing being hit or something to do with combat").
- **Never drive real input.** No real mouse or keys; all input is injected through the bridge (user rule,
  2026-09-16; sect. 3).
- **Stop only the PIDs you launched.** Record them; a `client_d.exe` or `client.exe` you did not start may be the
  user testing (sect. 2a).
- **One bridge connection per client.** The MCP holds it; `hb_clients forget` before driving the same client
  from the `hb_flow.py` CLI or a direct script (sects. 2b, 8).
- **Drive through the tracked flows** (`hb_flow`, `src/tools/agent_mcp/hb_driver`), never a scratch driver
  script (sect. 2b).
- **Never share a screenshot between clients**; each client captures its own (sect. 8).
- **`build/screenshots/` stays under 20 MB** - prune before you finish (CLAUDE.md).

## Contents

- **1 how it fits together** - this file, sect. 1 below, in full: the agent -> MCP -> client topology, the client as listener, ports and the debug-only build. Read when a connection fails, when a port or `--no-agent-bridge` question comes up, or before your first session.
- **2 launch a client** - build Debug, run `client_d.exe` from `bin/client` in a real window (never `SDL_VIDEODRIVER=offscreen`), the closed `--start-screen` set, the loading screen is reachable, a minimized client returns stale frames, the `build/bin` fallback, dev servers and `.mcp.json` registration. Read before launching a client or when its first screenshots look stale.
  -> [`agent_bridge_playbook/2-launch-a-client.md`](agent_bridge_playbook/2-launch-a-client.md)
- **2a several clients at once** - one port and one MCP connection per client, the `client` handle, `hb_clients`, `hb_parallel`, what "at the same moment" buys. Read before a test needing two or more characters together.
  -> [`agent_bridge_playbook/2a-several-clients.md`](agent_bridge_playbook/2a-several-clients.md)
- **2b reusable flows** - `hb_driver` / `hb_flow` (login, logout, switch, step, click_tile, mute, time_entry), the one-connection rule (CLI vs MCP), the logout-save proof, the pool accounts `pool01`..`pool10`. Read before writing any driver script, logging in or out, or asking the PM for an account.
  -> [`agent_bridge_playbook/2b-reusable-flows.md`](agent_bridge_playbook/2b-reusable-flows.md)
- **3 the tools (36)** - one line each plus the options that bite (`hb_screenshot` region / scale / burst, `hb_get_state`, `hb_wait` / `hb_wait_for`, `hb_batch`, `hb_probe`, `hb_set_audio`, `hb_inject`, `hb_path_bench`). Read before calling a tool you have not used this session. Its `## Gotchas`: `hb_get_state` keys, held modifiers, drags, screenshot size, double-click, the 180 s batch budget.
  -> [`agent_bridge_playbook/3-the-tools.md`](agent_bridge_playbook/3-the-tools.md)
- **3a dying on purpose** - `hb_kill_player`, why nothing else can kill the player, what it does and does not fake. Read before testing anything gated on death.
  -> [`agent_bridge_playbook/3a-dying-on-purpose.md`](agent_bridge_playbook/3a-dying-on-purpose.md)
- **3b the journal** - `hb_journal_drain`, `hb_subscribe`, `hb_stream`, `hb_journal_config`: cursors, filters, timing, `object_id` and trail rules. Read before reading, waiting on or timing events. Its `## Gotchas`: a wait placed after its trigger.
  -> [`agent_bridge_playbook/3b-the-journal.md`](agent_bridge_playbook/3b-the-journal.md)
- **3c finding and reaching things** - `hb_entities`, `hb_click_entity` (`consumed_by`), `hb_walk_to`, `hb_tile_to_screen`, `hb_set_time_of_day`, `hb_set_god`, `hb_cast_at`. Read before locating a creature or tile, walking, attacking or casting. Its `## Gotchas`: attack modes, the two-click cast, no fizzles, `cast_click_ignored`, silent world clicks, dialog-eaten aims, facing, pickup.
  -> [`agent_bridge_playbook/3c-finding-and-reaching-things.md`](agent_bridge_playbook/3c-finding-and-reaching-things.md)
- **4 coordinates (READ THIS)** - window / output pixels vs logical UI vs world tile, `space:"window"`, `ui_width`, the camera-locked probe, the frame-time report. The single most expensive mistake here. Read before your first mouse call and whenever a click misses. Its `## Gotchas`: camera-locked pixels, HUD clicks swallowing world clicks.
  -> [`agent_bridge_playbook/4-coordinates.md`](agent_bridge_playbook/4-coordinates.md)
- **5 end to end** - the verified log in -> world -> combat sequence, account creation, and the wire-argument-name table (`value`, `name`, `path`). Read before logging in by hand or driving a first fight. Its `## Gotchas`: peace vs combat stance, the prefilled login field.
  -> [`agent_bridge_playbook/5-end-to-end.md`](agent_bridge_playbook/5-end-to-end.md)
- **6 widgets by name** - `hb_widgets` / `hb_click_widget`, widget ids, and the old logical 640x480 coordinates as a fallback. Read before clicking any menu or dialog control. Its `## Gotchas`: stale widget bounds.
  -> [`agent_bridge_playbook/6-widgets-by-name.md`](agent_bridge_playbook/6-widgets-by-name.md)
- **7 gotchas (a map)** - the expensive discoveries now live at the end of the sidecar for their area, under `## Gotchas`: stance and login field (5), camera lock and HUD clicks (4), state keys, held modifiers, drags, screenshot size, double-click, batch budget (3), wait ordering (3b), attack modes, the two-click cast, silent world clicks, facing, pickup (3c), stale widget bounds (6), maps, hashed passwords, dummy placement (8). Sect. 7 holds the topic -> sidecar table for old citations. Read it when resolving an old "playbook sect. 7" citation, read the `## Gotchas` of the area you are driving, and read before calling a feature broken.
  -> [`agent_bridge_playbook/7-gotchas.md`](agent_bridge_playbook/7-gotchas.md)
- **8 test fixtures + direct-wire check** - the PM's account pool, the bot chat commands for items / spells / level / stats, the faction fixture, shops, faction tests, the training dummy, `hb_text` first-character trap, slot order, multi-instance screenshots, server DBs, and the raw-socket Python snippet (reply nests fields under `result`). Read before using an account or fixture, or when the MCP tools are absent. Its `## Gotchas`: town vs monster maps, hashed passwords, the ranged dummy spawn.
  -> [`agent_bridge_playbook/8-test-fixtures-and-direct-wire.md`](agent_bridge_playbook/8-test-fixtures-and-direct-wire.md)

## 1. How it fits together

```
agent (MCP host)  <-- stdio JSON-RPC -->  agent_mcp.py  <-- localhost TCP 8791 -->  debug client "c1"
                                          (src/tools/agent_mcp)   |                 (src/client/agent_bridge.*)
                                                                  +-- TCP 8792 -->  debug client "c2"
                                                                  +-- TCP 8793 -->  debug client "c3"  ...
```

**The client is the LISTENER; the MCP server dials out.** Each client owns one port and accepts one
bridge connection at a time, so N clients is N ports and N connections from the one MCP server - see
section 2a. A single-client session never has to think about any of this.

- The client half (`src/client/agent_bridge.*`) is compiled ONLY in debug builds (`DEF_CLAUDE_TESTING`)
  and is **on by default** in a live debug run. Disable `--no-agent-bridge`; move port
  `--agent-bridge-port N` (default 8791, env `HB_AGENT_PORT` for the server side).
- Pumped once per frame after render / before present, so a screenshot grabs the just-drawn frame and
  injected input flows through the exact same path as real input (`src/client/events.h`).
