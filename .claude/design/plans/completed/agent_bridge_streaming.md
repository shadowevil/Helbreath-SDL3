# agent bridge: journal, wait_for, and MCP notifications (COMPLETE)

**Why this sits in `completed/`:** every part and every phase is built. Parts 1-4 shipped
2026-09-03; phase 2 shipped 2026-09-05, and its last open item - the right-click swallowed silently
during the spell wind-up - closed the same day. This file is NOT retired: it is still the LIVE
CONTRACT three implementations must match, so it stays readable rather than being condensed
(`documentation_standards.md` sect. 7 - `completed/` means the work shipped, not that the document
stopped being useful).

STATUS: **parts 1-4 BUILT and verified against a live client** (commit `e33ab7b`). Phase 2 BUILT and
verified 2026-09-05, the last emission closed and independently re-verified the same day by an agent
that did not write it. This file remains the LIVE CONTRACT three
implementations must match byte for byte: the in-client bridge (`src/client/agent_bridge.*` plus
`agent_journal.*`, client agent), the MCP server (`src/tools/agent_mcp/agent_mcp.py`, project), and
the shared log sink (`src/shared/util/log.*`, project). It is kept open rather than retired for
that reason - nothing is authored against a remembered version of this schema; read it here.

| part | state |
|---|---|
| 1. frame journal (ring, drain, config, 15 channels) | BUILT |
| 2. `wait_for` held across frames | BUILT |
| 3. MCP notifications, resources, subscriptions, grep filter | BUILT |
| 4. shared log observer hook | BUILT |
| phase 2: `hb_batch` (the latency fix) | BUILT |
| phase 2: widget discovery | BUILT |
| phase 2: drag (`mouse_down`/`mouse_up`) | BUILT |
| phase 2: held modifiers incl. Alt | BUILT |
| phase 2: armed-spell ground click | BUILT - it always cast; BOTH clicks the wind-up swallows now report as `cast_click_ignored` instead of being silent |

**Phase 2 shipped with two further accepted deviations**, both forced by how the client already
works, and both matched in the MCP tool descriptions:

1. **`get_state` reports the latch as three FLAT keys** - `latch_shift`, `latch_ctrl`, `latch_alt` -
   not a nested `modifiers` object. `settle_waits` resolves a state condition against a TOP-LEVEL key
   (`snapshot.find(condition.state_key)`), so a nested object would be unreachable from `wait_for` -
   and "so a `wait_for` state condition can assert on it" was the whole point of reporting it.
2. **A masked text field reports `value` as asterisks of the same length**, never the plaintext
   (`login.password` -> `"********"`). The length is what proves a `set_text` landed; a live password
   does not belong in a tool result. Non-masked fields report their real text.

Earlier deviations from parts 1-4, both accepted: the client added `truncated` to the
`journal_drain` and `wait_for` replies (load-bearing - on truncation the cursor is only
`last_returned_seq + 1`, so without the flag a caller cannot tell a full page from the end of the
ring), and `net.errors` has real emission sites (`connect_failed`, `connection_lost`) where the
contract expected it to be declared but silent.

Verified in the built system: all 15 channels declared, prefix selectors correct on the real client
(`net` disables all three net channels and leaves `state.player` alone), a held `wait_for` satisfied
by a real footstep event carrying its full envelope, a timeout reporting the state it settled in,
and the whole login-to-world sequence driven in a single `hb_batch` call in 0.62 s.

Phase 2 verified 2026-09-05 against a live client, through the MCP server rather than the raw socket
(so the tool layer is covered, not just the bridge): 26 tools registered; `hb_widgets` on the login
screen reporting five widgets with correct logical bounds; `hb_click_widget` landing `login.account`
at (319,234) and `login.password` at (319,276), which match the coordinates the playbook had
hardcoded; a masked field reading `"********"` beside a plaintext `"botprobe"`; the latch holding
alt, then shift alongside it, then releasing only what was named, with `get_state` tracking it
throughout; an unknown id refused; and `hb_widgets` + `hb_click_widget` composing inside one
`hb_batch`. The client agent separately drove the widget path at `ui_scale 0.75` and
`action_bar_scale 1.05`, and confirmed a disabled widget is refused rather than silently clicked.

## Why (the state this replaced)

The bridge was strictly request/response: `agent_bridge::poll` answered each command line inside
the same frame, one reply per request, and `hb_wait` was not a bridge command at all - it was
`time.sleep` in the MCP server. So every observation was a poll, and **anything that happened
between two polls was invisible**. The footstep concurrency bug is the proof: triggers 150ms apart cannot be
seen at any polling cadence an agent would realistically use, and it was found by reading
`client.log` by hand instead.

`hb_get_state` is also thinner than its name suggests (still true, and still a limitation:
a `wait_for` STATE condition can only test what it reports) - screen id, transition flag, cursor, mouse
position and font-cache stats (`helbreath_game::agent_state_json`). It carries **no world state at
all**; position and creatures come only from `hb_probe`, one point per call.

The fix is to move the recording into the client. The client sees every frame; the agent sees
whatever it thought to ask for. Inverting that is the whole point.

**One thing this does NOT deliver, stated up front so nobody plans around it:** a Claude Code agent
does not consume a continuous push feed into its context. Observations reach the agent as tool
results on its own turns. The MCP notifications in part 3 make events visible in the host transcript
as they arrive, which is worth having, but they do not let an agent react to something mid-turn. The
journal plus `wait_for` is what actually removes the blind gaps.

## Part 1 - the frame journal (client)

A fixed-capacity ring buffer of events, appended as they happen, drained by cursor.

