## Footsteps are audible per player, map loads are 92% faster, and the client now records what it does so an agent can drive it in one call

### Client
**Fixed**
- Footstep voices are no longer starved: the per-sound voice cap is counted per emitter, so one running character no longer holds the whole `char_footstep_run` allowance and silences every other player's footfalls.
- A running character's own footfalls no longer drop every third step - `char_footstep_run` / `_walk` / `_gallop` author `max_voices: 8` against clips (0.335s / 0.250s / 0.325s) that outlast the ~150ms step cadence.
- Tile-sheet decode is genuinely lazy: `tile_sheet_set` construction reads the group's directory only and a sheet's pixels are read on its first `decoded()` call, so a map load decodes only the sheets its `tile_ids` resolve to instead of the whole 44-sheet, 193.9 MB split group (`default.map` uses 3 of 44). Measured on a real world entry: 2987.2 ms -> 236.1 ms total, a 92% cut.
- `tile_atlas::build` resolves a cell's frame against the sheet's frame table before requesting pixels, so a `tile_id` naming a frame its sheet lacks no longer triggers that sheet's decode.
- A failed sheet decode fails that slot with the sheet named, instead of throwing out of the atlas build.
- Sound refusals (cooldown, per-sound and per-source cap, out of range, voice budget) are recorded events rather than debug log lines only, so a concurrency refusal is visible to a driving agent instead of needing a hand-read of `client.log`.
- Agent bridge: a wrong-typed argument on `probe_point`, `click`, `mouse_move`, `wheel`, `screenshot`, `key`, `text` or `set_text` returns an `ok:false` error naming the argument, instead of throwing `nlohmann::type_error` out of `agent_bridge::poll` and killing the client mid-sequence.
- Agent bridge: a non-string `cmd`, a non-object `args`, or a request line parsing to anything but an object are answered as errors rather than crashing on the first argument read and again on the reply's `id` echo.
- Agent bridge: `set_text` validates `clear` and `value` before injecting, so a bad `clear` no longer clears the focused field and types nothing.
- Agent bridge: reply serialization uses nlohmann's replacing UTF-8 handler, closing an unguarded `dump()` throw in both `dispatch_line` and `settle_waits`.
- Agent bridge: a negative `since` in `journal_drain` / `wait_for` is floored at zero instead of wrapping past the end of the ring and reporting an empty trail.

**Added**
- `sound_def::max_voices` in `sounds.json`, parsed like `cooldown_ms`, defaulting to `sound_catalog::default_max_voices_per_sound` (2); a value below 1 warns and keeps the default.
- `sound_manager::sound_source_id` / `no_sound_source`, with an optional `source` argument on both `play` overloads and on `impl::start_voice`, stored per `voice_slot`.
- `asset_archives::load_group_slots` / `load_split_group_slots` return `sprite_sheet_slot` - frames, dimensions and a pixel handle taken from the archive directory, with `is_gap()` as the gap test and `materialize_pixels()` as the deferred read.
- `tile_sheet_load_scope`, an RAII marker declared in `in_game_screen::load_world_map()`; a tile-sheet decode outside it logs a warning and records a `client.warnings` / `sheet_decode_late` journal event naming group, sheet and size, so cost moving from load time into a frame cannot happen silently. Verified 0 events on a real entry.
- `agent_journal` (`src/client/agent_journal.{h,cpp}`): a mutex-guarded 4096-event ring recording `{seq, t_ms, frame, channel, type, data}` across 15 dotted channels, appendable from any thread and read only by the bridge; its own component, so no emission site depends on the bridge's transport.
- Bridge command `journal_drain {since?, max?, channels?}` -> `{cursor, dropped, truncated, events}`, with whole-dotted-segment prefix matching (`state` matches `state.player`; `stat` matches nothing).
- Bridge command `journal_config {channels?, capacity?}`, returning the configuration resolved to concrete channel names so a caller never assumes its write took.
- Bridge command `wait_for {conditions, timeout_ms?, since?}`: any-of event and state conditions held across frames, answering `{satisfied, matched?, state, cursor, dropped, truncated, events}` - `matched` carries the journal event or the observed value that fired it, and `state` is present on both outcomes so neither a match nor a timeout needs a follow-up call.
- Diagnostics grouped by origin and severity rather than subsystem - `client.warnings`, `client.errors`, `net.warnings`, `net.errors` - so an agent can watch the whole failure surface without knowing which events exist yet.
- Journal emission at 24 sites: sound plays and all four refusal paths, `hb::log` warnings/errors via `log::set_observer`, world-socket packet type+size, player moves / stat deltas / stance, map entry and teleport, entity appear and leave, damage numbers, effect and spell starts, screen changes, dialog open/close, and UI button activation.
- Bridge argument hardening: `read_arg` typed reader (optional-with-default, wrong type reported, cannot throw), `read_envelope` request validation, and `agent_bridge::run_command` so one backstop `catch` stands behind every command.

**Changed**
- `load_group` and `load_sprite` are `load_group_slots` plus an immediate materialize, so the group scan (indices, gap slots, split concatenation) has one implementation; both stay eager, as do all existing consumers (`sprite_collection`, `minimap`, `shadow_caster`, `creature_hitmask`, `item_hitmask`, `item_catalog`, `effect_player`) because those are reached from a frame and deferring them would trade a slow load for a stutter.
- `loaded_sprite::empty()` keeps meaning "gap slot"; deferred sheets use the separate `sprite_sheet_slot` type rather than overloading an empty pixel buffer with two meanings.
- The map-load timing line reports "map read + sheet directory" and "atlas build (incl. sheet decode)", matching where the decode now happens - so before/after must be compared total to total, not span to span.
- `in_game_screen::play_sound_at` tags every world sound with `subject.id()` as its emitter; the spell sound sink and the cast voice stay unsourced so the volley-blare guard is unchanged.
- The voice-refusal debug line names the source and the sound's own cap.
- `agent_bridge::dispatch_line` returns whether a reply is owed, so `wait_for` can register a pending wait; replies are no longer strictly in request order and must be correlated on the echoed `id`.
- A client disconnect, and accepting a new connection, clears every pending wait so none is answered into a dead socket.
- `resolve_xy` reports which of `x`, `y` or `space` was wrong; `journal_config` refuses a wrong-typed `capacity` instead of silently ignoring it; a JSON boolean is no longer accepted where an integer is expected.

