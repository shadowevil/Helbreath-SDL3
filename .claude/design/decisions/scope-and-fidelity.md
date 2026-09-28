# scope: fork features, and the fidelity strategy

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

## scope: fork features and modernized systems (user directive, 2026-06-10)

`working/reference/original/` is community-fork lineage (Snoopy 3.51/3.82 client, modified HGServer 2.24b), not
vanilla 1999 â€” see `working/reference/analysis/readme.md` provenance note. The remake wants **the logic,
not the bells and whistles**:

- **Cut (fork additions, non-standard)** â€” initial list, grows as refined docs tag more:
  enchanting system, NPC health bars, ground item names, the server-selection screen
  (user-emphasized 2026-06-11; the original auto-skipped it anyway â€” menu Log In goes
  straight to the login screen). Refined analysis docs tag every
  feature as `core-logic` / `fork-addition (cut candidate)` / `replace-with-modern`.
- **Replace with newer/better systems** (original behavior is reference, not contract):
  GM/admin commands, account/character save formats (persistence), and similar
  infrastructure. Their analysis docs capture what *logic* must survive, not byte formats
  to preserve.
- **Bug-for-bug fidelity applies to core game logic** (combat, stats, movement, drops,
  magic, skills) â€” not to cut or replaced systems.
- Analysis docs: originals in `working/reference/analysis/` stay untouched; verified/refined versions
  land in `working/reference/analysis/refined/`.

## fidelity strategy

- **Wire protocol: our own modern design** (SUPERSEDES the earlier byte-compatibility
  decision, 2026-06-11 â€” both endpoints are ours, so 1999 wire compat lost its purpose;
  the 1999 source/binaries remain the correctness oracle for *game logic*, never the
  wire). TCP kept; TCP_NODELAY, one coalesced send per tick, framing+version (built).
  Protocol principles (user):
  - **Server authoritative** â€” the client displays and requests; the server decides.
  - Messages are **numeric IDs + fixed, ordered data values**; strings cross the wire
    only where genuinely necessary (account names, emails) as fixed-size fields.
  - **Cache data system**: static content the client needs (items, magic, game colors,
    ...) ships as cache blobs stored client-side and verified by **hash comparison at
    login and at game-server join**; on server-side updates the server **force-pushes
    a cache refresh**. Strings and tables live in the cache, not in gameplay messages.
  - Built **in increments** â€” account creation end-to-end is the first slice.
- **Bug-for-bug fidelity: YES**, with a preserve/fix **quirks ledger** (every deliberate
  deviation gets an entry with rationale).
- Game logic (combat formulas, timing, drop tables...) ports exactly; presentation may improve
  where the change is a strict positive (see `rendering.md`).