**The journal is its own component, NOT part of `agent_bridge`** (decided 2026-09-03). Emission
sites are spread across the client - `sound_manager`, `in_game_screen`, `world_connection`,
`screen_manager` - and none of them should acquire a dependency on the bridge's transport to record
an event. So the journal is a separate `DEF_CLAUDE_TESTING` unit that emission sites append to and
the bridge only READS. The bridge stays what it is: a socket and a command dispatcher.

It also must be **append-safe from any thread**, because the log observer (part 4) can fire from a
non-main thread while the journal is drained on the main thread. Guard the buffer, or stage
off-thread appends and fold them in during the frame pump - either is fine, but "the main thread is
the only writer" is not true here and must not be assumed.

- Capacity is a named constant; 4096 events is the starting figure. Drop-oldest on overflow.
- **Every drain reports how many events were dropped unread.** A journal that silently loses events
  is worse than no journal, because it reads as "nothing happened". This counter is not optional.
- Recording is on by default in a `DEF_CLAUDE_TESTING` build and costs a channel test plus an
  append when that channel is enabled. Channels can be switched off by selector (`journal_config`)
  so a noisy one cannot crowd the ring during an unrelated test.

### Event envelope

Every event, every channel, has exactly this shape:

```json
{
  "seq": 1234,
  "t_ms": 987654,
  "frame": 55012,
  "channel": "client.warnings",
  "type": "sound_refused",
  "data": { "id": "char_footstep_run", "source": 8, "reason": "per_source_cap" }
}
```

- `seq` - monotonic from client start, never reused. This is the cursor basis.
- `t_ms` - milliseconds since client start. Lets an agent read the real interval between events,
  which is exactly what the footstep case needed.
- `frame` - the frame counter, so an event can be correlated with a screenshot taken that frame.
- `channel` - a dotted name from the table below. `type` - the specific event within it.
- `data` - per-type payload; keys are snake_case, same as every other JSON we author.

**Coalesced runs (added 2026-09-03).** A run of CONSECUTIVE events with identical `channel`, `type`
and `data` is collapsed by the reply serializer into ONE row, which keeps the FIRST event's `seq`,
`t_ms` and `frame` and adds three fields:

```json
{ "count": 104, "seq_last": 1263, "t_ms_last": 283188 }
```

- `count` - how many events the row stands for. **Authoritative and not derivable**: a filtered
  drain coalesces the FILTERED sequence, so a run's seqs are not contiguous (measured: a 104-event
  footstep run spanning seq 751..1263 on an `audio.sound`-only drain). Never compute a length from
  `seq_last - seq + 1`.
- `seq_last` / `t_ms_last` - the run's end, so its real duration and mean rate survive the collapse.

A run of ONE carries none of the three and is byte-identical to the shape above, so a reader that
ignores them still works. This exists because the drain's failure mode was the output cap: a busy
scene measured 155,616 characters at `max:2000`, and a filtered drain of a repetitive scene went
17,195 -> 296 characters once collapsed.

The collapse happens at REPLY SERIALIZATION only. The ring stores raw events and `max` counts RAW
events, so `cursor`, `truncated` and `dropped` keep their exact meaning and existing pagers are
unaffected. The only information a run loses is the intra-run per-event timestamps; multiplicity,
duration and both endpoints all survive, which is why there is no opt-out flag.

### The channels

Channels are hierarchical rather than a flat set of four (revised 2026-09-03, user-directed) so the
driving agent can subscribe per channel instead of taking a whole quarter of the client's events at
a time.

| channel | types |
|---|---|
| `state.player` | `player_moved`, `player_stat_changed`, `stance_changed` |
| `state.map` | `map_changed` |
| `state.entity` | `entity_appeared`, `entity_left` |
| `audio.sound` | `sound_play` |
| `visual.damage` | `damage_number` |
| `visual.effect` | `effect_start`, `effect_stop`, `spell_cast_begin`, `spell_cast_resolved`, `spell_cast_cancelled`, `spell_cancel_sent`, `spell_start`, `spell_shot`, `cast_beat`, `shot_timing` |
| `net.packet` | `packet_in`, `packet_out` |
| `chat.message` | `chat_line` |
| `ui.screen` | `screen_changed` |
| `ui.window` | `window_opened`, `window_closed` |
| `ui.button` | `button_activated` |
| `client.warnings` | `sound_refused`, `cast_click_ignored`, `log_line` (warning), and future recoverable faults |
| `client.errors` | `log_line` (error), and future hard faults |
| `net.warnings` | future connection-level warnings |
| `net.errors` | future connection-level failures |

**Diagnostics are grouped by origin and severity, not by subsystem** (revised 2026-09-03,
user-directed). An earlier draft gave sound refusals their own `audio.refused` channel; that does
not generalize, because every future diagnostic would want the same and the list would sprawl.

Four buckets instead, and the point is that severity becomes something you can WATCH. An agent can
subscribe to `client.errors` and `net.errors` and have the whole failure surface of the client -
including faults from code written after the subscription was set - without knowing which specific
events exist. That turns "did anything go wrong while I did that?" into a standing subscription
rather than a log file read after the fact.

Nothing is lost in the move: the channel says how bad it is, `type` says what it was
(`sound_refused` is still `sound_refused`), and `data` says which sound. Narrowing to one specific
id is the grep filter's job, which lives in the MCP server.

`net.warnings` and `net.errors` may have no emission site yet. They are declared anyway so a
subscription to them is valid and simply quiet, rather than an error.

**Selectors match by dotted-segment prefix.** `state` selects all three state channels, `audio`
selects `audio.sound`, `net` selects `net.packet` and both net diagnostic channels, `client`
selects every client-side complaint, and an empty selector or `*` selects everything. Matching is on whole SEGMENTS, never raw string prefix - `stat` must not match
`state.player`. That distinction works by accident in testing and breaks quietly later.

Notes that matter:

