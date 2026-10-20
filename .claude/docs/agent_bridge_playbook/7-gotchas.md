# agent bridge playbook sect. 7 - gotchas (the expensive discoveries)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before driving combat, casting, dragging, batching or picking up items, and before concluding a feature is broken. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

- **Peace vs combat stance.** Peace stance plays a BOW motion and deals ZERO damage; only combat stance
  lands hits. Toggle with **Tab** (or the HUD stance button). Confirm via `hb_probe` `combat_stance`.
- **Camera-locked coordinates.** See section 4 - do not reuse a screen pixel between moves; resolve the tile or
  entity again (`hb_tile_to_screen`, `hb_entities`) or skip the pixel (`hb_walk_to`, `hb_click_entity`).
- **Town vs monster maps.** The starting spawn (map 1, "Traveler Zone") is a safe town with NPCs and a
  practice `dummy` at tile **(141,35)** (attackable, great for combat tests). Real monsters
  (slime/orc/skeleton/...) spawn on OTHER maps (see `hb_world.creature_spawns`).
- **Prefilled login field** -> `hb_set_text` (not `hb_text`, which appends and a full field ignores).
- **`hb_get_state` carries the world's own keys, but no positions or creatures.** Everywhere: `screen`,
  `transitioning`, `cursor_visible`, `mouse_x/y`, `latch_*`, `server_ping_ms` (in-world), `frame_rendered`. In
  the world also `character`, `object_id`, `spawned` (the first world frame has run - wait for it before a
  probe), `sky_time01`, `sky_time_override` (null unless `hb_set_time_of_day` froze it), `self_box`, `map {id,
  name, light, weather}` plus the flat `map_id` (a `wait_for` state condition reads
  only top-level keys), `hp` / `hp_max` / `mp` / `mp_max` and `armed_spell` (HB-0361, in the entered world only; flat, so
  `{"state":"hp","equals":..}` works; `armed_spell` is `{id, name, display_id, state: armed|released}` or null once the
  cast resolves - measured defense_shield armed, null after the resolve, mp 82 -> 63), `modal_open` and `windows[]` (`{name, modal, x, y, w, h}`, back to front); a menu has
  `spawned:false` and none of those. `audio` and `memory` are on every screen (sect. 3). The font-cache fields are gone. Creatures and ground items are
  `hb_entities`, a tile's pixel `hb_tile_to_screen`, and what is under one point `hb_probe`. `hb_probe` only returns world detail IN THE WORLD - the in-game
  screen is the only one that implements it, so probing a menu returns an empty `detail` (only `frame_times`
  comes back). Its fields are nested under `detail`, and are conditional: `on_stance_button` appears only when
  `on_hud`, `world_tile`/`entity_id` only when not, and `creature_id` only when the pick is a creature.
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
- **Held modifiers go through `hb_modifiers`** - and ONLY through it. `screen_context::shift_down` /
  `ctrl_down` / `alt_down` are refreshed every frame from `SDL_GetModState()`
  (`window::current_modifiers`, `src/client/window.cpp:124-131`), so a bridge event's `shift`/`ctrl` flags decorate that one event
  and are erased everywhere else; there is no `key_up` in the client's vocabulary either. The latch
  is ORed over the hardware state in `set_input_modifiers`, which is what makes Alt criticals, Shift
  run/dash and held-Ctrl force attack reachable at all. Built 2026-09-05 - this entry previously said
  no held modifier could be injected, which was true until then.
  - Only the keys you name change, so `{"alt":true}` does not release a held shift; `false` RELEASES
    the latch rather than forcing the key off, so a person typing at the real keyboard still works.
  - **Release what you latch, in the same batch.** A forgotten alt makes every later attack critical
    and the next test inherits a client that is lying to it. Bare `hb_modifiers` reads the latch back,
    and `hb_get_state` carries it as `latch_shift` / `latch_ctrl` / `latch_alt` - FLAT keys, so
    the condition `{"state":"latch_alt","equals":true}` resolves (a nested object would not). Every
    `hb_wait_for` takes `{"conditions": [ ...conditions ], "timeout_ms": N}`; a bare condition is refused.
  - A key chord still works and is still preferable where it fits: `hb_key {name:"a", ctrl:true}` is
    delivered, which is why force attack is a latched Ctrl+A.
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
  armed, so no probe or screenshot is needed to find out. Aiming at a TILE by hand is still possible but unreliable.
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
- **Passwords are hashed** in `hb_player` - you cannot recover an existing account's password. Make a
  fresh account via the New Account page when you need known credentials.
