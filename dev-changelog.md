## Holiday floors: the shop, blacksmith, warehouse and wizard tower dress up for five holidays on a yearly schedule

### SQL

**Added**
- `hb_world` data migration `0143_holiday_command.sql` (release 0.4.5-alpha): GM chat command 16 `holiday` (role 50, admin category 1), parameters `holiday` (kind 3 text_word, optional) and `auto` (kind 9 boolean, written `--auto`, optional), plus its enUS texts.

### Server (login/world)

**Added**
- `stage/server/data/holidays.json` and `holiday_schedule`: windows are fixed MM-DD (`from` / `to`, may wrap the year end) or relative to Easter Sunday (`easter_from` / `easter_to`, whole days, -80..+100), computed each year by a Gregorian computus; first match wins; bad entries are logged and skipped; a missing file means no holiday.
- Windows: Carnival -52..-47 (the six days up to Shrove Tuesday), Easter -2..+1 (Good Friday to Easter Monday), Halloween 10-24..10-31, Day of the Dead 11-01..11-02, Christmas 12-18..12-26.
- `world_enter_response.holiday` (u8, appended last after the optional `server_window`; older payloads read as none) and the new `holiday_changed { u8 }` message (0x0236); the world re-checks the server-local date every 60 s and pushes a change to entered sessions.
- GM `/holiday [tag] [--auto]` (command id 16) forces a holiday server-wide, returns to the schedule, or reports the one in force.
- Self-tests in `holiday_schedule::self_test()` and `world_runtime_self_test_holidays.cpp`: JSON forms and bad entries, Easter Sunday for known years, window edges incl. leap years and the Feb->Mar crossing, both wire round trips, the broadcast reaching entered sessions only, and every command branch.

### Client

**Added**
- The client takes the holiday from `world_enter_response` before the first map load and re-skins the loaded map in place on `holiday_changed` (`set_active_holiday`, `build_ground_atlas`); an unknown value maps to none.

**Fixed**
- Holiday decoration painted into Tile406-421 frames that no map placed was clipped to black: 42 new tile ids (40391-40432, `tiles.hba` `sprites/tiles2/18` frames 390-431, black on normal days) are placed in 170 cells across the 16 building maps and appended to all five `data/tiles_<tag>.json` lists (now 1,712 ids each) and their sheets.

**Changed**
- The Carnival warehouse overlay (all 648 warehouse ids) uses the user's re-authored art, laid out 406 top-left, 407 top-right, 409 bottom-left, 408 bottom-right.
- The ground-atlas build is shared by map load and holiday change (`build_ground_atlas`); a failed rebuild marks the map not ready.

### Project

**Changed**
- `deploy_assets.py` mirrors `stage/server/data` to `bin/server/data`.
- Releases bumped for the branch: client 0.6.5, server 0.5.5, sql 0.4.5.

Summary: Holiday floors across the world server's schedule and wire (`holidays.json`, `holiday_changed`, `/holiday`, migration 0143), the client's in-place atlas re-skin, and 42 new building tile ids in tiles.hba and the 16 building maps. (2026-10-27)