- `state.*` events are **deltas, not snapshots** - emitted when a value changes, carrying the new
  value and the previous one where it is cheap to include. A per-frame position snapshot would fill
  the ring in seconds and tell an agent nothing it could not get from `get_state`.
- **A sound refusal is `client.warnings` / `sound_refused`**, carrying the id, the source, and why
  (`per_sound_cap`, `per_source_cap`, `cooldown`, `out_of_range`, `budget_full`). Refusals are the
  diagnostic signal that would have made the footstep concurrency bug self-evident, so they must
  stay reachable without the flood of every successful trigger - subscribe to `client.warnings` and
  grep the id.
- **`cast_click_ignored` is the swallowed-click diagnostic** (built 2026-09-05). Arming a spell
  starts a wind-up (`spell_charge_seconds`, 1.28 s - since retired: the wind-up is the server's `cast_ms`,
  see `decisions/in-game-screen.md`) during which `handle_event` returns early and
  the click is dropped - previously with no log line and no event at all, which is why the playbook
  claimed for months that casting over the bridge did not work. The behaviour is unchanged; only the
  silence is fixed. Shape:

  ```json
  { "spell": "magic_missile", "reason": "charging", "remaining_ms": 1247, "charge_ms": 1280,
    "x": 266, "y": 178, "tile_x": 129, "tile_y": 34 }
  ```

  `x`/`y` are the click in LOGICAL coords and `tile_x`/`tile_y` the world tile it would have hit, so
  the event says what was lost, not merely that something was.

  **`reason` is a CLOSED two-value set, and it is what tells the two swallows apart** (the second
  landed 2026-09-05; this bullet previously described it as still silent). Both clicks the wind-up
  eats share one event type, one channel and the same eight fields:

  | `reason` | button | what was dropped |
  |---|---|---|
  | `charging` | left | the cast/target - the caster is committed until the wind-up completes |
  | `cancel_too_early` | right | the cancel - cancel is only offered once the charge completes |

  A right click AFTER the charge completes is a real cancel and correctly emits NOTHING: it did
  something, so it is not a swallow. The two reasons are named `constexpr std::string_view` tokens at
  `in_game_screen.cpp:208-215` rather than literals at the call sites, so the set stays closed.
- `net.packet` events carry the message type name and byte size, never the payload. The bridge is a
  test channel, not a packet dumper, and a full dump would bury the interesting events.
- `log_line` events split by level: a warning becomes `client.warnings`, an error becomes
  `client.errors`, each carrying level, message and component in `data`. **Warning and above only** -
  debug is enormous, and `client.log` is still the place to read it in full.

### Commands

```
journal_drain { since?: uint64, max?: int, channels?: [string] }
  -> { cursor: uint64, dropped: int, events: [ ... ] }
```

`since` omitted means "from the oldest event still retained". `cursor` in the reply is what to pass
as the next `since`. `dropped` is the count of events evicted unread since the last drain.

```
journal_config { channels?: { "<selector>": bool }, capacity?: int }
  -> { channels: { "<concrete channel>": bool, ... }, capacity: int }
```

The KEY is a prefix selector, so `{"net": false}` silences `net.packet` and both net diagnostic
channels in one call, and `{"audio": false, "client": true}` drops the audio chatter while keeping
every warning and error.
The reply resolves back to CONCRETE channel names rather than echoing the selectors, so a caller can
see exactly what is on and never has to assume its write took.

## Part 2 - wait_for (client)

```
wait_for { conditions: [ ... ], timeout_ms: int, since?: uint64 }
  -> { satisfied: bool,
       matched?: { index: int, condition: {...}, event?: {...}, observed?: <value> },
       state: { ... },
       cursor: uint64, dropped: int, events: [ ... ] }
```

**The two outcomes carry genuinely different payloads** (refined 2026-09-03, user-directed). An
earlier draft had `matched` echo only the caller's own condition back, which told a caller WHICH of
its conditions fired but not what fired it - so a satisfied wait still needed a follow-up call to
learn what happened, which is the exact round trip this feature exists to remove.

- On satisfaction, `matched.event` is the full journal event that satisfied an EVENT condition
  (envelope and all, as `journal_drain` would return it), or `matched.observed` is the value actually
  read for a STATE condition. The two are mutually exclusive, so which one is present also says
  which kind of condition fired without inspecting it.
- `state` is a `get_state` snapshot taken when the wait settled, and is present on BOTH outcomes:
  after a satisfied wait a caller wants the resulting state, and after a timeout it wants to know how
  far things got. Either way that is one fewer call.
- `matched` is absent entirely on a timeout.

Any-of semantics: the reply goes out when the FIRST condition matches, naming which one by index.
`satisfied: false` means the timeout expired - a timeout is a normal outcome, not an error, because
"this never happened" is frequently the thing being verified. Either way the reply carries the
journal trail from `since` so the caller sees what DID happen while it waited.

Two condition forms, both declarative - deliberately not a predicate language:

```json
{ "channel": "client.warnings", "type": "sound_refused", "match": { "id": "char_footstep_run" } }
{ "channel": "client.errors" }
{ "state": "screen", "equals": "in_game_screen" }
```

An event condition matches when the channel selector, the `type` if given, and every key in `match`
agree. A condition with a channel and no `type` matches any type on that channel. A state condition is
evaluated against the same value `get_state` would report, and is checked immediately on arrival as
well as each frame - so waiting for a condition that is already true returns at once rather than
hanging for the timeout.

### The implementation risk

This breaks the bridge's current invariant that every request line gets its reply inside the same
`poll`. A wait must be **held across frames while the game keeps running**, which means:

- `dispatch_line` gains a path that registers a pending wait instead of producing a reply.
- Each `poll` evaluates pending waits against the events appended that frame and the current state,
  and writes the reply line when one is satisfied or its deadline passes.
