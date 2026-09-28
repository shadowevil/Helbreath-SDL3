# agent test harness

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Claude drives the running CLIENT for testing EXCLUSIVELY through the MCP "agent bridge" (user rule,
2026-07-10). It replaced the earlier batch/injection paths, which are gone and are NOT to be
reintroduced: any new client testing capability hangs off the bridge. The bridge is the single client
testing surface, so tests run against a real window the way a person would. As built:
- **Invisible to release builds**: the bridge is wrapped in `DEF_CLAUDE_TESTING`
  (`shared/util/claude_testing.h`, auto-derived from `_DEBUG`). Debug builds carry it; Release builds
  compile none of it. No separate build configuration - the binding rule in `coding_standards.md` / `CLAUDE.md`.
- **The agent bridge** (`src/client/agent_bridge.*`): a localhost TCP command channel (newline-delimited
  JSON) pumped once per frame from the app loop (after render, before present), letting an out-of-process
  MCP server (`src/tools/agent_mcp/`, stdlib Python, registered in the repo-root `.mcp.json`) drive and
  inspect ONE running client - screenshot, inject input, read live state - without relaunching. On by
  default in a debug run; disable with `--no-agent-bridge`, move it with `--agent-bridge-port N` (default
  8791). Injected input uses the same `hb::client::event` vocabulary as real input, so it is
  indistinguishable. `--start-screen <name>` still boots straight to a screen (login/menu/charselect/...)
  so the bridge can drive from there.
- **Capabilities**: framebuffer screenshots to PNG (`hb_screenshot`, auto-saved under `build/screenshots`);
  live input injection (mouse move/click/wheel, keys, type/replace text) in either logical OR output-pixel
  (screenshot) coordinates - the latter mapped by `output_to_logical`, correct under high-DPI where output
  pixels != window points; live screen/state queries (`hb_get_state`) plus a coordinate probe (`hb_probe`:
  resolve a point to its logical coord, world tile, any creature/HUD it hits, and the output-vs-window
  sizes). The bridge drives the full game loop end to end - login, account / character creation, entering
  the world, movement, and combat. Full guide: `.claude/docs/agent_bridge_playbook.md`.
- The **server** keeps its own in-process test entry points (`--run-seconds`, `--self-test` in
  `server/app.cpp`) - a separate domain from the client bridge, deliberately left as it is; the
  DB-warmup `--self-test` is a documented workflow (see the verify scripts under
  `src/tools/scripts/`), and richer test commands (spawn / teleport / give-item) would extend the
  same flag/self-test mechanism.
