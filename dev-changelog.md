## Every ticket tagged

### Project

- Ticket system upgraded 1.2.2 -> 1.3.0 from Ticket Master's release (tag `tickets-v1.3.0`): `tickets.py`, `author.py` (new), `serve.py`, `app.js` and `style.css` replaced (icons kept); `tags.json` is format 2 (17 numbered tags) and all 613 tickets hold tag ids (2,018 values converted); `ticket.schema.json` takes tag ids or names; `config.json` gains the `kind` (exactly one of bug / feature / cleanup) and `area` (at least one of client / server / sql / tooling / docs / test) tag groups, which `new` / `set` / `validate` enforce; `.gitignore` ignores `tags.json.lock`. The tickets skill and `tickets.md` take the 1.3.0 text (reviewed), the skill's Settings rows now name `.claude/scratch/` and `backup.py`. `release.py identify`: 15 of 15 product files match 1.3.0; `validate` passes.

- Every ticket carries at least one area tag (client, server, sql, tooling, docs or test) and exactly one kind tag (bug, feature or cleanup), plus topic tags where they clearly apply: 535 of 613 tickets gained 1,432 tags, none removed except HB-0428's `feature`, which became `bug`. Docs-only and housekeeping tickets take `cleanup` as their kind. Proposed from a dump of every ticket, spot-checked, applied through `tickets.py set --add-tag`; `tickets.py validate` passes.