- **A held wait must never stall the frame.** It is a check per frame, nothing more - no blocking, no
  sleeping, no draining input until satisfied.
- Concurrent pending waits are capped by a named constant (8 is ample for one agent) so a runaway
  caller cannot accumulate them without bound.
- A client disconnect clears every pending wait. A wait whose socket has gone is not answered into
  the void.
- `timeout_ms` is clamped to a named maximum. An unbounded wait is a hung agent.

This is the part of the change most likely to go wrong and deserves the most care.

## Part 3 - MCP notifications (project)

`agent_mcp.py` today is a blocking `stdin.readline()` loop that writes only in response to a
request, advertising `capabilities: {"tools": {}}`. Emitting anything unsolicited needs:

- a reader thread on the bridge socket, or a select loop, so journal events can arrive while stdin
  is idle;
- `notifications/message` emitted per event (MCP logging capability) so events appear in the host
  transcript as they happen;
- the journal exposed as a subscribable MCP **resource**, with
  `notifications/resources/updated` on change;
- `capabilities` extended to declare `logging` and `resources: { subscribe: true }`.

Writes to stdout from two places (the request path and the notification path) must be serialized -
one lock around the write, or all writes funnelled through a single queue. Interleaved partial JSON
lines on stdout would corrupt the host's parse, and it is the obvious way to break this.

New tools wrapping the commands above: `hb_journal_drain`, `hb_journal_config`, `hb_wait_for`,
plus `hb_stream` and `hb_subscribe` for the streaming surface. `hb_wait` stays as-is - a plain sleep
is still occasionally what is wanted - but the playbook should point at `hb_wait_for` as the default.

### Subscriptions and the grep filter (server-side)

The client selects by CHANNEL; the regex filter lives here, where a regex engine already exists
(user-directed, 2026-09-03). Keeping pattern matching out of the C++ keeps the ring buffer cheap and
means a filter can be changed without touching the client.

```
hb_subscribe { channels?: [selector], filter?: "<regex>", exclude?: "<regex>" }
  -> the resolved subscription
```

- `channels` narrows what is streamed, using the same segment-prefix rule as the client - so
  `["client.errors", "net.errors"]` is a standing watch on the whole failure surface.
- `filter` keeps only events whose rendered line matches; `exclude` drops those that match. Both may
  be given, and `exclude` wins on a tie - "everything from this channel except the heartbeat" is the
  common shape.
- **What the regex is matched against must be stated, or a filter silently tests the wrong string.**
  It is matched against the event's rendered one-line form, exactly as `hb_journal_drain` prints it:
  `<channel>/<type> <compact json data>`. So `char_footstep_run` matches the id inside `data`, and
  `^client[.]warnings/` anchors to the channel. Case-insensitive, since ids and messages mix cases.
- An invalid regex is a tool error naming the fault, never a silently-empty stream.
- Subscriptions are per-session and additive to `hb_stream`: `hb_stream` decides whether events flow
  at all, `hb_subscribe` decides which ones survive the filter.

## Part 4 - the shared log sink (project)

`log` has a single private `write` funnel and no observer hook, so journal capture of `log_line`
needs one added to `src/shared/util/log.*`:

- one optional observer invoked from `write`, receiving level and message;
- **inert when unset** - a null check, so neither server pays anything for it;
- registration is the client bridge's business and happens only under `DEF_CLAUDE_TESTING`, but the
  hook itself is ordinary shared code, not a testing-gated API.

The observer must not log, and must not throw. Re-entering the logger from inside its own write
funnel is a deadlock or an infinite recursion depending on the implementation.

## Ownership

| Part | Files | Owner |
|---|---|---|
| Journal, wait_for, event emission | `src/client/agent_bridge.*`, `src/client/helbreath_game.*`, the emission sites | client |
| MCP server, tools, notifications | `src/tools/agent_mcp/agent_mcp.py`, its `README.md` | project (PM) |
| Log observer hook | `src/shared/util/log.*` | project (PM) |
| Playbook and this contract | `.claude/docs/agent_bridge_playbook.md`, this file | project (PM) |

The PM authors part 4 before the client agent needs it, so the client consumes a ready API rather
than reaching into shared code both servers compile.

## Phase 2 - driving the client as a player would (user-directed 2026-09-03)

The goal stated by the user: an agent should be able to play the game as if they were testing it
themselves. Input injection already works and goes through the real event path, but four gaps stood
between "drive it" and "play it". Each was verified against the code, not assumed.

### Latency - BUILT (project)

Not a bridge problem at all, which is the important part. The bridge answers within one frame
(~16ms); the cost of driving the client is **one model round trip per tool call**, a couple of
seconds each. Reaching the world took 11 calls including two blind `hb_wait` sleeps totalling 9.5
seconds - guesses padded for safety, so most of that was waiting after the event had happened.

`hb_batch` fixes it in the MCP server, with **no client change**: the local socket round trip is
sub-millisecond, so the server walks the steps itself. Steps stop at the first failure (a click that
missed leaves a state the rest of the sequence was not written for) and the whole batch is validated
before any step runs, so a typo in step 9 cannot leave the client driven halfway through step 8.
Nesting is refused, as are the streaming/subscription tools - those are session state, not actions.

Interleaving `hb_wait_for` steps is what removes the sleeps. The full login becomes ONE call that
finishes the instant the game is ready.

### Widget discovery - BUILT 2026-09-05 (client), the user's pick

Clicking works; *finding* what to click does not. Every menu coordinate is hardcoded in
`.claude/docs/agent_bridge_playbook.md` ("account field ~(320,234)", "Start 72"), each carrying a
"verify if the UI changes" caveat, and `hb_probe` only answers "what is at this point" - so a caller
must already know where to look. That is why driving the client reads as scripted: it is replaying
remembered pixels rather than asking the client what is on screen.

