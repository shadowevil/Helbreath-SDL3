# project organization: Visual Studio filters (section 16)

_Part of the coding standards. Index + quick reference: `.claude/docs/coding_standards.md`._

## 16. Visual Studio Filters

User rule, 2026-09-28: "Right now we do not use any visual studio filters or even physical folders.
The only files that should not be filtered are the entry point file. The actual game should be scoped
to "helbreath" filter any engine or window/application OS communication should be scoped by their
work. "engine", "window", "application" - this creates clear scope and separation from window,
application, engine and game logic."

- Every project carries a `.vcxproj.filters`. The entry point (`main.cpp`) is the ONLY file left at
  the project root; every other file sits in a filter.
- Top-level filters by the kind of work:
  - `helbreath` - the game itself: screens, dialogs, entities, combat, spells, content.
  - `engine` - rendering, audio, assets, fonts, input plumbing: what any game on this code would need.
  - `window` - the OS window and its events.
  - `application` - the process: startup, the main loop, settings, lifetime.
- Sub-filters inside those are allowed where a family is large (`helbreath/dialogs`).
- A file that fits two filters is a sign it mixes two kinds of work; that is a design question for its
  owner, not a reason to invent a fifth filter.
- Filters are virtual; they do not move files on disk. Physical folders are a separate decision the
  user has not made.
