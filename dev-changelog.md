## Skills and mastery dialog

### Server
- Mastery gain (HB-0490): `raise_mastery` walks the cubed curve `max(5, ceil(top_step_cost * ((n+1)/100)^3))` in integer math, carries leftover, stops at 100; one 0x0205 per owner per loop pass; saved on the durability-flush cadence and in `save_player`.
- Gain sites: melee and arrow hits +2, evades +1 (weapon mastery); blows reaching a worn shield +1 (Shield); finished casts +2 on a target, +1 on an empty tile (Magic); harmful spell and field outcomes +2 resisted, +1 taken (element resist); damaging poison ticks +1. No block roll, per-tick poison resist or creature-spell resist roll yet, so those +2s never fire.
- Mastery -1 is skipped by the roster cache and character loads and refused by every write; boot requires world 0052 and 0053.
- Item sub-types 28 `two_handed_axe` and 29 `fencing` (HB-0491); GM mode skips the faction check on equip, and a piece worn when GM mode ends stays on until removed (HB-0492).

### Client
- `item_text` labels sub-types 28 and 29 (`item.subtype.two_handed_axe` / `.fencing` in lang.json); in GM mode the faction equip gate is skipped and the tooltip's faction line is no longer red (`screen_context::wearer_gm_mode`).
- Skills and Mastery window (HB-0487): Mastery and Skills bottom tabs, each a grouped scrolling `row_list` beside a detail pane in a `two_pane`, opened from HUD action cell 3; placeholder content from `skills_placeholder.h` until the server roster lands.
- Mastery rows draw the kit mastery bar with readout; the detail pane draws the thick bar with its next-point line, per-mastery rank bonuses as data rows (lock glyph on unreached; the 8 physical attack masteries carry one, 100% "Master - critical strikes", and the section hides when a mastery has none) and a "raised by" line with the mastery-points counter in a slim right-aligned footer; the list pads its first heading and last row inside the viewport, and a row's percent takes its own centred column.
- Skill rows show stamina cost and cooldown, dimmed with the lock glyph when unlearned; the detail pane shows description, cost, cooldown and requirement.
- The dialog base lays out its tab strip through one `layout_tabs()` instead of three copies of the left-inset call.
- `row_list::header_count()`, `header_rect()` and a `text_inset` on `draw_headers` let an owner draw an icon slot beside a group heading.
- 64 `skills.*` strings in `data/lang.json` (general.hba).

### Server
- HB-0489: the world serves the mastery roster as cache resources `masteries` (21) and `loc_mastery` (22), and sends the owner message 0x0205 `character_masteries` (u8 count, then {u8 id, u8 mastery, u32 progress}) at world enter and on change.
- `item_service` loads `items.mastery_id` and checks it against the roster at boot; `set_mastery` in the new `world_runtime_masteries.cpp` writes through `persistence_character`; self-tests cover the range refusals.
- The login server creates a new character's six resistance masteries at 5 inside the create transaction.
- `is_localized_cache_resource()` is an explicit list.

### SQL
- Schemata v0.1.0-rc.19 vendored (SCH-0039: a new FK into a table the same run creates waits for the seed); `ensure.cpp` runs a second `ensure_schema` after the seed and refuses the boot if a key is still deferred.
- `items.mastery_id` is a foreign key to `masteries.id`, defaults to -1, and world 0053 adds the -1 `not_applicable` row and sets it on every item that is neither weapon nor shield; `character_masteries.mastery_id` gains CHECK >= 0.
- World 0051 re-extracts the baseline (unchanged content hash) so a fresh schema seeds masteries before items.
- `masteries.top_step_cost` (CHECK > 0), seeded by world 0052 by gain type: attack 10000, block 5000, cast 5000, element resist 3000, poison 3000 (HB-0490).
- World 0054 adds the Item Forge weapons 60 `battle_axe` (sub-type 28, two hands, Axe) and 61 `rapier` (sub-type 29, Fencing) with enUS names (HB-0491).
- World migration 0050: `masteries` (16 rows: group, gain_type, element), `mastery_rank_bonuses` (8 critical-strike rows at 100), 33 `mastery.*` / `mastery_bonus.*` loc rows, and `items.mastery_id` (CHECK >= 0, 0 = Hand to hand) mapped for every weapon; the FK waits on Schemata SCH-0039.
- Player migration 0003: `character_masteries` (cascades on character delete); every existing character gets resistances 10-15 at 5.

### Client
- The Mastery tab builds from the cached roster and the 0x0205 list: server names, descriptions and bonus labels, real percents, "Mastery points N / 700" (placeholder cap); the next-point readout is gone (the server sends no threshold).
- New `mastery_display.h`: group headings, the name-to-icon map with a compile-time roster check, and "raised by" lines by gain type (five `skills.raised_by.*` keys replace the 16 per-mastery lines).
- Mastery icon sheet `sprites/mastery_icons/00` (24 frames at 192, hard alpha, file-name order) drawn through the Lanczos-3 downscale; all 16 masteries bound, including the six resistances (compile-time check: 16 bound, 0 unbound).
- The content cache classifies text resources by the protocol list instead of "id >= 10", so the roster is no longer merged as text.
- Skills window text and row-bar layout are measured once per rebuild, not per frame.

### Project
- `extract_world_seed.py` orders `masteries` and `mastery_rank_bonuses` before `items`; `db_migrate_verify.ps1` gains cross-schema key X14.
- Branch `dev-13-skills-dialog`: client 0.5.0-alpha, server 0.4.0-alpha, sql 0.3.0-alpha.
- `.claude/design/plans/skills.md` sect. 7.7 records the dialog decisions: bottom-left tabs, list and detail, Forest jade bar, an icon per skill and category, actionable Skills, Professions in the character dialog, Pretend Corpse deferred.

Summary: The Skills and Mastery window, with real masteries on the Mastery tab and six elemental resistances. (2026-10-12)
