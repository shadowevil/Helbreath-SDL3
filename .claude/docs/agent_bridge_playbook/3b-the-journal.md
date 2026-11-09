# agent bridge playbook sect. 3b - the journal (`hb_journal_drain`, `hb_subscribe`, `hb_stream`, `hb_journal_config`)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before reading, waiting on or filtering the event journal, or timing anything with it. Section numbers cited inside are the playbook's (the index maps each to its file).*

The event ring. The design record is `.claude/design/plans/completed/agent_bridge_streaming.md`; what follows is only
what has actually bitten someone. All of it was measured 2026-09-03.

- **Reading is live-first and consumes nothing** (since 2026-09-28; user design: "we want to always
  see the newest event, specifying a time frame would scope us to the history, removing the
  specified timeframe would return us back to the live"). `hb_journal_drain` with no window returns
  the NEWEST events, newest at the top, headed `live (newest first), now t=...`; `from_ms`/`to_ms` or
  `after_seq`/`before_seq` scope it to history; omit them to return to live. Nothing is consumed, so
  filtered reads, reads after `hb_wait_for` and reads inside `hb_batch` cannot skip anything (real
  click-to-`packet_out` time is 0.01-0.28 s; the old cursor drain once produced a false "clicks land 2-7 minutes
  late").
- **To judge an action:** note the header's `newest_seq`, act, then read `after_seq` = that seq
  (measured: a ground click's `move_request` 31 ms after the noted `now_ms`), or
  `hb_wait_for {channel:"net.packet", type:"packet_out", match:{message:"<name>"}}`.
- **Latency (2026-09-29, client network thread):** `hb_get_state` carries `server_ping_ms` in-world (the wire
  round trip, stamped on the network thread), and each probe journals `net.packet` / `latency_probe` with
  `round_trip_us`, `queue_to_write_us` and `read_to_drain_us` (the frame wait the ping no longer includes).
  A world `packet_in` also carries `read_us` (the journal clock, in microseconds, when the network thread read
  it) and `read_to_drain_us`. The LOGIN socket is journalled too (login, account and character-select requests):
  its `packet_in` / `packet_out` carry `socket:"login"`, and `net.errors` has `connect_failed {host, port}` (also
  for the login socket, with `socket`) and `request_failed {reason: timeout|dropped, elapsed_ms, socket}`.
- **Hunting one packet:** read `channels:["net.packet"]` over the window (`from_ms`/`to_ms`) and filter
  on the nested `message` yourself - `types` matches `packet_in`/`packet_out`, never a message name.
  World heartbeats (`server_time_*`, `world_clock`) arrive about once a second, so page older with
  `before_seq` rather than raising `max` past the output cap.
- **The streaming pump** (`hb_stream` / `hb_subscribe`) still drains with its own private cursor; it
  starts only once a host subscribes, and manual reads no longer touch it.

- **Sound journal events** (`audio.sound`): `sound_play` (`id`, `source`, `looping`, `positional`,
  `pitch`), `sound_refused` (with a reason), `sound_stop` (`source`, and `reason: restarted` when the cap
  restarted an older copy), `impact_folded` (`id`, `cast` - a simultaneous identical impact that played
  once), `field_loop`, and `music_start` / `music_stop {id, reason}` (start: `requested` | `audible`; stop:
  `replaced` | `stopped` | `muted` | `cut`). They prove a voice STARTED, never how it sounds.
  **`sound_refused out_of_range` is folded** (HB-0361; a 40-slime field refused 5-10 a second): per sound id per
  1 s, the FIRST refusal is journalled at once and the rest of that window become ONE later `sound_refused` carrying
  `count` and `window_ms` (measured on elvfarm: id 435 count 3, window 1015 ms). So a row with `count` is a summary
  that stands for `count` refusals, and a lone row without it is the first of a window; the other reasons are not
  folded.
- **Status effects are journalled** (HB-0361) on `state.player`: `status_started`, `status_refreshed` (the server
  re-stated a longer duration) and `status_ended`, each `{status_effect_id, name, positive, timed, remaining_ms,
  duration_s}` (`remaining_ms` is the countdown at that moment, 0 for an untimed status; `duration_s` the pie's
  ceiling). Read the timer from these (measured: defense_shield start `remaining_ms` 60000, end 60.0 s later), never
  off a screenshot or the tooltip. The icon rows are still the widgets `hud.status<i>`.
- **A walk-to-use of a world object is journalled** (HB-0361; it was a probe field only): `state.player`
  `object_use_pending {object, gameobject, x, y, detail}` when the client starts walking to an object it will use, and
  `object_use_pending_cleared` when it stops, `detail` = why. Set reasons: `walk_in`. Cleared reasons: `consumed` (it
  arrived and sent the request), `used_in_range`, `out_of_reach`, `object_gone`, `object_vanished`, `map_left`,
  `attack`, `talk`, `dead`, `ground_click`, `walk_to`. Beside the existing `object_use_requested` /
  `object_dialog_opened` (measured: mailbox `walk_in`, `consumed`, then the dialog opened).
- **Movement journal events** are on `state.player`, NOT `state.entity`: `player_moved` with `from_x`,
  `from_y`, `to_x`, `to_y`, `direction`, `running` and `predicted` (true for a step the client took).
  A server reject records the same type with `predicted: false`, `reason: "move_reject"`,
  `reject_reason` and `repathed` (`in_game_screen_movement.cpp`). So wait for arrival on a tile with
  `{"channel": "state.player", "type": "player_moved", "match": {"to_x": 131, "to_y": 39}}` - a
  `state.entity` condition with `tile_x` / `tile_y` never fires (measured 2026-09-15).
- **Walk events** (batch 2) are on `state.player` too, for EVERY walk (a ground click, a click on a creature, an
  `hb_walk_to`): `walk_started {from_x, from_y, goal_x, goal_y, path_len, reachable, source}` (`source` is
  `walk_to` for the tool, `order` for anything else), then exactly one of `walk_arrived {tile_x, tile_y, goal_x,
  goal_y, arrived:true}` or `walk_stopped {..., arrived:false, reason}`. Reasons: `new_order` (another order took
  over), `blocked` (no path, or the
  path ended short of the goal), `interrupted` (an action cleared the path), `map_changed`, `dead`, and `in_range`
  (the target - an NPC or an object - came within use range, so the walk ended there). Match on `goal_x` / `goal_y`
  so the previous walk's own end is not mistaken for this one's.
- **Other entities' motion is `state.entity.motion`** (`entity_moved` / `entity_stopped`), its own channel
  because a monster field floods it; `state.entity` still selects both it and `entity_appeared` / `entity_left`.
  Switch the flood off alone with `hb_journal_config {channels:{"state.entity.motion":false}}`.
- **UI and map events.** `ui.window`: `window_opened`, `window_closed` with `via` = `close` (programmatic),
  `dismissed` (the Close X) or `esc`, and `click_consumed {x,y,button,kind,owner}` when an `hb_click` /
  `hb_mouse_down` was taken by a window, modal, bar, minimap, big map or lock instead of the world, and for every
  `hb_click_widget` (`kind:"widget"`, plus the widget `id`); a click that reached the world or a menu journals
  nothing. The reply's `consumed_by` is in sect. 4.
  `ui.screen`: `screen_changed`, and the one-off markers `screen_active {screen}`, `first_frame_presented {screen}`
  and `world_ready {map, tile_x, tile_y}` (sect. 2b).
  `state.map`: `map_changed`, and `weather_changed {map, clouds, weather, clouds01, weather01, applied}` - the
  levels a push carried and whether they took effect here.
- **A widget value is not proof of what is DRAWN.** `hb_widgets` and the journal report what the client
  BELIEVES - a row's computed state, a window's id and rect - not the pixels. A run on 2026-09-15 called
  the magic shop's rows verified off `spell_book.study_*` values while the rows on screen drew no price,
  no requirement and no "Known" at all, and called the layout verified while the title plaque clipped the
  teacher's name. Anything about what a player SEES - a column's presence, a colour, text that fits its
  chrome - is settled by reading a screenshot (restore the window first), never by a widget value alone.
- **Ground notices are not journalled.** `in_game_screen::show_notice_text` - the line over the world
  that says "You have learned X." or why a learn was refused - records no event on any channel, and it
  is not a `chat.message`. Prove the outcome from the packet instead (`net.packet` `spell_learned` and
  its `result`) plus the server log's `shop audit` line; only a screenshot shows the text itself
  (measured 2026-09-15).
- **A large `max` blows the tool's output cap.** `max:2000` in a busy scene returned 155,616
  characters and hard-failed on the token limit, spilling to a file that then needs `grep`. A slime
  swarm generates 15-20 events/sec. Repeated identical events now collapse into one row carrying
  `count` / `seq_last` / `t_ms_last` (a single event still serializes exactly as before), which is
  what makes the 1000-event default affordable.
- **`drain` filters on TWO axes** (since 2026-09-06): `channels` by dotted-segment prefix, plus
  `types` / `exclude_types` by EXACT event-type match, with `types` applied first. It has no regex
  filter - unlike `hb_subscribe`, which takes
  `filter`/`exclude`. Narrowing to a couple of packet types means pulling a whole channel and
  filtering client-side. **`types` matches the event's `type`, never a wire message name:** a
  `net.packet` event's type is `packet_in` / `packet_out` and the message (`map_weather`,
  `world_enter_response`, ...) is its nested `message` field, so `types: ["map_weather"]` returns 0 events
  with no error (measured 2026-09-15). Drain `net.packet` and filter on `message` yourself.
- **`hb_journal_config` with no arguments is a READ-BACK** of the resolved concrete channel map -
  the way to list the channels from the bridge.
- **`hb_wait_for`'s EVENT condition is `{channel, type?, match?}`** (`agent_bridge.cpp` reads `channel`, then an
  optional string `type`, then an optional object `match`). `match` must be an OBJECT - `{"id": "x"}`, never
  `"x"` - and every key in it has to agree for the condition to fire. A channel with no `type`
  matches any type on that channel:
  ```json
  {"channel": "client.errors"}
  {"channel": "client.warnings", "type": "sound_refused", "match": {"id": "char_footstep_run"}}
  {"state": "screen", "equals": "in_game_screen"}
  ```
- **Several conditions mean ANY, not ALL** (HB-0160, decided: there is NO all-of mode). The first condition to
  match ends the wait and is named in the reply (`index`); up to 16, `timeout_ms` up to 60000. To require two
  things, chain waits in one `hb_batch` (`hb_wait_for` is a batch step), each with its own condition, and mind the
  registration rule in the Gotchas below. The reply lists the last 10 trail events by default; `trail` = `true` (all),
  `false` (none) or N (the last N). The event that fired is always shown.
- **`hb_wait_for {conditions, timeout_ms, max_events:N}` COUNTS** (HB-0361; N 1..500, 1 or omitted = the first).
  It keeps waiting for N matching events and returns all of them, oldest first, each with the index of the condition
  that matched it; a timeout reports `k of N` (a result, not an error). It takes EVENT conditions only - a state
  condition is refused. The first match returns from the client's wait at once and the rest are read from the
  journal after it, so none is lost between calls. Use it instead of re-issuing a first-hit wait N times.
- **Journal reads and `hb_wait_for` event conditions filter on an entity or a message.** `object_id` admits an
  event naming that id under any of `object_id`, `attacker_id`, `target_id`, `caster` or `anchor`;
  `message_contains` is a substring test on the event's `message` string (a `net.packet`'s message name, a
  `log_line`'s text) or its `text` string (a `chat_line`'s text), so chat lines match.
  The client applies both inside the read, so `max` counts only matches. In a wait they sit beside `channel` /
  `type` / `match`: `{"channel":"chat.message","message_contains":"hello"}`. A wait fires only on events AFTER it
  registers, so register it BEFORE its trigger (`hb_walk_to wait:true` and `hb_flow` already do).
