# the spell book and the shop windows: what the code comments used to carry (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Rationale moved out of `spell_book_dialog.*`, `shop_dialog.*` and `shop_confirm_dialog.*` comments by the 2026-09-30
wave 3 sweep (batch w3c1, HB-0168). The DESIGN of both windows is elsewhere and this file does not restate it: the
book's paging, faces, tooltip and wheel are `plans/spells.md` 4.25-4.29; study mode is
`plans/completed/magic-shop.md` sect. 5 and 5c.1; the item shop is `plans/completed/shop-dialog.md`. What is here is
the constraints and incidents those plans do not record._

_Size assessment (documentation_standards sect. 1): KEPT WHOLE. Two windows, one reader question at a time, and the
shop bullets are a handful of lines._

## the spell book

- **Row metrics are measured ONCE, at open, and at the DIALOG density.** `font_cache` reports metrics in LOGICAL units
  and a TrueType advance is exactly linear in the bake size, so the density they are measured at cannot move the answer,
  which is what lets the measure live in `on_open` instead of render. It still asks at the dialog density render will
  draw at, not 1.0: the answer is the same, the atlas is not. A measure at 1.0 bakes a second `black_chancery` atlas
  nothing draws from, which sits in the lazy set until an eviction takes it - a pure cost for an identical number.
  (`spell_book_dialog.cpp`, `on_open`.)
- **The panel width is the widest of three claimants**: name + gap + mana for the list, ten cells plus side padding for
  the strip, and the title's plate. The title only wins while STUDYING ("Spells" asks for nothing, "Spells - studying
  with <teacher>" asks for a good deal). This is 4.25's "never wraps, the panel widens" as arithmetic; the plate rule is
  in `dialog-base-and-routing.md`. The circle strip, not a name, is what widens the panel otherwise.
- **The strip is a fixed scale, so the wheel does not wrap and empty circles still show.** A wrap would make the strip's
  two ends adjacent, and its whole job is to be a scale with ends. Ten numerals always show: an empty circle is an empty
  page, not a missing numeral, and hiding one would move every other. One wheel notch is one circle, and an event
  carrying several notches moves that many, so a fast flick pages as far as it was spun instead of one page per event.
  (`spell_book_dialog.cpp` / `.h`.)
- **A normal book opens on the LOWEST circle that holds a spell**, so a book whose owner only has circle-8 spells does
  not open on an empty page 0 and read as empty. (Study mode opens on the lowest LEARNABLE circle: 5c.1.)
  (`spell_book_dialog.cpp`.)
- **Study mode is entered on a FRESHLY MINTED book.** The tab strip is built once, at the first draw, and a studying book
  builds none - which is how the dev pages stay hidden while studying. So the screen mints a new book to enter study and
  another to leave it, and the dialog manager carries the window's position across both (`begin_study`). (`.h`.)
- **Auto-advance runs only after a LEARN.** `set_spells` takes an `after_learn` flag, true only for a learn, so a stat or
  gold refresh, or the spell cache arriving, never pages the book out from under a player who is simply reading it. The
  open circle is kept otherwise, and the armed row is carried across every rebuild by its id, not its index: a rebuilt
  list may hold a new row or re-gate one, and an index would silently arm a different spell. (`.h`, `.cpp`.)
- **`id` does three jobs and they agree by construction**: the arm key the screen casts by, the localization entity, and
  the RAW fallback shown until the string arrives (an un-localized book reads `blizzard`, which is the house rule working,
  not a gap). The world.db `spells(id)` and the display-catalog key its visuals play are separate fields because the cache
  states them independently and they are free to differ; 0 / empty is a row with no server spell behind it (a debug
  fixture), which arms and plays its local visual and never sends a cast request. The arm hands the screen BOTH, since it
  needs one to pick the visual and one to name the spell on the wire, and a screen holding only the string would have to
  look the number back up through a `display_id` that is not the cache's key. (`.h`.)
- **`required_spirit` rides beside `required_int`** because the server gates on both. Until the cache row carried it, the
  book showed a spirit-gated spell (the resurrection line) as castable and the cast gate refused it. (`.h`.)
- **Requirement red mirrors the row.** In the NORMAL book only the gate that LOCKED the row reddens in the tooltip: with
  both unmet the lock names INT, and reddening SPI too would claim two reasons where the greyed row states one. At a
  teacher every unmet figure reddens, because the row draws each of them red and the tooltip must say what the row says.
  (`spell_book_dialog.cpp`.)
- **The study-row report is `study_<internal name>`, one per row, known rows included.** The value is the row's STATE -
  `known`, `learnable`, `not_for_sale`, or `short_of:<figures>` (e.g. `short_of:int+gold`) - so a script can assert the
  red figures without a screenshot. Enabled only where a click does something: a learnable row, which opens the confirm
  (`shop_confirm.yes` / `shop_confirm.no`). (`.cpp`, `.h`.)
- **The shop confirm holds a COPY of the screen's callback and the spell id, never the book**, because it is a window of
  its own and can outlive the book (a server end closes the book under an open confirm). The screen re-checks that the
  study is still open before acting on a Yes. (`.h`, `.cpp`.)
- **The dev tabs ("Effects", "Magic") are deliberately literal strings**, not `lang.json`: they name a debug harness that
  never reaches a player, and a release build has neither page and shows no tab strip at all. Their ctor arguments
  (`effect_ids`, `preview_spell_ids`) are accepted in EVERY build and the page constants are declared unconditionally,
  because a class whose members change between configurations is an ODR trap. (`.cpp`, `.h`.)

## the shop windows

- **The drag-to-sell cue's atlas is taken at the product of both scales.** The cue draws INSIDE the dialog's UI-scale
  scope and is then DOUBLED, so its true draw density is that scope times the post-scale, twice what even the
  dialog-density face is baked at, and a NEAREST-sampled atlas resamples the whole difference. Both factors belong in the
  chain. The logical height stays the pinned face's own, so the two measurements below it still read in LOGICAL units and
  the centred box is unchanged. Used and dropped in place, per `font_cache.h`. (`shop_dialog.cpp`.)
- **The ware options rebuild only when the option set actually changed.** A rebuild resets the selection, and the
  test harness re-fed the same stock every frame where a real shop feeds it once; comparing keeps the player's
  selection either way. (`shop_dialog.cpp`.)
