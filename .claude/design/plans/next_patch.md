# Next patch - tickets (moved to the ticket system)

**Status: RETIRED 2026-09-29 - the tickets now live in `.claude/tickets/`.** This file was the ticket list
while the project had no tracker. It stays as a pointer because its path is cited (`cleanup_backlog.md` 5g,
the living `dev-changelog.md` entry). Nothing is tracked here any more: read, file and update tickets as
`.claude/docs/tickets.md` describes, and see them in the viewer (`python src/tools/tickets/serve.py`).

The four tickets the user filed on 2026-09-29 ("File those as tickets for the next patch"), with their text
kept whole in the ticket bodies:

| was | ticket | summary |
|---|---|---|
| T1 | HB-0100 | Journal the login / char-select socket |
| T2 | HB-0101 | Stamp every received message with its arrival time |
| T3 | HB-0102 | Modal popups visible to `hb_widgets` |
| T4 | HB-0103 | "Walk to tile (x, y)" bridge command |

All four are `target_patch: next`, `owner_area: client`, `author: user`. Their state is the ticket's, never
this table's.
