## Internal testing tools finished off, a settings-screen click fix, and the design plans sorted and brought up to date

### Client

**Fixed**
- A settings-screen row scrolled out of the panel no longer accepts clicks: `settings_screen::route_rows` gates control-committing presses on the scroll viewport, matching `dialog::handle_event`'s `press_reaches_page`; move/up/wheel stay ungated so a slider grabbed inside the viewport still tracks past the panel edge.
- The inline Preview button on the scale rows takes the same viewport gate, so a press where a scrolled-out button sits no longer opens the scale preview.
- `confirm_dialog`'s "Keep", "Revert" and the revert countdown come from `data/lang.json` instead of literals in `dialog.cpp`; the countdown is a parameterized `{}` entry rather than a concatenation.
- A right click during a spell's 1.28 s wind-up no longer swallows silently: it emits `client.warnings` / `cast_click_ignored` at `in_game_screen.cpp:6474` exactly as the left click already did, closing the last open emission on the agent-bridge streaming plan.

**Added**
- Agent-bridge widget discovery: `widgets` reports the active surface's interactive controls (id, kind, localized label, owner, logical bounds, enabled, optional value), ordered front to back - modal dialogs, then normal dialogs in z-order, then the screen.
- `widget_click {id, right?, shift?, ctrl?}` resolves an id and clicks its centre in the same frame; an unknown id and a disabled widget are both errors, never a silent no-op.
- `src/client/agent_widget.h`: the `agent_widget` record, the closed `widget_kind` enum and the `add_widget` / `field_value` / `checkbox_value` helpers, whole file under `DEF_CLAUDE_TESTING`.
- `agent_widgets()` hooks on `screen`, `dialog` (a non-virtual base that collects chrome, calls the protected `agent_page_widgets`, then maps every rect forward through the new `dialog_screen_rect`, so no override can forget the scale mapping) and `dialog_manager`.
- Widget reporting on login, account create, character select (incl. its delete and password panels), character create, main menu, settings, the in-game HUD, and the revive / drop-confirm / quantity / stat-allocate / shop-confirm / settings-confirm / spell-book / settings dialogs.
- `modifiers {shift?, ctrl?, alt?}`: a held-modifier latch ORed over the hardware state in `set_input_modifiers`, making Alt criticals, Shift run/dash and held-Ctrl force attack reachable from a test; `false` releases the latch rather than forcing the key off.
- `get_state` reports the latch as flat `latch_shift` / `latch_ctrl` / `latch_alt` keys, because `settle_waits` resolves a `wait_for` state condition against a top-level key only.
- `client.warnings / cast_click_ignored` journal event (`DEF_CLAUDE_TESTING`) at the spell wind-up's click swallow, carrying `spell`, `reason`, `remaining_ms`, `charge_ms`, the logical click point and the target tile; behaviour is unchanged, only the silence is fixed.
- `data/lang.json`: `settings.confirm_keep`, `settings.confirm_revert`, `settings.confirm_revert_countdown`, and `settings.window_title` (526 ids, was 522) - the in-game window's caption kept distinct from the front-end screen's `settings.title` plate so the two surfaces can be worded independently.
- `renderer::ui_height()`, plus `bounds()` on `toggle` and `text_box`, `is_masked()` on `text_box`, `rect_at()` / `label_at()` on `tab_strip`, and `overlay::is_active()`.

**Changed**
- `helbreath_game::set_input_modifiers` ORs the bridge latch over the polled hardware state instead of overwriting all three flags outright.
- A masked `text_field` reports `value` as asterisks of the same length rather than its plaintext.
- `confirm_dialog::agent_page_widgets` reports its button labels through the same lang ids the render uses.
- The in-game Settings window's title resolves from `settings.window_title` instead of a hardcoded literal in the `closable_dialog` constructor, removing the last user-facing string literal in a dialog constructor.
- `in_game_screen::journal_cast_click_ignored` takes the reason as a parameter instead of hardcoding `"charging"`; the reason is now a closed two-value set - `charging` for the left click's dropped cast, `cancel_too_early` for the right click's dropped cancel - expressed as named `constexpr std::string_view` tokens at `in_game_screen.cpp:208-215` rather than literals at the call sites.
- Repointed five `agent_bridge_streaming.md` citations (`agent_bridge.cpp` x2, `agent_journal.h`, `agent_widget.h`, `sound_manager.cpp`) at `design/plans/completed/` following the plan's move.
- `client_release` bumped 0.1.0-alpha -> 0.1.1-alpha (user-approved): one input-handling fix, one localization fix, one debug-only observability addition.

### Project