The active screen (and any open dialog) enumerates its interactive widgets - a stable id, the visible
label, logical bounds, and enabled/disabled - so an agent can click a NAMED button. That kills the
coordinate rot in the playbook at the same time, because the coordinates stop being authored by hand.

Bounds come back in the LOGICAL space `event.x/y` uses, since that is what a click takes;
`ui_width` differs between menus (640) and the in-game screen, so a widget report that mixes spaces
would be worse than none.

#### The widget record

```json
{
  "id": "login.account",
  "kind": "text_field",
  "label": "Account",
  "owner": "screen:login",
  "x": 258, "y": 226, "w": 124, "h": 16,
  "enabled": true,
  "value": "tester"
}
```

- `id` - stable, snake_case, dotted, and **unique within one report**. The first segment names the
  surface (`login`, `char_select`, `inventory`), so an id read out of a transcript says where it was.
  An id is part of the contract the moment it ships: renaming one breaks every script that names it,
  exactly as a moved coordinate does today, so ids are chosen to outlive a layout change. A repeated
  widget (a character slot, a bag cell) numbers from 0: `char_select.slot0`.
- `kind` - one of `button`, `text_field`, `checkbox`, `tab`, `slider`, `dropdown`, `list_item`,
  `slot`, `grip`, `close`. A closed set, so a caller can filter without string archaeology. Anything
  that does not fit takes `button` rather than minting a new kind quietly.
- `label` - the visible text, **localized exactly as drawn** (so it is read through the same
  `lang.json` / content-cache path the render uses, never a hardcoded English string). Empty when
  the widget draws no text (an icon button, a bag cell) - `id` is the handle in that case, not `label`.
- `owner` - `screen:<name>` or `dialog:<name>`, so a caller can tell a HUD button from a button in a
  window that happens to be open over it.
- `x/y/w/h` - LOGICAL bounds, the same space `click` takes. A dialog's rects are stored in its own
  unscaled local space, so they are mapped FORWARD through the scale-about-panel-centre transform
  (the inverse of `dialog_local_point`) before they are reported. A report that leaked local rects
  would be right at UI scale 1.0 and quietly wrong at every other, which is the worst failure shape
  available here.
- `enabled` - false when the widget is drawn but will not act (a greyed Delete, a close button on a
  `can_close() == false` window). A disabled widget is still REPORTED: "the button is there and dead"
  and "the button is missing" are different findings, and collapsing them hides bugs.
- `value` - present only where the widget carries one: the field's text, `"on"`/`"off"` for a
  checkbox, the slider's current value, the dropdown's selected option. Absent otherwise.

#### Commands

```
widgets { }
  -> { ui_width: int, ui_height: int, widgets: [ <widget>, ... ] }
```

Ordered **front to back**, in the order a click is actually hit-tested: modal-tier dialogs first,
then normal-tier dialogs in z-order, then the screen's own widgets. So the list reads as "what a
click at this point would reach first", and a caller never has to reason about z-order separately.

`ui_width` / `ui_height` are reported alongside because the same report means different things at
different view sizes, and a caller that caches widgets across a resize must be able to tell.

```
widget_click { id: string, right?: bool, shift?: bool, ctrl?: bool }
  -> { id: string, x: int, y: int }
```

Resolves the id in the CURRENT frame, then injects exactly what `click` injects at the widget's
centre. The resolve and the click happen in the same frame, so the coordinate can never be stale -
which is the whole point, and is why this is a client command rather than an MCP-side
enumerate-then-click. The reply names the point it clicked so a screenshot can be checked against it.

An unknown id is an error naming the id, and lists nothing (the caller calls `widgets`). A disabled
widget is an error too, rather than a silent no-op click - "I clicked it and nothing happened" is
the failure this feature exists to remove.

### Held modifiers - BUILT 2026-09-05 (client)

```
modifiers { shift?: bool, ctrl?: bool, alt?: bool }
  -> { shift: bool, ctrl: bool, alt: bool }
```

A **latch, OR-ed over the hardware state** in `set_input_modifiers`, not a replacement for it. Each
key given is set to that latch value; a key omitted keeps the latch it had, so `{"alt": true}` does
not silently release a held shift. `false` RELEASES the latch rather than forcing the key off -
holding a key down on the real keyboard must keep working while a bridge session is latched, because
the person watching the window is a legitimate second input source. The reply is the resolved latch
(not the effective state), so a caller can always see what it is holding.

`get_state` reports the latch too, so a `wait_for` state condition can assert on it and a puzzled
"why is every attack critical" is one call away from its answer.

The latch is what makes the critical attack (Alt + click), run-on-shift and held-ctrl reachable at
all. There is no `key_up` in the client's event vocabulary, so this is the ONLY path to held-key
behaviour - a `key` command can never express one.

### Deferred, with the mechanism already pinned down

- **Item drag and drop - BUILT** (`mouse_down` / `mouse_up`, `agent_bridge.cpp`). `click` injects
  move + button_down + button_up in the SAME frame, so a drag state machine only ever saw a press
  and a release at one point. The two halves let the button hold across frames, which is what a drag
  is. The bridge does NOT mirror the button state: the screens hold the real drag state, and a
  bridge-side copy could only ever disagree with them, so an unmatched `mouse_down` leaves the client
  holding the button exactly as a real one would.
- **An armed spell's ground click never fires the cast.** Cause not yet diagnosed, so its size is
  unknown - timebox the diagnosis and report before fixing.

## Verification

The bridge cannot be verified by unit test; it is verified by driving it. The footstep case is the
natural first proof, because it is a known-invisible event:

1. Drive a client to the world, start running.
2. `hb_journal_drain` and read the `sound_play` / `sound_refused` sequence with real `t_ms` gaps.
3. That trail should show exactly what the client log showed by hand - the same events, the same
   intervals, without anyone tailing a file.

