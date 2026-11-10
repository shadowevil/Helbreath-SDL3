# agent bridge playbook sect. 3c - finding and reaching things (`hb_entities`, `hb_click_entity`, `hb_walk_to`, `hb_tile_to_screen`, `hb_set_time_of_day`, `hb_cast_at`)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before locating a creature or tile, walking, attacking, casting, or forcing the sky. Section numbers cited inside are the playbook's (the index maps each to its file).*

Bridge batch 2 (2026-10-05; `hb_cast_at` since HB-0361). They replace guessing a pixel: the client itself says where
a creature is, what a click on it would do and how to walk to a tile. All six need the entered world, are batchable
and take a closed key set (an unknown key is refused, naming the valid ones).

- **Find, then click: `hb_entities {kinds?, radius?, max?, on_screen?, raw?}` -> `hb_click_entity {object_id,
  right?, shift?, ctrl?}`.** `hb_entities` lists what is around NEAREST FIRST (Chebyshev tiles, ties by id): `kinds`
  = `player` / `npc` / `creature` / `item`, `max` defaults to 25 (a `TRUNCATED` flag says when to raise it). One line
  each: `#id kind name (x,y) dN hp a/b [attackable,interactable] -> <click_action> at window (x,y)`, or `NOT CLICKABLE:
  <blocked_by>`. Names are RAW (a creature's template internal name). `blocked_by` is `off_screen`, `no_art`,
  `missed`, `self` (your own sprite is in front), `entity:<id>` (another entity is in front), a window owner or a
  front kind. An item is never clickable by entity (its row carries the tile): `hb_walk_to` onto the tile, then click
  yourself. `hb_click_entity` re-resolves the point, REFUSES a blocked one naming `blocked_by`, and clicks it with
  `space:"window"`; it is two bridge commands, so a fast mover can step off its point in between - re-run it.
  **`click_action` (`attack` / `talk` / `use_object` / `pickup` / `move`) is what the client EXPECTS the click to do,
  replayed from its own click order - not proof it did.** Read the reply's `consumed_by`, then the journal
  (`net.packet` `packet_out`, `attack_event`) for what happened. Use `object_id` to filter that journal (sect. 3b).
- **Go to a tile: `hb_walk_to {x, y, wait?, timeout_ms?}`**, for any tile on the current map - off screen, or the
  one directly north that no click can reach. It gives the same order a ground click does, with no pixel to aim.
  Without `wait` it returns when the walk STARTS (`walking`, `path_len`, `reachable`; `arrived` at once if you are
  there). With `wait:true` it blocks (`timeout_ms` default 15000, max 60000) until the client journals
  `walk_arrived` or `walk_stopped` FOR THIS GOAL and reports **ARRIVED**, **STOPPED (reason ...)** or **TIMED OUT**
  as RESULTS, not errors - a stop is a finding (`reason` is in 3b). It is REFUSED, as an error naming the reason,
  when the player is dead, teleporting, in a shop or conversation, casting, the tile is outside the map, no step
  leads nearer, or **the only way through is a teleport** (stepping on one always warps, so a route crosses none
  but the goal's own cluster; a teleport goal itself is allowed and counts as reached on any tile of its cluster).
  A tile the walk cannot reach reports `reachable:false` and walks as near as it can. `hb_walk_to` is NOT a click:
  to test what a real click does, use `hb_click` / `hb_flow click_tile` / `step`.
- **`hb_flow step` is a real click.** It falls back to `walk_to` only for the click-on-self box (the tile north of
  you; the result carries `via: walk_to`, `click_blocked`, `click_blocked_reason: self_box`); any other failure
  keeps its reason. `walk_fallback:true` forces the walk, `false` never walks (sect. 2b). The `walk_to` FLOW is
  retired in favour of `hb_walk_to`.
- **`hb_tile_to_screen {x, y, raw?}`** is the exact inverse of `hb_probe`: the tile's window and logical pixel,
  `in_bounds`, `on_screen`, and - when on screen - `resolves_to` (the tile a click there reaches, `round_trip` true
  when it is this one), the `front` surface, `on_self` (the player's sprite or click box is there: a click picks up,
  never moves) and any `entity_id` there. Use it to aim a `hb_click` or to see what covers a tile; it replaces
  measuring a tile pitch.
- **`hb_set_time_of_day {t01 | "off"}`** freezes the CLIENT's sky clock for light and night checks: `t01` in [0, 1]
  (0 and 1 are midnight, 0.5 noon), `"off"` returns to the server's clock (the next `world_clock` push snaps to it).
  Client-only: no packet, the server's clock is untouched, and the server's pushes are ignored while it is set. The
  reply gives the override, the `sky_time01` now drawn and the map's `map_light`; **it only shows on a
  `map_light: "cycle"` map** (`indoor` and `dungeon` maps hold their own light). `hb_get_state` reports
  `sky_time_override` (null while following the server). Put it back with `"off"` when you are done.
- **`hb_entities` kinds `object` and `fish` (HB-0718).** Ask for them by name (`kinds:["object"]`, with a `radius`):
  `object` rows are map objects (trees, rocks, gameobjects) with `gameobject_id` (the type), `display_id`, `tile`,
  `depleted`, `felled`, `usable` and the art-centre `point` (not a proven click); `fish` rows are the cosmetic ambient fish
  in view with `fish_index` (its own id space, no `object_id`), `size` (0-4), `glow` and a world `point`, so a look check can crop at one. Neither is in the default list.
  Player and creature rows carry `facing` (0-7). **A creature's HP is NOT shown: the server never streams it** (only a
  player's `entity_hp` arrives), so `hp` / `max_hp` appear for players only; creature HP needs a server change.
- **`hb_set_god {on}`** turns bot god mode on or off for the attached agent (Debug only; HB-0724): the client sends it
  to the server inside `agent_flags` (bit 1, refused without the bot bit). It works on any screen: before the world is
  entered it stores the wish and replies `sent: false`, and the flags go out on entry. The wish is kept by the game, so
  it survives a logout to character select and re-entry, and is cleared when the agent detaches. The reply gives `god`,
  `flags_wanted` and `sent`; `hb_get_state` reports `agent_god` (in the world).
- **`hb_set_staff_tags {visible}`** hides (`false`) or shows the orange GM / bot tag over characters and in chat
  (Debug only, client-local, needs the entered world; HB-0871). Hide it before a screenshot and set it back to `true`
  when done. Chat lines that arrive while hidden keep no tag after it is shown again.
- **Cast at an entity: `hb_cast_at {object_id, spell?, timeout_ms?}`** (HB-0361; replaces aiming a spell at a tile,
  where 3 of 22 casts landed). It does the two clicks of a cast (Gotchas below) with no pixel: arms `spell` through the
  spell book (opens it, finds the circle page, clicks the row, closes it again so it does not cover the aim), resolves
  the entity's CURRENT point through `entities`, clicks it and waits for the cast (`timeout_ms` default 6000, max
  60000). `spell` is the internal name (`heal`), `spell_heal` or the label. **Pass `spell` only when none is armed**:
  a second click on an armed row may disarm it; omit it to use the armed one (`hb_get_state` `armed_spell`). The reply
  gives whether the arm was confirmed (`spell_cast_begin`, `cast_ms`), `consumed_by` and the cast's events
  (`spell_release_sent`, `spell_cast_resolved`, `spell_hit` = LANDED, `spell_cast_cancelled`, `cast_click_ignored`, the
  server's notice). A refusal or timeout is a result, and a blocked target is refused BEFORE arming. A refused aim
  (out of range, no valid target) leaves the spell armed. **A LANDED cast has not been shown live**: it was last tried with
  only non-attack spells (HB-0356; a heal on an NPC comes back `spell_cast_cancelled`), so `spell_hit` is covered
  only by the fake-bridge smoke test. Ran live: the arm, the aim and the cancelled outcome. Teach an attack spell
  with `/learnspell` (`8-test-fixtures-and-direct-wire.md`) and measure; call a LANDED cast `unverified` until then.

## Gotchas

*Moved here from sect. 7 (HB-0703): the attack, cast, click-result, facing and pickup gotchas.*

- **Attack modes in the probe and journal are `safe_mode` and `force_held`** (HB-0378, 2026-10-06). They replace
  `safe_attack`, `safe_attack_spell`, `safe_attack_toggle` and `ctrl_down`.
  - `safe_mode` is the Ctrl+A latch, raw.
  - `force_held` is Ctrl held at that moment.
  - The same two bits travel on the wire as `attack_modes` (bit0 safe, bit1 force) on `attack_request` and
    `spell_release_request`, and on the `attack_request_sent` / `spell_release_sent` journal rows.
  - `attackable` follows the shared `game::may_strike(permission, safe_mode, force_held)`:
    - a hostile target (permission `allowed`: an enemy faction, an enemy-nation player or a criminal) is always
      attackable;
    - a non-hostile target (`needs_force`) needs Ctrl with safe mode OFF, and is never attackable with safe mode ON;
    - `forbidden` never is.
  - Safe mode defaults to OFF. Cast targeting still reads the latch alone; Ctrl changes melee and shots only.
  - History: the 2026-09-06 armed-value fix and the 2026-09-07 rename and split (`spells.md` 4.58) are superseded by
    this entry.
- **A spell cast is TWO clicks, and the wind-up sits between them.** Rewritten 2026-09-06; every
  earlier version of this entry is wrong, including the "arm, then wait for the wind-up, then click"
  advice, which is now backwards.
  1. **Click the spell row.** That alone sends `spell_arm_request` - no local pose, circle or voice.
     The server answers `spell_cast_begin` ~30 ms later carrying the authoritative `cast_ms`, and the
     wind-up starts. `spell_charge_seconds` is no longer the source of truth for its length.
  2. **Click the target.** The aim is EXPECTED during the wind-up and is no longer swallowed; a
     release landing mid-wind-up does not fire early, the server waits its own `cast_ms` out and then
     sends `spell_cast_resolved`. That resolve is what consumes the arm.
  A measured clean run, aiming out of range first (client-uptime ms):
  ```
  370242  packet_out spell_arm_request      <- the SPELL ROW click, no world click
  370288  packet_in  spell_cast_begin cast_ms=1280
  370591  packet_out spell_release_request  <- aim 303 ms INTO the wind-up, not swallowed
  370622  packet_in  action_notice          <- "That is out of range." - STILL ARMED
  370975  packet_out spell_release_request  <- second aim, no second arm
  371571  packet_in  spell_cast_resolved    <- exactly cast_ms after begin; one arm, one mana
  ```
  **A refused aim leaves the spell armed**, so `out_of_range` / `no_valid_target` / `magic_forbidden`
  cost you a click, not the cast. `cast_interrupted` / `cast_failed` disarm. To cast at a creature, NPC or player,
  use `hb_cast_at` (sect. 3c) - it does both clicks and reports the outcome; `hb_get_state` `armed_spell` says what is
  armed, so no probe or screenshot is needed to find out. Aiming at a TILE by hand is still possible but unreliable. A SELF-target cast from the spell book completes over
  the bridge (`spell_release_request`, `spell_cast_resolved`, `vitals_update`; measured 2026-09-28), but a
  double-click on the list item arms TWICE (the second arm cancels the first) and ends armed, not cast (measured
  2026-09-29): close the book and click your own sprite to release it.
- **No spell fizzles yet** (user ruling, 2026-10-06, HB-0261). Magic failure is not built: `spell_success_chance` is 100
  at every INT (the lowest spell requirement is INT 12). When it lands, the roll is made once at the RELEASE (the target
  click), never during the wind-up, against INT and later a skill value; release timing will not change the odds. A
  `cast_failed` ("Your casting failed.") today therefore means the spell was unimplemented when armed, not a roll.
- **`cast_click_ignored` now has a THREE-value `reason`**, not two: `"charging"` (a local dev-page
  cast still predicting its own wind-up), `"cancel_too_early"` (a right click after the aim is on the
  wire - that cast is committed), and `"aim_sent"` (a further world click while a release is already
  in flight; the server drops a second release as an anti-cheat signal, so the client will not send
  one). Same channel, same type, same fields.
- **The wind-up need not live inside one `hb_batch`**: the aim is expected during the wind-up, so a model round
  trip between the row click and the target click is harmless. What still must be batched is anything measuring the
  wind-up's own timing.
- **A world click that resolves to NOTHING is silent.** `hb_click` reports `ok` whether it attacked,
  walked, started a pickup or did nothing (`consumed by world` says only that nothing in front took it). Worst case, measured 2026-09-06: a click on the
  player's own click box starts a pickup and returns before entity targeting, and the box covers the tile NORTH
  of the foot tile (and reaches 2 tiles up) - so a ground click there is a pickup, and `hb_probe` at that pixel
  reported `attackable: true`. Twenty clicks produced zero `attack_event`s before this was spotted. **Retired by
  batch 2 as a trap, not as a fact:** the probe's `on_self_box` says it in advance, `hb_entities` finds a point on
  the target's own art that a click really reaches (or says `blocked_by: self`), `hb_click_entity` refuses a blocked
  one, and `hb_walk_to` / a `step` fallback walk to the tile north without a click. The tile itself is still not
  clickable.
- **An aim click that lands on an open dialog leaves NO trace.** The dialog consumes it before the cast
  code sees it, so there is no `packet_out` and not even the `client.warnings` / `cast_click_ignored` a
  genuinely ignored world click records. Measured 2026-09-15: a self-cast aimed at screen centre (427,240)
  fell inside the still-open spell book (~(315,76)-(537,394)) and produced zero journal events. Since batch 1
  (2026-10-05) the click itself is no longer silent: its reply says `consumed by window dialog:spell_book` and
  `ui.window/click_consumed` is journalled, and the probe's `covered_by` names the dialog before you click. The cast
  code still sees nothing, so close any dialog covering the tile you aim at.
- **Turning in place (`facing_change_request`) is a right-button HOLD, not a click.** `hb_mouse_down`
  with `right:true` on a tile other than your own, wait at least 0.1 s (`facing_throttle_seconds` in
  `in_game_screen.cpp`, which fires `face_cursor`), then `hb_mouse_up`. The journal shows
  `state.player/facing_requested`. Measured 2026-09-28. A click target north of the player is also
  swallowed by the player's own click box at 2 tiles, not just 1 (`on_self_box` in the probe says so;
  `self_hides_pick` cannot: it is true on any uncontested ground). To face a tile, hold the right button on a point
  `hb_tile_to_screen` reports as not `on_self`.
- **Picking up is a click on your OWN sprite, standing still ON the item's tile.** For example,
  `hb_click {960,500, space:"window"}` at 1920x1080. `begin_pickup` silently does nothing while you
  are moving or busy (`in_game_screen_interaction.cpp:423-427`), and sends no request when your tile holds no item (`:451`).
  Walk onto the tile (`hb_walk_to {x, y, wait:true}`; an item row in `hb_entities` gives the tile), then click.
  Measured 2026-09-28: `pickup_request` 17 ms after the click.