**Removed**
- `asset_archives::load_split_group` (the eager split-group loader) - `tile_sheet_set` was its only caller, and leaving it would have left an eager path someone could re-adopt by accident.
- The global `max_voices_per_sound` constant in `sound_manager.cpp` (its value and reasoning moved to `sound_catalog.h` as the per-sound default and to `impl::start_voice`'s enforcement comment).

### Project
**Added**
- `log::set_observer` / `log::observer_fn` in `src/shared/util/log.*`: one optional observer invoked from the `write` funnel with the logger's mutex RELEASED (so an observer may log without deadlocking), inert as a null test when unset, documented as callable from any thread and as having no removal barrier.
- `src/tools/map_timing` (+ solution entry): times map-load phases apart in ANY configuration, because the client's own timing is `DEF_CLAUDE_TESTING`-gated and therefore absent from the only build whose numbers rank anything. Lists the archive's entries when a prefix matches nothing.
- MCP tools `hb_batch`, `hb_wait_for`, `hb_journal_drain`, `hb_journal_config`, `hb_subscribe`, `hb_stream`. `hb_batch` is the latency fix and needed no client change: the bridge answers within a frame, so the cost of driving the client was one model round trip per tool call. It validates the whole batch before running any step, stops at the first failure, and states that later steps did not run.
- `agent_mcp.py` reworked: a reader thread that demultiplexes replies by `id` (which is what makes a held `wait_for` possible - a long wait can sit unanswered while a drain completes on another thread), `logging` + `resources{subscribe}` capabilities, the journal as a subscribable resource at `hb://journal/recent`, and all stdout writes funnelled through one lock because two threads now write and interleaved partial JSON would corrupt the host's parse silently.
- An error tap: after every tool call and every batch step the server folds any `client.errors` / `net.errors` into that call's own result, so a failure reaches the driving agent attached to the action that caused it. It reads through a zero-timeout `wait_for` because that path is non-consuming (verified against a live client); `journal_drain` would have been catastrophic, since an untruncated drain advances the client's read cursor past every event including ones a channel filter excluded.
- `src/tools/agent_mcp/smoke_test.py`: 58 checks against a fake bridge, so the server's plumbing is testable with no game running. Binds 8799, never 8791, so it cannot steal the socket from a client under test.
- `.claude/agents/test.md`: a fourth agent (`model: sonnet`, `effort: medium`) that owns no source, verifies in the running game, and reports `verified` / `failed` / `unverified (and why)`; it never fixes what it finds.
- `design/plans/agent_bridge_streaming.md` (the three-implementation contract) and `design/plans/load_time_optimization.md` (the Debug-vs-Release measurement rule, the 92% result, and two recorded retractions).
- A `findings, and work that is not ours` section in `CLAUDE.md`, replacing the kanban section.

**Changed**
- **Local git commits are now permitted; pushing and history rewrites remain the user's alone** (granted 2026-09-03) - `CLAUDE.md` and `team_workflow.md` updated, with the constraints that make a commit sensible: never mid-agent, never a half-finished tree, never on `master`.
- **A release bump is the user's call, not the PM's** - corrected in `CLAUDE.md`, `team_workflow.md` (PM duties and Versioning), `claude_docs/versioning/release_versioning.md` and all three specialist briefs, which had said the PM applies a proposed bump. An agent proposes, the PM relays, the user approves.
- `team_workflow.md` and `CLAUDE.md` carry the test agent: its non-ownership, why it may not fix what it finds, and that it is dispatched only after a change is built and deployed.
- `initial_prompt.txt` instructs starting the dev servers during orientation, with the facts needed to do it safely (background it, the log is the only output, check `supervisor.pid`, build first).
- `claude_docs/hba-workbench-mcp.md` justifies the Workbench's port 4000 by `.mcp.json`'s registered URL rather than by the retired board's claim on 8787.
- `.gitignore` ignores `/*.log`: `hb::log` writes `<app>.log` into the working directory, so running a tools exe from the repo root dropped its log at root, which the root-hygiene rule forbids.

**Removed**
- Every kanban reference: the whole board section of `CLAUDE.md` (URL, `/api/docs` pointer, the `tokens/hb-kanban.token` credential, agent-id headers, permissions, sub-issue/link flow, ticket shape, assignee rules, paging caveat), the PM's board duties and `claude-helbreath/<job>` write identity in `team_workflow.md`, the ticket step of the change-set lifecycle, and kanban from the project-work lists in `CLAUDE.md` and `initial_prompt.txt`.

Summary: Map loads dropped from 2987 ms to 236 ms by decoding only the tile sheets a map references, with an RAII tripwire proving no cost moved into a frame; footstep voices are capped per emitter and authorable per sound; the client gained an event journal with severity channels and a `wait_for` primitive, and the bridge no longer crashes on a malformed request; the MCP server gained batching, streaming, filtered subscriptions and an error tap; and the project gained a verify-only `test` agent, a map-load timing tool, two plan docs, local-commit permission and corrected release-bump authority. (2026-09-03)