`hb_wait_for` is proved by waiting on a condition that takes measurably longer than one frame (the
login handoff, or a screen transition) and confirming both the satisfied case and a deliberate
timeout.

## Bridge internals: rationale filed from `agent_bridge.*` / `agent_journal.*` (2026-09-29)

_Moved from source comments by the 2026-09-29 rationale pass. This section records WHY the built bridge behaves as it does;
the wire shapes above stay the contract._

### Requests, replies and validation

- **Replies can arrive out of request order.** Most commands answer inside the same poll, but `wait_for` registers a pending
  wait that later polls settle, so a caller MUST correlate on the echoed `id`. A held wait costs one check per frame and never
  blocks, sleeps or stops the bridge serving other commands. The bridge is pumped on the main thread AFTER render and before
  present, so a screenshot captures the frame just drawn, injected input flows through the exact real-input path (`events.h`)
  and touching the game/renderer needs no locking.
- **`wait_for` bounds exist to stop a runaway caller turning the bridge into a leak or a hang**: a cap on concurrent waits (8 is
  ample for one agent), a timeout ceiling (an unbounded wait is a hung agent) and a cap on conditions (bounding per-frame
  evaluation work). One peek serves ALL pending waits, from the oldest scan point, into reused scratch, so the per-frame cost of
  holding waits does not scale with how many are held; the peek is bounded and what it cannot reach this frame is reached on the
  next. A wait's socket dying answers nothing: every held wait dies with it, because answering into a closed connection is worse
  than never answering (the next client would read a reply to a request it never sent).
- **Argument validation is per-argument, not a catch-all, on purpose.** A per-argument check names WHICH argument the caller got
  wrong and cannot mistake a genuine bug inside a command for a bad request (a catch-all would report it as one and hide it); the
  single catch in `dispatch_line` is a backstop for what no check anticipated, and it still returns an error REPLY because the
  one thing the bridge must never do is let a malformed request unwind into the frame loop and take down the client under
  test. An absent or null optional key keeps its fallback (every argument that was optional stays optional and behaves
  identically); a PRESENT wrong-typed one is reported. Numbers stay lenient (any JSON number for an integer argument, truncated,
  so a coordinate computed as 320.5 keeps working); booleans are strict, because a number silently reading as "flag set" is a
  worse answer than saying so. The request envelope is validated first (a non-string `cmd` or an array/string `args` would throw
  where read, ahead of the per-argument checks); a non-object request carries no id to echo and reading one would throw exactly
  where the checks protect. A wrong-typed capacity or config write is REFUSED, not skipped: silently ignoring a config write is
  the failure the resolved-configuration reply exists to rule out. A condition-list error is prefixed with the condition's index,
  so a caller with sixteen conditions is told which one it wrote wrongly.
- **Every reply is serialized with the REPLACING UTF-8 error handler.** `nlohmann::dump()` THROWS on invalid UTF-8 anywhere in
  the object, and a reply carries text that originated outside the file (journal payloads, echoed request fields, log lines
  with a stray byte from a path or OS message): a replacement character on the wire is strictly better than an exception in the
  frame pump, and one bad byte would otherwise make the whole drain unparseable, which reads to the caller as "the bridge
  broke". A stored event's `data` that fails to parse back (only the journal's builder produces it, so that means a bug) answers
  an empty object rather than discarding the whole reply. Sends use a bounded spin on `would_block` (replies are well under a
  kilobyte) so a momentarily full OS buffer never hangs the frame.
- **The tri-state modifiers argument is not a plain bool**: absent/null must mean "leave this key's latch alone" so
  `{"alt": true}` cannot silently release a held shift. A negative journal bound (`since`, a t_ms or seq window) is read SIGNED and
  floored at zero, because reading it as unsigned would wrap far past the ring and silently answer "nothing happened"; a bound
  pair that cannot hold anything is refused rather than answered with an empty page, which would read as the same.
- **Pointer commands** read `x`, `y` and `space` in ONE place (probe_point, mouse_move, click, mouse_down/up, wheel), so it is also
  the one place to type-check them. `space` `window`/`output`/`screenshot` means OUTPUT-PIXEL positions read off a screenshot and
  goes through `output_to_logical` (NOT `window_to_logical`), correct even when output pixels != window points (the norm under
  high-DPI - the window is created HIGH_PIXEL_DENSITY), so a caller can click what it sees regardless of DPI, letterbox or the
  active screen's width; anything else is already-logical (the 640x480 / `ui_width` space). `probe_point` reports both the
  `logical` result (verifying the window->logical layer) and the screen's own `detail`; the coordinate diagnostic reports
  output vs window sizes (equal on a 1:1 display, output larger under high-DPI).
- **Two halves of a click.** `click` presses and releases at one point in ONE frame and so can never express a drag, which left
  every drag-shaped feature (the chat resize grip, an item carried between windows, a tooltip dragged to a screen edge)
  unreachable. `mouse_down` -> `mouse_move`(any number) -> `mouse_up` IS a drag; each takes the same x/y/space/right/shift/ctrl
  as `click` and injects exactly what `click` injects. The button is NOT tracked in the bridge (the screens hold the real drag
  state, so a mirror could only disagree): an unmatched `mouse_down` leaves the client holding the button and the caller
  releases it. Both press and release MOVE FIRST, so a press lands on hover state that has already settled and a release at a
  NEW point is a drag's last leg.
- **A wheel moves FIRST, then scrolls** - what a real device does and what the game assumes. A bare wheel event leaves the
  TRACKED cursor wherever the last move left it, and the dialog manager routes the wheel by that tracked cursor
  (`dialog_manager::handle_event`), so an injected wheel "at" a window scrolled whatever window the cursor was last over and read
  as the target window ignoring the wheel. SDL never delivers a wheel without the motion that put the pointer there; neither
  does the bridge.
