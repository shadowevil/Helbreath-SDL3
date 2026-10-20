# verification probes: handoff_probe and load_probe (2026-09-29)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_KEPT WHOLE: two small tools' design rationale, read together when touching either; too short to split._

Design rationale cut from the `src/tools/{handoff_probe,load_probe}/main.cpp` comments during the 2026-09-29
standards pass. `map_timing` and the measurement method live in `.claude/docs/performance_measurement.md` (`performance_measurement/map-timing-instrument.md`); the
load_probe walk history and worker-thread reasoning are in `performance_measurement/server-latency-load-probe.md`. Both probes are headless protocol clients,
their whole body gated behind `DEF_CLAUDE_TESTING` (no test capability in release builds).

## handoff_probe

Drives the enter-game handshake against running login + world servers: connect to the login server; ensure an
account and a character exist; send `enter_game`; on success connect to the world server and claim the ticket
(`world_enter`). Exit code 0 means the whole handshake succeeded. Defaults target a local dev setup.

- **The login port is an argument (argv[5]), never a constant.** Why, and the 2026-09-09 incident where the probe
  walked into the live world: `.claude/design/bugs/0011`.
- **argv[5] was appended, not inserted**, so every existing call site keeps working unchanged, and it still
  DEFAULTS to the shared constant - a caller that does not care behaves exactly as before, while a test harness
  can aim at its own isolated stack. (`load_probe` differs: its `--login-port` has no default at all.)

## load_probe internals

- **Shared state ordering.** Everything the main thread shares with the workers: every field a worker reads after
  a stage change is written BEFORE `stage` is stored, and a worker only reads it after loading the new stage - so
  no worker ever sees one half-written. The grid itself is lock-free and shared from the spread on.
- **Drain while ramping.** A worker keeps its already-entered bots drained while it logs in more, so a long ramp
  cannot fill a receive window and back the server's sends up behind it. Nothing is measured or tracked there -
  no bot has a step in flight yet.
- **Phase offsets use each bot's GLOBAL index**, so the whole population spreads its probes and steps evenly
  across one interval instead of every worker bunching. A step still in flight is left alone when a phase is
  readied - its reply still has to square the grid.