- **`hb_journal_drain` refuses an unknown key** and names the ones it takes (a misspelt `channel`, say), instead of
  silently running a different query. `hb_journal_config` is batchable, so a quiet-the-flood step can open a batch.

## Gotchas

*Moved here from sect. 7 (HB-0703): the wait-ordering gotcha.*

- **A `hb_wait_for` placed AFTER its own trigger in one `hb_batch` can miss the event.** Measured
  2026-09-05: an `hb_click` step that fired a cast, followed immediately by
  `hb_wait_for {channel: "visual.effect", type: "spell_start"}`, reported TIMED OUT - while the
  reply's own `since` trail contained that exact `spell_start`. This is the documented contract (a
  wait matches from `next_seq()` at REGISTRATION, so anything that already happened is behind it),
  but it reads as a broken tool and has now cost one session. Put the wait BEFORE the action, or
  read the returned trail instead of trusting the verdict.
- **Combat only: `hb_journal_drain {combat:true}`** (HB-0724) returns `visual.damage` (damage_number, evade_word) plus
  the `attack_event` and `entity_hp` packets and drops the other traffic. Channel names: state.player, state.map,
  state.entity, state.entity.motion, audio.sound, visual.damage, visual.effect, render.bubble, perf.frame, net.packet,
  chat.message, ui.screen, ui.window, ui.button, client.warnings, client.errors, net.warnings, net.errors
  (`hb_journal_config` with no arguments lists them live).
