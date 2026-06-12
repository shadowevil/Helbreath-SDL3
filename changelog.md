## A code cleanup pass that removes duplicated machinery, wasted work and leftover dead code across the whole pending feature set

**Fixed**
- The picture-saving ability used by automated testing was riding along inside
  release builds, against the project rule that release builds carry no testing
  tools; it is now built only into development builds, verified by scanning the
  release program.
- The login server's startup message claimed it was listening on the configured
  address when that setting was not actually being applied; it now reports only
  what is true (the port), and the setting stays in the file for when it becomes
  real.

**Changed**
- The four screens that talk to the login server each carried their own copy of
  the connect-wait-answer machinery, and the copies had already started to
  drift apart in small ways. They now share one piece of machinery, so timing
  and failure behavior are identical everywhere and future screens get it for
  free.
- Character artwork (bodies, hair, underwear) now loads once and stays loaded,
  instead of being re-read from disk every time the player moves between the
  selection and creation screens.
- The rules both sides must agree on - how long names and passwords may be, the
  character stat limits - now live in exactly one shared place, so the screens
  and the server can never disagree about them.
- On-screen message panels now lay their text out once when shown instead of
  redoing that work every frame, and text lookups no longer waste memory on
  every draw.
- Colors that several screens share (form inks, the green/red feedback colors)
  moved into the single audited palette instead of being repeated per screen.
- The mouse position is now tracked once for the whole game instead of
  separately by every screen.
- The asset compiler now reuses source art it has already read when building
  many packages in one run, and the item-package generator no longer rescans
  the whole item table once per item.
- Many small internal dedupings: repeated text-centering math, repeated
  database plumbing, repeated message-decoding boilerplate, repeated testing
  helpers and argument handling now each exist once.

**Removed**
- A leftover duplicate of the character action list that nothing used, an
  unused animation flag whose behavior already happened naturally, and a
  handful of functions and accessors that had no callers.

Summary: an internal quality pass over everything pending: shared machinery
replaces copy-pasted code, screens stop redoing work every frame, testing
tools are fully out of release builds, and dead code is gone - with the full
login, account and character flows re-verified live afterward. (2026-06-12)
