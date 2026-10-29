# hba-workbench-mcp sect. 1 - connect

*Part of [`hba-workbench-mcp.md`](../hba-workbench-mcp.md) (the index). Read when the `hba-workbench` tools are absent or not responding, or before launching the app.*

The app hosts a **local-only MCP server** (loopback `127.0.0.1`, bearer-token gated - nothing leaves
the machine). The app must be **running** with integration **enabled**. The server binds `127.0.0.1` and
requires the bearer token on every request, so nothing is sent off-machine.

**Enable it** - in the app: `Tools > Claude Code Integration > Observe` (read-only) or `Full`
(read/write). The same menu has **Copy connect command**, **Copy .mcp.json config**, **Copy server
URL**, and **Copy bearer token**.

**Register with the agent** (once) - either:

```bash
claude mcp add --transport http hba-workbench http://127.0.0.1:4000/mcp \
  --header "Authorization: Bearer <TOKEN>"
```

or add to the project's `.mcp.json`:

```json
{
  "mcpServers": {
    "hba-workbench": {
      "type": "http",
      "url": "http://127.0.0.1:4000/mcp",
      "headers": { "Authorization": "Bearer <TOKEN>" }
    }
  }
}
```

The port is configurable and **this install uses 4000**, not the app's `8787` default. Leave it there:
`.mcp.json` registers the server at `http://127.0.0.1:4000/mcp`, so moving the app's port without
moving that URL leaves the tools quietly absent. Note the failure mode if the port is ever taken -
whoever binds it first wins, the Workbench then silently binds nothing at all, and its MCP server is
simply missing with no error to explain it. The token is per-install, stored next to the exe. Once
registered, the agent auto-connects whenever the app is up.

**Launch from the agent** - start the app with the server already on (and optionally open a file):

```bash
helbreath_archive_workbench.exe --mcp "path\to\file.hba"
```

The app is **single-instance**: if one is already running, a second launch **forwards the file to it**
and **prints the running instance's MCP URL + token** to stdout, so you can connect to the existing
window instead of spawning a duplicate.

When the MCP tools are not connected, agents call the same tools as plain JSON-RPC over HTTP to that URL with the
bearer token (from the Workbench's `settings.json`). Only the endpoint and token are documented, here and upstream;
there is no further recipe.

**This install (Helbreath).** Already registered in Helbreath's repo-root `.mcp.json` as `hba-workbench`
(alongside the client bridge `helbreath-client`) with the real token, so nothing more to configure. On
this machine:
- Exe (its OWN repo, not Helbreath):
  `C:\Users\ShadowEvil\source\Helbreath-SDL\hba-workshop\src\Hba.Workbench\bin\publish\helbreath_archive_workbench.exe`
- Endpoint `http://127.0.0.1:4000/mcp`; port + token live in `bin/publish/settings.json`
  (`IntegrationPort` / `IntegrationToken`) and are re-printed on every `--mcp` launch.
- **The server only listens while the app is running, launched PROPERLY.** If `settings.json` persists
  `IntegrationMode: Off`, a `--mcp` launch (which forces integration on for that run) is required each
  time - unless you flip the mode to `Full` in the app's menu, which saves it (this install's
  `settings.json` reads `Full`, 2026-10-06). Close the app -> server
  gone -> the `hba-workbench` tools stop responding.
- Bring it up + capture the token non-interactively: launch once to open the window, then a 2nd `--mcp`
  launch with stdout redirected prints the `URL` + `Token` (single-instance forwarding).
- **If the Workbench is closed, launch it again** (user rule, 2026-09-03: "If the workbench is closed
  the rule is to open it again."). A connection refused on port 4000 means relaunch, not improvise:
  run the `--mcp` command above in the background (single-instance, so a second launch just forwards
  the file to the running window), then, if the tools were not loaded at session start, call it as
  JSON-RPC over HTTP with the endpoint and bearer token above. Do not answer an archive question from `working/reference/analysis/map_data/*.json`
  or by grepping `.hba` bytes - those are pipeline data that can drift from the archive, so the answer is
  weaker evidence than the app's, and it hides which artefact the answer came from.

**Loading into the agent.** Like all project `.mcp.json` servers, the `hba-workbench` (and
`helbreath-client`) tools load into the Claude Code toolset only at SESSION START - restart Claude Code
after registering, with the app(s) running. They do NOT appear in the desktop app's "Connectors"
settings pane (that pane is for remote/OAuth connectors); project MCP servers surface as tools instead.
