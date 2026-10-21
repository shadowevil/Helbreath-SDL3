# agent bridge playbook sect. 2a - several clients at once

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before you need two or more characters in the world together (sync, observers, contested tiles). Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

For anything that needs two or more characters in the world together - player-state sync, say bubbles
seen by an observer, two players contesting a tile. Verified 2026-09-05 with **eight** real debug
clients driven from one MCP server.

**No client change is needed.** The client already parses `--agent-bridge-port N`
(`application.cpp:93`) and listens on whatever it is given. All the addressing lives in
`agent_mcp.py`.

1. **Launch one client per port**, each from `bin/client`:
   ```powershell
   $root = Resolve-Path '.\bin\client'
   foreach ($port in 8791..8796) {
     Start-Process -FilePath "$root\client_d.exe" `
       -ArgumentList '--start-screen','login','--agent-bridge-port',"$port" `
       -WorkingDirectory $root -PassThru
   }
   ```
   **Record the PIDs.** Stopping only your own is a binding rule - a `client_d.exe` or `client.exe` you did not launch
   may be the user testing.
2. **`hb_clients {action:"discover"}`** - scans 8791-8798, registers whatever answers, and drops
   auto-registered entries that no longer do. It reports each client's port, whether it answers, and
   the **screen it is on**. Since 2026-09-05 `get_state` also reports `character` and `object_id`
   once a client is in the world (both omitted on a menu screen), so a run with several clients can
   attribute each one to the character it is playing without tracking that by hand.
3. **Handles are `c1`..`c8`, fixed by port** (8791 -> `c1`), so `c3` means the same client whether or
   not `c1` is running. `hb_clients {action:'register', client:'corwin', port:8793}` gives one a name
   of your own; a later discovery scan leaves a hand-named handle alone.
4. **Every tool takes an optional `client`.** Omit it and the call goes to the only registered client,
   or to the session default (`hb_clients {action:'default', client:'c2'}`) when there are several.
   **With one client registered, everything behaves exactly as it always has** - same arguments, same
   reply text. Once a second exists, replies gain a `[c2]` tag and screenshots gain a `_c2` filename
   suffix.
5. **Stale handles.** Forgetting or discovering the last client leaves nothing registered. `register` on a port that does not answer names
   who holds it (`netstat` listeners and peers): a stale handle here, or another process already connected,
   since a client takes ONE bridge connection (sect. 2b). **A dead client drops itself** (HB-0625): when a call
   to a client fails, or `hb_clients list` finds it unreachable, and `netstat` shows NOTHING listening on its port
   (the process is gone), the registration is forgotten and the reply says so (`GONE - forgotten`, or "its
   registration was dropped"). A port still listening but not answering (busy, or held by another connection) is
   kept and reported, never dropped. Re-register a client you launch later.

**Discovery attaches to ANY client on 8791-8798 - including the user's.** A Debug client the user is
playing listens on 8791, so `discover` registers it as `c1` and makes it the default; on 2026-09-10 a
sound-verification run connected to the user's running client exactly this way. **Never register, drive
or rediscover a client you did not launch**: start your own on a distinct `--agent-bridge-port`, register
it BY NAME, and pass that `client` on every call. Two clients also share `bin/client/client.log` - starting
a second truncates it under the first - so do not run a test client while the user's is open.

**`hb_batch` across clients is a SEQUENCE, not a simultaneous action.** The batch's own `client` is
the default for its steps and a step may name a different one, but steps still run strictly in order,
one at a time. A batch spanning clients cannot be atomic and does not try to be.

**`hb_parallel` is the same-moment tool.** Give it groups (`[{client, steps}]`, or the shorthand
`clients: [...]` + shared `steps`). It connects and warms every socket first, then releases all
groups from one barrier onto their own threads. What it can and cannot promise, measured 2026-09-05
over 8 clients:
- **Dispatch skew 0.08-0.39 ms** - the spread between the first commands leaving the MCP process.
  Reported per run, so you get a number rather than a promise.
- **First-reply spread ~13 ms** for a plain action - each client only acts when its own next frame
  pumps the bridge, so this is the real per-client jitter, about one frame at 60 fps. It is measured
  dispatch-to-ACK, so a first step that starts a heavy transition inflates it hugely (a screen change
  measured 1060 ms). Put the cheap action first if you want the number to mean jitter.
- **Server-side ordering is NOT controlled.** Nothing here decides which packet the world server
  processes first. `hb_parallel` narrows the window; it does not decide the race. If a test needs a
  guaranteed order, it needs a server-side hook, not this.
- Not atomic: a group that fails stops its own steps while the others carry on, and every group's
  outcome is reported. Two groups may not name the same client.

**Restart the MCP host to get `hb_clients` / `hb_parallel`** - project MCP servers load their tool
list at Claude Code session start.
