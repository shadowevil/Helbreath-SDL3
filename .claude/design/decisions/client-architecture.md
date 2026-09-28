# client architecture (settled 2026-06-10)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Three layers, composed in a minimal entry point:

- **application** (`src/client/application.*`) â€” composition root and sole owner of the
  main loop: window, renderer, event routing, the fixed-timestep accumulator (sim steps at a
  fixed rate, render once per frame with interpolation alpha, catch-up capped to avoid the
  spiral of death). The agent-harness command pump now lives here (the `agent_bridge` poll, once
  per frame after render); the per-frame network pump is intended to as well, but today the network
  connection is still pumped from the in-world screen (to be lifted into the loop).
- **window** (`window.*`, `events.h`) â€” deliberately thin RAII wrapper over SDL3 (SDL *is*
  the platform abstraction; we do not abstract it twice). Translates SDL events into
  `hb::client::event` â€” nothing above this layer ever includes an SDL header. This
  translation seam is where the agent harness injects input and where logical-presentation
  coordinate mapping will land.
- **game** (`game.h` interface; `helbreath_game.*`) â€” the Helbreath class behind a base
  interface (`handle_event` / `update(fixed_dt)` / `render(renderer&, alpha)`); will host
  the screen state machine replacing the original's `DEF_GAMEMODE_*` dispatch. Injected into
  application by reference (composition over inheritance).
- **renderer** (`renderer.h` interface; `sdl_renderer.*`) â€” its own component, not part of
  window. The draw vocabulary grows from the rendering analysis (each original draw op gets
  an interface method); game code never touches SDL.

**Screen fade rule (user, 2026-06-10)**: every screen transition fades quickly in and out
(standard: 0.25s black-overlay fade) unless a screen specifies its own timing â€” the splash
screen (fade in 0.45s, hold 0.7s, fade out 1.1s) is the first specified exception.

**main.cpp rule (user, firm)**: main.cpp is the entry point and nothing more â€” always one of
the smallest files (parse config, compose game + application, run, catch fatal). Entry-point
runtime extras may live there when genuinely required; all logic belongs in the layers.
