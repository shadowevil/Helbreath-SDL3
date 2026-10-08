# project organization: Visual Studio filters (section 16)

_Part of the coding standards. Index + quick reference: `.claude/docs/coding_standards.md`._

## 16. Visual Studio Filters

User rule, 2026-09-28: "Right now we do not use any visual studio filters or even physical folders.
The only files that should not be filtered are the entry point file. The actual game should be scoped
to "helbreath" filter any engine or window/application OS communication should be scoped by their
work. "engine", "window", "application" - this creates clear scope and separation from window,
application, engine and game logic."

- Every project carries a `.vcxproj.filters`. The entry points (`main.cpp` and the application class, below)
  are the only files left at the project root; every other file sits in a filter.
- Top-level filters by the kind of work:
  - `helbreath` - the game itself: screens, dialogs, entities, combat, spells, content.
  - `engine` - rendering, audio, assets, fonts, input plumbing: what any game on this code would need.
  - `window` - the OS window and its events.
  - `application` - the process: startup, the main loop, settings, lifetime.
- **Sub-filters are required for every sub-family** (user rule, 2026-10-07: "I want that to be a requirement
  for subfamilies"). A sub-family is a set of files that share a physical sub-folder (`scripts/entity/guard/`) or
  one purpose / name prefix (`world_runtime_self_test_*`, the dialogs); each sits in its own sub-filter under
  its top-level filter (`helbreath/dialogs`, `helbreath/scripts/entity/guard`). A family is two or more UNITS (a
  `.cpp`/`.h` pair is one unit); a unit with no family stays in its top-level filter.
- **No filter without a reason** (user, 2026-10-07: "Make sure the filters look good and organized. I don't want
  filters for no reason."): no single-unit sub-filter, no two sub-filters for one purpose, no empty filter, and
  every filter name says what its files do.
- **Entry points stay at the project root** (user, 2026-10-07: "the main.cpp can live outside of the filter, since
  that's the entry point. As well as the specific application class entry point"): `main.cpp` and the project's
  application class (the server's `app.cpp/.h`, the client's `helbreath_game.cpp/.h`) are the only unfiltered files.
- **Server scripts are scoped by type** (user, 2026-10-07): `helbreath\scripts\behavior`,
  `helbreath\scripts\entity\<entityname>`, and the later type filters mirror `src/server/scripts/<type>/`; they
  exist even with a single unit and carry a `<!-- family-ok: ... -->` waiver for F1u. Layout:
  `.claude/design/plans/creature_scripting.md` sect. 3.
- Checked by hook rule F1 (F1f/F1p/F1s/F1r/F1u/F1e/F1d, log-only; `.claude/hooks/RULES.md` sect. 32) and by
  `python -I -S .claude/hooks/audit_filters.py <repo>` (exit 0 clean, 1 findings, 2 could not judge). Filter
  names and duplicate purposes under different names stay a reviewer's judgement.
- A file that fits two filters is a sign it mixes two kinds of work; that is a design question for its
  owner, not a reason to invent a fifth filter.
- Filters are virtual; they do not move files on disk. Physical folders are a separate decision the
  user has not made.
