## Skills and mastery dialog

### Client
- Skills and Mastery window (HB-0487): Mastery and Skills bottom tabs, each a grouped scrolling `row_list` beside a detail pane in a `two_pane`, opened from HUD action cell 3; placeholder content from `skills_placeholder.h` until the server roster lands.
- Mastery rows draw the kit mastery bar with readout; the detail pane draws the thick bar with its next-point line, per-mastery rank bonuses as data rows (lock glyph on unreached; the 8 physical attack masteries carry one, 100% "Master - critical strikes", and the section hides when a mastery has none) and a "raised by" line with the mastery-points counter in a slim right-aligned footer; the list pads its first heading and last row inside the viewport, and a row's percent takes its own centred column.
- Skill rows show stamina cost and cooldown, dimmed with the lock glyph when unlearned; the detail pane shows description, cost, cooldown and requirement.
- The dialog base lays out its tab strip through one `layout_tabs()` instead of three copies of the left-inset call.
- `row_list::header_count()`, `header_rect()` and a `text_inset` on `draw_headers` let an owner draw an icon slot beside a group heading.
- 64 `skills.*` strings in `data/lang.json` (general.hba).

### Project
- Branch `dev-13-skills-dialog`: client 0.5.0-alpha, server 0.4.0-alpha, sql 0.3.0-alpha.
- `.claude/design/plans/skills.md` sect. 7.7 records the dialog decisions: bottom-left tabs, list and detail, Forest jade bar, an icon per skill and category, actionable Skills, Professions in the character dialog, Pretend Corpse deferred.

Summary: The Skills and Mastery window laid out with placeholder content. (2026-10-12)
