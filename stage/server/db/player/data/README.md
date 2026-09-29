# player.db data migrations

Deliberately empty, and the directory exists so it stays that way visibly.

`player.db` holds accounts, characters and their belongings - contents that cannot be rebuilt from
anything else. **Nothing here ever ships rows.**

**While the project is in development those contents are DISPOSABLE** (user rule, 2026-09-16:
"anything in the user-space is temporary, so can be lost"). A change to the model is deployed by
deleting `player.db` and letting `database::open` build it fresh - not by a migration here, and not by
the destructive opt-in either: a rebuild keeps old values under new meanings (a `-1` pool where NULL
now means "not stored yet", a millisecond timestamp where seconds are expected). Only `world.db`'s rows
must survive a change.

The schema is code: `src/shared/db/models/player_model.cpp`. `database::open` builds and heals the
file against that model before it looks in here. Its references into `world.db` are integer ids
(`character_position.map_id`, `character_spells.spell_id`, `player_items.item_id`; MySQL plan phase
P1, 2026-09-29), guarded by the world server's boot sweep because no key can cross files.

A migration here is `NNNN_<snake_case_description>.sql` with the next unused number and a
`-- release:` header line, and is never edited or deleted once it has shipped
(`.claude/docs/team_workflow.md`, migration authoring). Read `.claude/docs/environment.md` section 5
first: a live session overwrites what you write to `player.db` about once a minute, so a migration
is the only safe way to change a character row and even that wants the servers stopped.

The `.sql` files in the directory ABOVE this one are the retired legacy chain. They are history:
never replayed, never edited, never deleted.
