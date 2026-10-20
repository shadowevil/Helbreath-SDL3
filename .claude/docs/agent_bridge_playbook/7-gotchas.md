# agent bridge playbook sect. 7 - gotchas (the expensive discoveries): where each one lives

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). SPREAD 2026-10-20 (HB-0703): every gotcha now sits at the end of the sidecar for its area, under a `## Gotchas` heading, so a reader of one area sees all of that area's gotchas. This file is the map for old "sect. 7" citations. Read the area sidecar you are working in; read this map to find a gotcha you remember by topic. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

**No gotcha is cross-cutting enough to stay here**: each one bites in one area, so each moved. Before concluding a
feature is broken, read the `## Gotchas` of the area you were driving (a silent world click, stale widget bounds, a
wait registered after its trigger and a swallowed HUD click are the usual false alarms).

| Gotcha topic | Now in |
|---|---|
| Peace vs combat stance (bow motion, zero damage; Tab toggles) | [`5-end-to-end.md`](5-end-to-end.md) |
| Prefilled login field (`hb_set_text`, not `hb_text`) | [`5-end-to-end.md`](5-end-to-end.md) |
| Camera-locked coordinates | [`4-coordinates.md`](4-coordinates.md) |
| HUD clicks are consumed; probe before world clicks below y=780 | [`4-coordinates.md`](4-coordinates.md) |
| `hb_get_state` keys, `hb_probe` detail fields | [`3-the-tools.md`](3-the-tools.md) |
| Held modifiers go through `hb_modifiers`; release what you latch | [`3-the-tools.md`](3-the-tools.md) |
| Drag = `hb_mouse_down` / `hb_mouse_move` / `hb_mouse_up` in one `hb_batch` | [`3-the-tools.md`](3-the-tools.md) |
| Screenshots are 4-6 MB; the 20 MB cap is hard | [`3-the-tools.md`](3-the-tools.md) |
| Two back-to-back `hb_click` steps = a double-click | [`3-the-tools.md`](3-the-tools.md) |
| `hb_batch` 180 s sequence budget | [`3-the-tools.md`](3-the-tools.md) |
| `hb_wait_for` after its own trigger can miss the event | [`3b-the-journal.md`](3b-the-journal.md) |
| Attack modes `safe_mode` / `force_held` | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| A spell cast is two clicks; a refused aim leaves it armed | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| No spell fizzles yet | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| `cast_click_ignored` three-value `reason` | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| The wind-up need not live inside one `hb_batch` | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| A world click that resolves to nothing is silent (self click box) | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| An aim click on an open dialog leaves no trace | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| Turning in place is a right-button hold | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| Picking up is a click on your own sprite on the item's tile | [`3c-finding-and-reaching-things.md`](3c-finding-and-reaching-things.md) |
| `hb_widgets` stale bounds for a dialog that re-centres | [`6-widgets-by-name.md`](6-widgets-by-name.md) |
| Town vs monster maps | [`8-test-fixtures-and-direct-wire.md`](8-test-fixtures-and-direct-wire.md) |
| Passwords are hashed in `hb_player` | [`8-test-fixtures-and-direct-wire.md`](8-test-fixtures-and-direct-wire.md) |
| The practice dummy is a ranged spawn, not a fixed tile | [`8-test-fixtures-and-direct-wire.md`](8-test-fixtures-and-direct-wire.md) |

Sections 2, 2a, 2b and 3a carry no moved gotchas: none of the 24 belonged to launching, several clients, the reusable
flows or dying on purpose.