- **`key` carries a `repeat` flag** marking a press as AUTO-REPEAT from a held key, the same flag SDL sets on a real held key
  (`events.h`, `SDL_KeyboardEvent::repeat` - never guessed from timing). It is the only way to drive a held-key rule from a test:
  the chat line's channel clear ignores repeats on purpose, so a run of `repeat: true` backspaces must leave the channel where it
  was. **`set_text` replaces the focused field deterministically**: caret to the end, clear with ONE HELD BACKSPACE (the first
  press fresh, every later one carrying the repeat flag, exactly as a real held key), then type - fixing the append-only
  limitation of `text` against a prefilled field (a remembered login username). Extra backspaces on a shorter field are harmless
  no-ops, and the clear being a HELD key (not N deliberate presses) is what keeps that true now that a surface can act on a
  backspace the field had nothing left to eat (the chat channel clear, reachable by two discrete presses and never by holding).
  Both arguments are read BEFORE anything is injected, so a bad `clear` cannot leave the field half-cleared with nothing typed.
- **`kill_player` and `preview_status` exist because the thing they reach is otherwise unreachable.** A real death needs a
  creature's lethal blow and the town spawn is a multi-map walk from anything that can land one, so without the kill nothing gated
  on death (the server's dead chat gate, the revive flow, corpse rendering for observers, the death UI) is testable; the reply
  says only that the request went out and the death arrives frames later as the ordinary `attack_event` + `entity_hp`, observed
  there. `preview_status` exists because a body visual and the status that applies it land in different change sets (Berserk and
  Invisibility are client render work, `spells.md` 4.50 items 18 and 20, whose server statuses were not seeded), so otherwise the
  only way to look at a finished treatment is to wait for someone else's work. **It is a RENDER PREVIEW, NOT a fake status**:
  nothing is sent or applied, no gate or icon changes, no other client sees it; it substitutes ONE record into the local body's
  overlay fade on the layer that record resolves on (`status_body_layer`, `spells.md` 4.76) so the other layer keeps showing the
  server's statuses (a previewed Invisibility can be looked at over a real Berserk), then the ordinary draw runs. It proves
  exactly the pixels a real status would produce and nothing about whether the status works. An empty name always succeeds, so a
  failure is one of two things the message tells apart (no local body / nothing authored under that name).
- **`widgets` reports `ui_width`/`ui_height` alongside** because the same report means different things at different view sizes
  and a caller that cached one across a resize must be able to tell. An unknown widget id's error lists nothing (a reply that
  dumped the whole surface on every typo would be unreadable; the caller calls `widgets`). A widget's `value` is present only where
  it carries one, so a reader never has to tell "no value" from "the empty string"; the widget kinds are a closed set with
  `button` as the catch-all; a MASKED field reports a run of stars of the same length (the length is what a test needs - "did my
  set_text land?" - and a password does not belong in a tool result any more than on screen; the fixture credentials are written
  in the playbook, a live one typed by the user is not); checkbox values are always the same two strings ("on"/"off") rather than
  one surface saying "true" and the next "1"; a surface names itself as `owner` ONCE per batch (stamped on every widget appended
  since `first`) because repeating it invites one widget in twenty carrying the wrong owner. Screens report the rects they
  ALREADY hit-test against (this replaced coordinates hand-copied into the playbook with a "verify if the UI changes" caveat).
- **`journal_config` selectors apply in KEY ORDER** (a JSON object is a sorted map here), which is exactly the order that makes a
  narrow selector override a broad one: a prefix always sorts before the names that extend it, so `{"net": false, "net.errors":
  true}` silences the traffic and keeps the failures whatever order the caller wrote them in.

### `wait_for` timing and the trail (incident-driven)

- **Event conditions match what arrives from HERE on** ("did this happen next", not "has this ever happened"); the reply carries
  the match start back as `scan_from`, so the trail beside it is never mistaken for the window that was actually matched against.
- **The trail's start is a SEPARATE clock from the matcher's and defaults to the same point** (incident): with no `since` it used
  to start at 0, so a reply could time out while its own trail replayed a matching event recorded MINUTES before the wait was
  registered, which read as a broken matcher and was reported as one. A caller that wants earlier history names a `since`.
- **The trail OBSERVES, it does not consume.** The MCP server fires a zero-timeout wait after EVERY tool call to tap client errors,
  so a consuming trail meant an explicit `journal_drain` essentially always reported `dropped: 0` - the eviction warning its own
  contract tells a caller to always check. The trail is a courtesy beside the answer, not the caller's paging read. It uses the same
  envelope, so it collapses runs too (a wait trail is a drain reply in every respect and draws its limit from
  `journal_default_drain_max`; left raw it would be the widest uncoalesced reply on the bridge). The settled `state` and `matched`
  payload are described above; a timeout is `ok` with `satisfied: false` because "this never happened" is often the thing verified.

### The journal ring

- **The journal is NOT part of `agent_bridge`** so the emission sites (`sound_manager`, `in_game_screen`, `world_connection`,
  `screen_manager`, `dialog_manager`) take no dependency on the bridge's socket. **Appends are not main-thread-only**: the log
  observer fires on whichever thread logged while draining runs on the main thread, so the ring is mutex-guarded, and nothing on
  the append or drain path may call `hb::log` (the observer runs with the logger's lock released, so logging from inside recurses
  forever). The observer must not throw either: dropping one journal line is strictly better than unwinding out of a log call. It
  captures warning and error only, by default and for now (debug is enormous; `client.log` reads it in full), split by SEVERITY
  across the diagnostic channels so an agent can subscribe to failures alone; the component field is carried so a consumer never
  infers it. The journal claims the shared logger's single observer slot as a process-lifetime singleton that never deregisters
  (the removal caveat `log::set_observer` states).
