# 0007 - other PLAYERS are invisible to the cursor: no nameplate, no target, no attack

> **Status (2026-10-29, HB-0773 sweep): FIXED (code evidence) - remote players are picked: `pick.is_player` in `in_game_screen_interaction.cpp`, `world_entity_is_player`. Not re-run live.**

Logged 2026-09-04 by the `client` agent while investigating a say-bubble report, then widened
2026-09-04 after the user asked whether player-to-player interaction had been filed. It had not - only
its narrowest symptom had. Confirmed live with a positive control.

## What happens

`in_game_screen::creature_at_cursor` (`src/client/in_game_screen.cpp:3912`) opens with:

```cpp
if (!remote.is_creature || remote.dead) continue;
```

Every player entity is skipped before the hit-test runs. That one line is the ONLY cursor pick in the
in-game screen, and **six** call sites depend on it, so nothing the mouse does can ever resolve to
another player:

| line | what it drives | consequence for players |
|---|---|---|
| 3718 | the hover nameplate | never appears over a player |
| 4364 | `enemy` / `on_enemy` each frame | a player is never a target, so the attack cursor and the engage state never arm |
| 6141 | left-click: engage, hold-to-attack repeat | a click on a player falls through to a WALK toward them |
| 6203 | right-click: stationary attack | same - never engages |
| 9120 | the agent bridge's `hb_probe` | reports no `creature_id` on a player, so the harness cannot aim at one either |

So **player-to-player interaction is not built**: you cannot hover another player to read their name
and side, you cannot target one, and you cannot attack one with either button. PvP is unreachable by
mouse, whatever the server would permit.

The supporting pieces all exist and are wired - `pvp_stance` (civilian / combatant),
`compute_relationship`, `attackable_target`, and a fully written `subject_is_player` nameplate branch
at `:3734` drawing a player's name, side and criminal-red. All of it is dead code behind that filter.

## What should happen

A player under the cursor resolves like any other entity. The nameplate branch already knows what to
draw; `attackable_target` already knows whether a swing is allowed. The filter is the only thing in
the way.

## How it was reproduced

Created a throwaway character that spawned three tiles from the test character on the same map, walked
adjacent, and probed directly on the visible sprite at four window points (950,500 / 950,470 /
945,480 / 955,520): **no `creature_id` and no `attackable` field, four times**, and no nameplate drawn.

Positive control in the same session: `hb_probe` on the practice `dummy` at (1290,640) returned
`"creature_id": 536876027, "attackable": true` immediately - so the probe and hover pipeline work, and
the fault is players specifically.

## Why it matters beyond itself

`.claude/design/plans/completed/chat_system.md` deliberately draws NO name and NO faction above a say bubble - the
user's explicit instruction - and justifies it with "the name above a character is the existing hover
nameplate ... A reader who wants to know who spoke hovers them." **That fallback does not exist.** A
say bubble in a crowd is currently unattributable by any means: no name in the bubble by design, no
name on hover because of this, and no chat history dialog yet. The chat design is right; the thing it
leans on is missing.

## What is NOT known

- Whether the filter is deliberate. Admitting players changes TARGETING as well as the nameplate, and
  those are different questions - a fix probably needs to separate "what is under the cursor for a
  nameplate" from "what is under the cursor to attack", rather than relaxing one condition and
  getting PvP by accident.
- Whether `remote.dead` should also relax. A corpse is deliberately untargetable, but reading a dead
  player's name is a different question from swinging at them.
- What the 1999 client did. Not checked against `working/reference/original/`.
- Whether the server would permit a PvP swing today if the client ever sent one. The client-side gate
  is the only one that has been read.
