## Fishing profession description (HB-0762)

### SQL

**Added**
- HB-0762: `0157_fishing_description.sql` seeds `profession.fishing.description` (enUS, "Cast a line with a fishing pole into water to catch fish."), which 0131 left out; same upsert shape as 0122/0131. `db_migrate_verify.py` passes and `check_server_lang_keys.py` reports 0 missing (702 keys).
