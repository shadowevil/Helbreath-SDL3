## UI kit audit fixes and docs tightening (HB-0772, HB-0773)

Rule recorded in CLAUDE.md (user rule, 2026-10-29): a dialog draws its own UI only when that piece could never be used anywhere else.

### Client (HB-0772: all 176 audit findings fixed)

**Added**
- Kit pieces: footer band, empty-list notice, label/value row, list row line, field labels, sectioned tooltips + cursor anchor, shadowed pixel text, shared popup message body (`ui_message_popup`), `gold_price` (`ui_gold_price`, moved from the shop).
- Kit pieces: meter row, detail header, placeholder frame, cooldown text, drop cue, section rule, stack count, fit-to-label button width, typewriter caret, scrollbar rail reserve, pane viewport inset. Every piece has its ui-kit catalogue entry.
- `sentence_choice_row` (settings_controls): a sentence with an inline dropdown, optional trailing text and an always-visible explanation of the current choice; the Social pane privacy rows use it (no visible change). Distinct from `settings_row_painter`, which hides the explanation behind a hover marker.
- `row_list` keeps the pointer, so its hover follows a wheel scroll, refill or newly opened page under a still cursor (fixes every list).

**Changed**
- Every dialog uses those pieces: one 4 px footer pad, one centred empty notice, gold field labels, the 3-tap kit shadow, edge-flipping spell/status tooltips, message-sized popups.
- Path-choice cards, the settings-screen nav and the login remember box use `row_list` / `toggle` instead of hand hit-tests (bridge `login.remember` now spans the row).
- lang.json templates carry no format specs (9 keys); the code formats the numbers. Added `charsheet.location`, `charsheet.sample_x/y`, `levelup.stat_hint`, `levelup.staged_value`; removed `charsheet.sample_coords`.

**Fixed**
- Every lang template is filled by `lang::format`, so a malformed translation can no longer throw from `std::vformat`.

**Removed**
- Every screen-local alias of a `ui_colors` entry, nine single-dialog colours, and the per-dialog pane gutter / inset / scroll gutter constants.

### Project (docs, HB-0773)

**Changed**
- Agent briefs: the STOP/SOON/FYI, dev-server, scratch, versioning and reporting blocks are one-line pointers to their owning docs (3.4, 2-project-manager, 1-the-team, 5-versioning, 7-reporting); the shared hooks block is untouched.
- Contradictions fixed to current truth: 3.1 and 4a use the Haiku / Sonnet / Opus tiers; 1-the-team lists client-assets and review; Schemata gaps go as tickets; the training dummy has no fixed tile (no spawn row in hb_world).
- `assets.md` is an index with `assets/{pivots,emoji,forge-and-drift}.md`; `tickets.md` and `database_versioning.md` lose copied procedures and retired SQLite sections; CLAUDE.md tightened (backup + deletes merged, screenshot cap, scratch) with every rule and quote kept.
- Design: 13 shipped plans moved to `plans/completed/`, 6 part-built to `plans/partial/`, new `design/plans.md` index; `spells.md` gains an 88-row decisions index (numbers unchanged); "Split out of" boilerplate in 43 files and Schemata R34-R44 copies replaced by pointers; the 18 `bugs/` files carry a fixed/open/unknown status line.
- References to the moved plans repointed in docs, briefs, tickets and tools (`repoint` is bytes-preserving); migrations keep their old paths (append-only).
