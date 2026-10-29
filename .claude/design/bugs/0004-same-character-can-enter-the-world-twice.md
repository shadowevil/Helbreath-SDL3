# 0004 - the SAME character can enter the world twice, at once

> **Status (2026-10-29, HB-0773 sweep): FIXED - a character still in the world is refused as `already_in_game` (self-test in `src/server/app.cpp`); the client shows the reason (HB-0329, done).**

Logged 2026-09-04, during the chat system's phase 7 verification. Suspected from source by the `sql`
agent while seeding faction fixtures, then reproduced live by the `test` agent with two clients.
Not being fixed now because it is unrelated to the chat work that found it.

## What happens

Two clients can enter the world as the SAME character simultaneously. Both get a live world object,
both render the same HP/MP/position at entry, and from then on they move independently - two world
objects backed by one `characters` row.

What should happen: a second claim of a character already in the world is rejected, or it evicts the
first session. Which of the two is a design decision nobody has taken; the current behaviour is
neither.

## How it was reproduced

Account `botprobe` / `botpass1`, character `Botfighter` (id 18), two debug clients:

1. Enter the world as `Botfighter` in client A.
2. Enter the world as `Botfighter` in client B.

Both succeed. `bin/server/worldserver.log` shows the reservation granted twice with no kick and no
rejection:

```
18:26:54.107  preload reserved: 'Botfighter' (id 18)   -> object 4
18:36:14.370  preload reserved: 'Botfighter' (id 18)   -> object 6
              client connected (3 session(s))
```

Confirmed as two genuinely independent objects rather than a stale log line: `hb_probe` on both
clients, then a click-move on one, left the other's `player_tile` unchanged at (231,153) while the
moved one went to (228,155).

## Where it lives

`src/server/world_runtime.cpp`, the world-enter / session-claim path. The only guards there are
world capacity (`:320`) and "this character belongs to this account" (`:279-289`). There is no check
by character id, and none by account either.

## Why it matters beyond the obvious

Two sessions share one persistence row, so whichever saves last wins - position, stats and
inventory can all be silently rolled back by the other session's save. That makes it an item-duping
shape as much as a presence bug, though **no dupe was attempted or observed** and that is a guess
about consequences, not a finding.

## What is NOT known

- Whether the login server's ticket path has a guard that simply did not fire here, or has none at
  all. Only the world-enter path was read.
- What the correct resolution is - reject the second claim, or evict the first. The original 1999
  server evicted, but that has not been checked against `working/reference/original/`.
- Whether the same account (rather than the same character) in two clients causes any problem. It
  does not appear to, and the chat test matrix depends on it working, so any fix must keep
  same-account-different-character legal.
