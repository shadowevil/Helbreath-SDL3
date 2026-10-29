# 0006 - the settings dialog and the action bar run off screen at high scale

> **Status (2026-10-29, HB-0773 sweep): UNKNOWN - not re-measured at 150/200% scale. Related and OPEN: HB-0746 (settings dropdown options below the dialog edge cannot be clicked).**

Logged 2026-09-04 by the `test` agent, while verifying the chat system's UI-scale support. Two
separate surfaces with the same shape of fault, filed together because a fix for one is likely the
fix for the other. Neither is chat's doing - chat only made them reachable to look at.

## What happens

**The settings dialog.** At `ui_scale` 150% or 200% the dialog's own tab bar (System / Graphics /
Game / Sound / Debug) is pushed below the bottom of a 1080px window, with no scroll and no clamp.
The Graphics and Game tabs become **unreachable through normal play** - which includes the
`ui_scale` dropdown itself, so a player who sets 200% cannot get back to the setting that would undo
it without editing `bin/client/client.json` by hand and restarting. That is how the tester had to
reach 200%.

**The action bar.** At `action_bar_scale` around 180% on a 1920px window, the HUD's action-cell grid
runs off the right edge and its third icon column (spellbook, settings) becomes unclickable.
Measured: `client.json` read `1.8000000715255737` at the point the column left the screen. Settings
is one of the buttons lost, so this is the same trap - a scale you can set and then cannot undo from
inside the game.

What should happen: both surfaces clamp to the window, or scroll, or refuse a scale that would not
fit. A control that can hide the control that undoes it is the part that matters.

## How to reproduce

1. Settings -> Graphics -> UI scale -> 150% or 200%. Reopen settings; the tab row is gone.
2. Settings -> Graphics -> action bar scale -> ~180% on a 1920-wide window. The right-hand icon
   column is past the window edge.

## Where it lives

- The dialog tab row: `src/client/settings_dialog.cpp` (layout of the tab strip), and whatever
  applies `effective_ui_scale` to the dialog frame.
- The action cells: `src/client/in_game_screen.cpp`, the HUD action-cell layout, which scales about
  the bar's bottom-centre but does not clamp the resulting rect to the window.

## Why it is not the chat work

The chat overlay is unaffected: its own clamps cap the column at 60% of `ui_width()` and its height
at 260 of 480, so it cannot reach the minimap or the action bar at any scale. This bug is about two
older surfaces that have no such clamp.

## What is NOT known

- Whether other dialogs overflow the same way, or only the settings one. Only settings was driven.
- Whether the right fix is a clamp, a scroll region, or a scale ceiling derived from the window size.
  All three are defensible and it is a design decision nobody has taken.
- Whether the two faults share a helper, or are two independent layout paths that both forgot the
  window bound.