**Fixed**
- `hb_wait_for`'s tool description said an event condition takes `{class, ...}`; the client has only ever parsed `channel` (`agent_bridge.cpp:942`). The wrong word is what the playbook recorded as "no known working shape, unresolved", which sent a session polling `hb_journal_drain` instead.
- `hb_journal_config` with no arguments errored instead of reading back; the guard was in `agent_mcp.py`, not the client, and the client answers a bare call with the resolved concrete channel map.
- Playbook section 7's "NO held modifier can be injected" and "an armed spell's ground click never fires the cast" were both stale; the second was also wrong on cause.
- Playbook section 7 claimed the wind-up's RIGHT click was "still silent - left out deliberately"; it now reports itself, so the paragraph documents both reasons and the fact that a right click AFTER the charge completes is a real cancel and correctly emits nothing.
- `spells.md`'s "the agent bridge cannot drive a cast" blocker was stale in both directions - the bridge always could, and the `in_game_screen.cpp:6107-6110` citation it carried had already rotted to `:6368`. Marked CLEARED with the measured recipe rather than deleted.

**Added**
- MCP tools `hb_widgets`, `hb_click_widget` and `hb_modifiers` in `agent_mcp.py`, with a grouped widget formatter and all three in `BATCH_ALLOWED` so enumerate-then-click costs one round trip.
- Playbook section 6 rewritten as widgets-by-name with the old 640x480 coordinates demoted to a cross-check fallback, plus the item-grid and in-world exclusions.
- Playbook note that an `hb_wait_for` placed after its own trigger inside one `hb_batch` matches from registration and so can report TIMED OUT while its own returned trail holds the event.
- Playbook gotcha that the whole 1.28 s wind-up must live inside ONE `hb_batch`: a model round trip is ~10 s, so a split sequence lets the charge complete in the gap and the right click then legitimately cancels, which reads as a broken cancel guard and is not.
- `design/plans/completed/` and `design/plans/partial/`; `documentation_standards.md` section 7 rewritten around the three positions, with `completed/` replacing the retire-to-`reference/historical/` rule (that tree is gitignored, so retiring dropped finished plans out of the repo).
- `spells.md` decision 4.11: the spell's name is drawn over the caster's head for the local and every remote caster, sourced from the server-authored name of 4.2, rendered through the existing `say_bubbles`, with the `!` suffix as presentation only. Verified authentic against `reference/original/Client/Game.cpp:32490-32506` (local) and `:40465-40479` (remote) rather than assumed, including that a cast CLEARS the speaker's live say lines and carried its own colour index.
- `spells.md` 4.11 also records the user's rule that a cast never surfaces the caster's NAME - only the spell name - while the hover nameplate is untouched and still resolves during a cast, making `entity_overlay_anchor` a three-consumer stacking constraint.
- `spells.md` section 8 gained the four unfixed details of 4.11 (replace-vs-queue against `say_bubble_queue_limit`, how long the line hangs against `say_bubble_seconds = 6.0`, whether a refused cast still flashes it, and whether creatures get one).

**Changed**
- Sorted the 15 plans by measured code state, not by their own status lines: 3 to `completed/`, 4 to `partial/`, 8 unstarted designs left in the root. Repaired 56 live citations (41 of them in `src/`).
- The three `completed/` plans carried "PLAN - no production code was written" while their features were already committed; each now opens with a status banner naming the shipping commit, and the two stale sentences are dated rather than deleted.
- `environment.md` section 4 now states what the bridge can reach (click by name, held modifiers, spell casting after the wind-up) instead of listing them as unreachable.
- `agent_bridge_streaming.md` moved `partial/` -> `completed/`: every part and phase is now BUILT, the phase-2 table row and the `cast_click_ignored` contract bullet updated to the closed two-value `reason` set, and the file kept whole because it remains the live contract the client, the MCP server and the log sink must match. Its 9 citations repaired (5 client, 4 project).
- `documentation_standards.md` section 7's folder examples updated so `agent_bridge_streaming.md` illustrates `completed/` and `cache-system.md` illustrates `partial/`.
- `design/decisions.md` drops the finished bridge plan from "live plans" and points at it from the agent-test-harness decision instead, as the still-live wire contract.

Summary: the wind-up's right click now reports itself as `cast_click_ignored` with a closed two-value `reason`, which closed the last open emission and moved `agent_bridge_streaming.md` to `completed/` with its 9 citations repaired; `spells.md` gained the overhead spell-name decision verified against the 1999 client; and the earlier settings-screen viewport gate, lang.json moves and widget/modifier bridge tooling are unchanged in this set. (2026-09-05)
