# agent bridge: journal, wait_for, and MCP notifications (PARTLY BUILT, phase 2 open)

**Why this is still in `design/plans/` and not retired:** parts 1-4 shipped on 2026-09-03, but
widget discovery is open work the user selected, and this file is also the LIVE CONTRACT that three
implementations must match. A plan folder holds a file until its work is done; this one is not.

STATUS: **parts 1-4 BUILT and verified against a live client** (commit `e33ab7b`). Phase 2 is
partly built and partly open - see the phase 2 section. This file remains the LIVE CONTRACT three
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
| phase 2: widget discovery | OPEN - the user's pick, not yet started |
| phase 2: drag, held modifiers incl. Alt, spell-cast firing | DEFERRED, mechanisms pinned down |

Two deviations from the contract as written, both accepted: the client added `truncated` to the
`journal_drain` and `wait_for` replies (load-bearing - on truncation the cursor is only
`last_returned_seq + 1`, so without the flag a caller cannot tell a full page from the end of the
ring), and `net.errors` has real emission sites (`connect_failed`, `connection_lost`) where the
contract expected it to be declared but silent.

Verified in the built system: all 15 channels declared, prefix selectors correct on the real client
(`net` disables all three net channels and leaves `state.player` alone), a held `wait_for` satisfied
by a real footstep event carrying its full envelope, a timeout reporting the state it settled in,
and the whole login-to-world sequence driven in a single `hb_batch` call in 0.62 s.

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
| `visual.effect` | `effect_start`, `spell_start` |
| `net.packet` | `packet_in`, `packet_out` |
| `chat.message` | `chat_line` |
| `ui.screen` | `screen_changed` |
| `ui.window` | `window_opened`, `window_closed` |
| `ui.button` | `button_activated` |
| `client.warnings` | `sound_refused`, `log_line` (warning), and future recoverable faults |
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
| Playbook and this contract | `claude_docs/agent_bridge_playbook.md`, this file | project (PM) |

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

### Widget discovery - PLANNED (client), the user's pick

Clicking works; *finding* what to click does not. Every menu coordinate is hardcoded in
`claude_docs/agent_bridge_playbook.md` ("account field ~(320,234)", "Start 72"), each carrying a
"verify if the UI changes" caveat, and `hb_probe` only answers "what is at this point" - so a caller
must already know where to look. That is why driving the client reads as scripted: it is replaying
remembered pixels rather than asking the client what is on screen.

The active screen (and any open dialog) should be able to enumerate its interactive widgets - a
stable id, the visible label, logical bounds, and enabled/disabled - so an agent can click a NAMED
button. That kills the coordinate rot in the playbook at the same time, because the coordinates stop
being authored by hand.

Bounds must come back in the LOGICAL space `event.x/y` uses, since that is what a click takes;
`ui_width` differs between menus (640) and the in-game screen, so a widget report that mixes spaces
would be worse than none.

### Deferred, with the mechanism already pinned down

- **Item drag and drop is unreachable.** `click` injects move + button_down + button_up in the SAME
  frame (`agent_bridge.cpp`), so a drag state machine only ever sees a press and release at one
  point. Drag is load-bearing in this client - `drag_broker`, `drag_payload`, dialogs registering as
  drop targets, inventory positions persisted to the server - so equip, bag rearrangement and
  drop-on-ground cannot be tested at all. The fix is separate `mouse_down` / `mouse_up` commands so
  the button holds across frames.
- **Alt, held shift and held ctrl are unreachable.** `alt_down` is only ever read from
  `screen_context`, which `set_input_modifiers` overwrites EVERY FRAME from
  `window::current_modifiers()` -> `SDL_GetModState()` - real hardware. A bridge event's
  `shift`/`ctrl` flags decorate that one event and never reach the held-modifier state, and nothing
  consumes `event.alt` at all. So critical attacks and Alt-held ground labels are unreachable. The
  fix is a latched modifier override that the per-frame refresh honours; the same mechanism covers
  held shift (run-on-shift) and held ctrl. Note there is no `key_up` event type in the client's
  vocabulary, so held-key behaviour goes exclusively through this path.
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