- **A drag is `hb_mouse_down` -> `hb_mouse_move` -> `hb_mouse_up`, in ONE `hb_batch`.** `click` still
  injects move + button-down + button-up atomically, so it can never express a drag; the two halves
  are their own commands (`mouse_down` / `mouse_up` on the wire, same `x,y,space,right,shift,ctrl`).
  Batch the whole gesture: between two tool calls the client sits holding the button, and a release
  that never arrives leaves the next test driving a client mid-drag. Nothing tracks the button on the
  bridge side - the screens hold that state, exactly as they do for a real mouse - so an unmatched
  `mouse_down` is YOUR unmatched press to release. This is what makes the drag-only surfaces
  reachable: the chat resize grip (drag the corner, watch the clamps), and the BAG window's item
  tooltip, which `inventory_dialog.cpp::render_cursor_overlay` draws only while `m_drag_guid != 0`
  (plain hover just lights a highlight). Example, dragging the chat grip 60 logical px right and down:
  ```json
  [{"tool":"hb_mouse_down","arguments":{"x":381,"y":110}},
   {"tool":"hb_mouse_move","arguments":{"x":411,"y":140}},
   {"tool":"hb_mouse_move","arguments":{"x":441,"y":170}},
   {"tool":"hb_mouse_up","arguments":{"x":441,"y":170}}]
  ```
  Move in SEVERAL steps, not one: a grip that tracks the pointer per motion event gets one sample from
  a single jump, and a drag that must cross a threshold may never register it.
- **Screenshots are 4-6 MB** full-window PNGs (measured 3.7 MB in 2026-09, 4.4-5.7 MB since), so four of them
  exhaust a quarter of the budget. `hb_screenshot` takes `region`, `scale` and `format:"jpg"` now (sect. 3): use them.
  **The 20 MB cap on `build/screenshots` is HARD** (CLAUDE.md). Crop to the region you are asserting on rather than
  keeping full frames, and prune as you go rather than at the end - passes have peaked at 190 MB and
  300 MB by deferring it.
- **A `hb_wait_for` placed AFTER its own trigger in one `hb_batch` can miss the event.** Measured
  2026-09-05: an `hb_click` step that fired a cast, followed immediately by
  `hb_wait_for {channel: "visual.effect", type: "spell_start"}`, reported TIMED OUT - while the
  reply's own `since` trail contained that exact `spell_start`. This is the documented contract (a
  wait matches from `next_seq()` at REGISTRATION, so anything that already happened is behind it),
  but it reads as a broken tool and has now cost one session. Put the wait BEFORE the action, or
  read the returned trail instead of trusting the verdict.
- **HUD clicks are consumed** before world commands; a click just outside a button falls through to the
  world (probe reports `on_hud` / `on_stance_button` so you can tell). **The hit region is far wider
  than the visible panel** - measured 2026-09-06 at `ui_width` 853, window (672,900) and (300,990)
  both probe `on_hud:true` and silently swallow a world click, while (200,1000) - lower AND further
  left - does not. The chat overlay counts as HUD. Practically: **probe before every world click
  below roughly y=780 output px**, or a move batch does nothing and says nothing.
- **Two back-to-back `hb_click` steps in ONE `hb_batch` register as a double-click.** There is no
  double-click action and none is needed - that is how a potion gets used. Undocumented until
  2026-09-06; it works, and it is the only way to express one.
- **`hb_widgets` can report STALE BOUNDS for a dialog that re-centres.** Measured 2026-09-06: the
  Spell Book was reported at logical (315,91) while it was actually drawn at ~(707,131). The hit area
  follows the DRAWING, not the report, so `hb_click_widget` on a row silently no-ops - it returns
  `ok`, nothing happens, and a `hb_wait_for` on the effect it should have produced then times out and
  reads as "the arm never landed". It cost a large share of one agent's verification budget. If a
  widget click does nothing, screenshot and compare the drawn position against the reported one
  before believing the report.
- **`hb_batch` has a 180 s sequence budget.** A batch of 20 x `hb_wait 10000` aborted at step 18 with
  `sequence exceeded its 180s budget`, leaving the client partway through the sequence. Batching long
  waits to sit out a regen window does not work; break it into several batches.
- **A world click that resolves to NOTHING is silent.** `hb_click` reports `ok` whether it attacked,
  walked, started a pickup or did nothing (`consumed by world` says only that nothing in front took it). Worst case, measured 2026-09-06: a click on the
  player's own click box starts a pickup and returns before entity targeting, and the box covers the tile NORTH
  of the foot tile (and reaches 2 tiles up) - so a ground click there is a pickup, and `hb_probe` at that pixel
  reported `attackable: true`. Twenty clicks produced zero `attack_event`s before this was spotted. **Retired by
  batch 2 as a trap, not as a fact:** the probe's `on_self_box` says it in advance, `hb_entities` finds a point on
  the target's own art that a click really reaches (or says `blocked_by: self`), `hb_click_entity` refuses a blocked
  one, and `hb_walk_to` / a `step` fallback walk to the tile north without a click. The tile itself is still not
  clickable.
- **The practice dummy is a RANGED spawn, not a fixed tile.** This playbook, `CLAUDE.md` and
  `.claude/agents/test.md` all say (141,35); the live instance was at (141,35) and its successors
  respawned at (141,35) then (136,38). Read it as "near (141,35)" and ask `hb_entities` each time.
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
