# player data migrations

The player baseline is `0011_item_uiid_split.sql` (`-- baseline`, HB-0898). A fresh player schema runs 0011 only: 0001-0010 convert rows a fresh schema does not have, and 0006, 0008 and 0010 name columns 0011 renames. A database that already ran 0001-0010 (DEV) runs 0011 next.

The `player` schema holds accounts, characters and their belongings - contents that cannot be rebuilt from
anything else. **Nothing here ever ships rows.**

Exception (user decision, HB-0442, 2026-10-10): `0001_appearance_ids_from_one.sql` rewrites existing character rows
(a `before_schema` shift of the appearance indices to appearance_colors ids) instead of a drop and rebuild. It ships no
rows; a new schema records it without running.

Second: `0002_chat_command_roles.sql` (HB-0478) records the chat-command role tables (`character_roles`, `chat_command_log`, `accounts.is_gm_available`); it ships no rows and holds one no-op statement.

Third: `0003_character_resistance_masteries.sql` (HB-0489) gives every existing character the six resistance masteries (world `masteries` 10-15) at 5 in the new `character_masteries`; new characters get them from the server at creation.

Fourth: `0007_worn_chain_hose_to_bag.sql` (HB-0770) moves every worn `chain_hose` (world item 103) to the inventory, since world 0158 moved that item to the pants slot; it ships no rows.

Fifth: `0008_item_provenance_backfill.sql` (HB-0885) gives every whole item already held (items with max_stack 1, by
stated id, or any affixed copy) its `item_provenance` row, with the origin unknown; new items get theirs from the world
server when they are made.

**While the project is in development those contents are DISPOSABLE** (user rule, 2026-09-16:
"anything in the user-space is temporary, so can be lost"). A change to the model is deployed by
dropping the schema and letting the login server build it fresh - not by a migration here, and not by
the destructive opt-in either: a rebuild keeps old values under new meanings (a `-1` pool where NULL
now means "not stored yet", a millisecond timestamp where seconds are expected). Only `world`'s rows
must survive a change.

The schema is code: `src/schema/models/player_model.cpp` (the `hb_schema` library). The LOGIN server
builds and heals the schema against that model before it looks in here, once the world server has built
`world`. Its references into `world` are real cross-schema foreign keys since P4
(`character_position.map_id`, `character_spells.spell_id`, `player_items.item_id`).

A migration here is `NNNN_<snake_case_description>.sql` with the next unused number and a
`-- release:` header line, and is never edited or deleted once it has shipped
(`.claude/docs/team_workflow/6-migration-authoring.md`, migration authoring). Read `.claude/docs/environment.md` section 5.3
first: a live session overwrites what you write to a character row about once a minute, so a migration
is the only safe way to change a character row and even that wants the servers stopped.

The `.sql` files in the directory ABOVE this one are the retired legacy chain. They are history:
never replayed, never edited, never deleted.
