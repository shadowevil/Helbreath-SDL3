# GM tools: self-contained, never built on player content (2026-10-19)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

## GM commands are self-contained

- **SETTLED 2026-10-19, user rule.**
  - "If we were to remove the teleport spell, would it break the gm teleport? If yes, then we need to author it
    so it does not."
  - "It would be duplicated work - but a GM command should be reliable outside of player driven functionality."
  - "A comment and a decision entry regarding that so future audits don't trip up on the duplication."
- **The rule:** a GM command does its work through its own path and its own art. It never depends on a spell,
  item or other player-content row, or on the player pipelines built around them (the cast pipeline, item use).
  Retiring or retuning player content must never break a GM tool.
- **The duplication is deliberate.** Where a GM tool repeats what a player feature does (the same warp, the
  same-looking art), that is required, not an oversight. An audit or refactor must not merge the two back into
  one path. The code carries a one-line comment pointing here.
- **What may be shared:** small helpers that read no content data, such as map passability, tile occupancy and
  map geometry. Sharing one of those does not tie the GM tool to player content.
- **Every GM command:** state this rule in its brief, and check it in review.

## GM click-teleport (HB-0678)

- `/teleport [on|off]` (chat command 10, role 50) sets a per-session toggle. It is never saved and is off at
  every login.
- While the toggle is on, a middle click on a tile sends `gm_teleport_request`. The server checks the GM role and
  the toggle on every request, and silently drops a refused request.
- **The move:** same map only, no range limit, no mana, no wind-up and no Magic gain. The destination must pass the
  same tile rule as the Teleport spell (not the GM's own tile, passable, unoccupied). That rule is the shared,
  content-free tile helper.
- The server warps the GM directly (`perform_warp`, exact landing) and never casts spell 65.
- **The look:** `gm_teleport_visual` names no effect. The client plays its own `gm_teleport` effects record,
  authored as a copy of the art the Teleport spell plays, so removing spell 65 (or the Recall art it borrows)
  leaves the GM teleport's art in place.
- **Rejected:** casting a range-unlimited copy of the Teleport spell with a no-mastery flag. That was the first
  build, and it broke as soon as the spell row was absent.
