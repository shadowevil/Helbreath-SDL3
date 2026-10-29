# 0017 - a single ground click sometimes walks the character across the map unattended

> **Status (2026-10-29, HB-0773 sweep): UNKNOWN - never reproduced on demand. HB-0362 (done: a click while the big map was open left the left button held, and the player auto-walked ~100 tiles) is the likely cause of the same symptom.**

Observed 2026-09-06 by the client agent building the cast-cancel wire, twice in one session, while
driving a real client against the live world server. **Not reproduced on demand**, so this is a
report of a measurement rather than a diagnosis - it is written down because an unwritten finding on
this project is a lost one.

## what was seen

- Twice, a **single ground click** walked the character roughly **45 tiles** with no further input.
- Once the character **auto-ran in a straight line with no input at all**. The journal recorded
  `player_moved {predicted: true, running: true}`.

A deliberate single-click test afterwards did **not** reproduce any of it.

## what it is probably NOT

The agent that saw it was editing cast state and the top of `issue_move_to`, and neither plausibly
produces a 45-tile walk: the cast changes clear state and fall through, they do not synthesise a
destination. Treat the coincidence as a coincidence until something links them.

## where to look first

`predicted: true, running: true` says the CLIENT drove it, not the server - so this is a client-side
latch that was never released, not a server path command. Two candidates, neither confirmed:

- The **hold-to-attack / chase** latch: a follow that keeps re-issuing a step toward a target that is
  moving or gone, with nothing clearing it when the button is released.
- The **run latch** (`in_game_screen.h:606` mentions a run latch alongside the free-cam and the zoom).
  A latched run with a stale destination would look exactly like this.

## how to attack it

The agent bridge journals `player_moved` with the prediction flag, so the useful capture is a drain
around the moment it starts: whether ONE `player_moved` carries a far destination, or many carry one
step each. Those two answers point at different bugs - a bad destination versus a latch that never
clears - and the distinction is cheap to get.

## what is NOT known

- Whether it needs a specific starting condition (an armed cast, a held modifier, a click on an
  entity rather than the ground).
- Whether the server accepts the whole walk or reconciles it, which would say whether the client's
  prediction is being confirmed or fought.
- Whether it predates the cast work at all. Nobody has looked on an older build.