- **Channel selectors match by whole dotted SEGMENT; `types`/`exclude_types` match the `type` string EXACTLY.** A type is a short
  closed token and a prefix rule would make `entity_hp` silently also select a future `entity_hp_regen` - the over-match the
  channel rule already refuses ("a raw prefix test passes in testing and quietly over-matches later"). An empty list is NO
  restriction on that axis, so a default selector drains everything and the pre-existing channel-only calls keep their exact
  behaviour; with both type lists, `types` applies FIRST and `exclude_types` narrows what it admitted (the only order in which
  giving both is not a contradiction). **The filter lives IN the drain, not the caller**, because `max` counts events the drain
  RETURNS and the cursor/truncation contract is written in those terms: filtering afterward would make `max` count events the
  caller never sees and a truncated drain would page from the wrong seq - precisely the failure a noisy `state.entity` produces
  (`entity_moved` eating the whole budget so the `attack_event` past it never arrives).
- **A truncated drain may claim only what it handed over**, or the events past the cut are skipped forever; an untruncated one
  consumes everything recorded so far, including events the filter excluded on either axis (the caller asked not to see them).
  **A drain does not empty the ring**: a cursor is where a caller got to, not where the data went, so the same window re-drains
  identically until eviction. `t_ms` is only NEARLY monotonic (an append reads the clock before taking the lock), so time bounds
  SKIP rather than stop the walk. `journal_query` is the non-consuming event-log read (const on purpose, NEWEST FIRST, live unless
  a window is given): its time bounds are inclusive t_ms, its seq bounds EXCLUSIVE, so the `newest_seq` noted before an action is
  the `after_seq` that returns exactly what the action produced, and one page's `older_before_seq` is the next page's `before_seq`;
  its runs collapse as a drain's do, built oldest-first then flipped so `seq` stays the run's OLDEST event. `peek` observes nothing
  and returns the seq to pass next (one past the newest copied), so a cut-short peek resumes exactly where it stopped, which keeps a
  long-pending wait to bounded work per frame.
- **The dropped counter is a ONE-SHOT warning, so only a consuming drain may clear it** (measured: on a 16-event ring a drain
  reported 83 evictions, and after one intervening `wait_for` the caller's own drain reported 0). Whoever reads it clears it and
  the next reader is told nothing happened - right for the caller pacing itself on the cursor and wrong for every side read, which
  would make real data loss invisible to the caller whose accounting it was. Observing reads still REPORT it (hiding it would be
  worse than repeating it); leaving the read mark where the pager put it also keeps `note_evicted` conservative (an eviction a side
  read had seen still counts as unread - errs toward warning). The accounting mode is spelled at every call site
  (`journal_drain_accounting`), because a bare bool would hide which of the two a reply is doing. Resizing keeps the newest events
  that fit and counts anything discarded-unread as dropped.
- **Collapsed rows and totals.** A run must be at least 2 to collapse (a run of one IS a lone event and serializes as always).
  Repeats compare the STORED `data` TEXT, not parsed JSON: `journal_fields` is the only producer and writes keys in emission order,
  so identical events are byte-identical text and a string compare costs nothing beside parsing both sides. Runs are
  consecutive-only, never reordered or merged across a gap. "Consecutive" is IN THIS REPLY, after the channel filter: two identical
  sound events with a packet event between them collapse in an audio-only drain and stay apart in an unfiltered one - which is why
  `count` is the only count (`seq_last - seq + 1` is NOT the run length under a filter; measured: a 104-event footstep run spanning
  seq 751..1263). Drain replies state BOTH the raw event total and the row count: `events.size()` is ROWS, so a reader ignoring
  `count` would silently under-read a repetitive window and conclude the events never happened - which is exactly how a working
  coalescer reads as a missing one. Coalescing happens at serialization only; coalescing in the ring or counting collapsed rows
  against `max` would silently change what a cursor means.
- **Ring sizes.** 4096 events is the contract's starting figure (bounds keep `journal_config` from asking for something absurd in
  either direction). One drain is one reply LINE, so an unbounded one is a multi-megabyte line: the default drain is **1000 raw
  events, not the original 512**, because coalescing makes a wider window affordable (a busy scene is dominated by one creature
  emitting the same event repeatedly) while `max` still counts raw events so cursor arithmetic is unchanged; the caller pages with
  the cursor and the ring itself is the ceiling.
- **`journal_record` builds only when its channel is on**: the `build` lambda runs only then, so a disabled channel costs the
  enabled test and nothing else (no field formatting, no allocation). `data` is pre-serialized JSON text (`journal_fields`) so an
  emission site pays no JSON-library cost and no client header picks up nlohmann just to record something; the bridge parses it
  back only to assemble a reply or test a `wait_for` match.
- **Packet events.** `net.packet` records the wire NAME of each message id (a table, not a switch, so it stays in step with
  `protocol.h`; a linear scan is fine because it only runs in a testing build with the channel on) and the byte size, never the
  payload (a test channel, not a packet dumper). **An unlisted id falls back to its HEX VALUE ("0x00bc"), not a constant
  "unknown"** (incident): five spell messages once arrived as five identical "unknown" lines that told a reader neither which
  message it was nor that there were five different ones; now a missing table row costs a lookup in `protocol.h` instead of a
  re-run with instrumentation. Only what THIS pump appended is recorded (the caller's vector may already hold a warp replay's
  buffered AOI). `connection_lost` is journalled once per connection, not once per frame for the rest of the session, and
  `established` separates a handshake that never completed from a session that was cut. The button seam journals that a control
  CONSUMED a click (not which one - the client has no named-button model), which is what a driving agent needs to know its injected
  click landed rather than fell through to the world.

