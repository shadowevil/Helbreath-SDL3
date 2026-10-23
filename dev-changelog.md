## GM spell, level and stat commands for GMs and bots; test kits retired

### SQL

**Added**

- hb_world data migration 0137 (`0137_set_level_stats_and_spell_commands.sql`) adds chat commands 12-15 (`setlevel`, `setstats`, `learnspell`, `forgetspell`; role 50, admin category 1), their 15 parameters (`learnspell` takes `force`, kind 9, last and optional, as `/createitem`) and 50 enUS localization rows; 0138 states 0137's content hash.
- hb_world data migration 0139 (`0139_force_flag_command_text.sql`) rewords the `force` parameter help of `/learnspell` and `/createitem` to name `-force` / `--force` (content hash PENDING).

**Removed**

- The item-granting dev fixtures in `stage/server/db/dev/`: the test kit, grant-all-items, grant-bow-and-arrows and the two multi-client-sync fixtures. `player_chat_faction_fixture.sql` stays (faction setup no command can do).

### Server (login/world)

**Added**

- `/setlevel <level> [player]` sets an online character's level, clamped to `max_level` (19 for a traveler), experience 0; a build the new level cannot afford goes back to 10s with every point unspent. Current pools only come down (`refresh_max_pools_no_heal`, now shared with stat allocation).
- `/setstats <str> <vit> <dex> <int> <mag> <spi> <agi> [player]` sets all seven stats, each 10 to the stat cap; a build costing more than the level earns is refused, naming the level needed. After either command the build passes `check_entry_stats`, so login never resets it.
- `/learnspell <spell|all> [player] [force]` teaches a learnable spell, enforcing INT/SPI unless `force`; `all` teaches every spell the target meets (every learnable one with `force`) in one save unit, one `spell_learned` each. The word `all` is reserved; a catalog spell named `all` warns at boot.
- `/forgetspell <spell> [player]` removes the book row (`spell_row_remove`), ends an armed cast of it, then sends the new owner-only `spell_forgotten` (0x0235, u16 spell_id; trailing bytes refused). spells.md 4.17 amended for this one revocation.
- The commands never call the player's learn, level-up or allocation paths (`world_runtime_gm_character.cpp`).
- `DEF_CLAUDE_TESTING` only: a bot session (agent_flags, HB-0723) runs `/createitem` and the four new commands at the command's own role level without a GM role, may target only itself or another bot (a human reads as absent, via the shared `resolve_command_target`, now also used by `/createitem`), gets its command list re-sent when the bot flag flips, and is audited under its true role with a bot-grant log line. Release servers have none of it.
- Shared chat-command parser (`chat_command_parse.{h,cpp}`): a boolean parameter is also set by a `-name` / `--name` flag anywhere after the command (case-insensitive; positional on/off kept). Flags are pulled out before positional binding, a skipped optional is "not given" (`has_argument`, used by `/createitem`, `/removeitem`, `/rocks`, `/spawn`, `/learnspell` and the target lookup), more than 8 raw words or a repeated flag is too many arguments, and a gated or unknown flag both answer bad_value. `-5` stays a value; text_rest commands (`/to`, `/r`) take no flags. Helpers `chat_flag_name`, `is_chat_flag`, `chat_parameter_flag_name`, `chat_command_takes_flags` are public.
- Self-test `self_test_gm_character_commands`: the message round trip, the bot grant and target guard, gated parameters, level/stat limits and pools, spell gates, `all` with and without `force`, forget mid-cast and of a worn-granted spell, and the queued save units.

### Client

**Added**

- Handles `spell_forgotten`: the spell leaves the learned book and the spellbook refreshes; while worn gear still grants it, it stays castable and keeps its spell-slot binding, otherwise the bound spell slots, last-cast spell and armed cast clear and the slots re-save.

**Changed**

- Chat commands send their words as typed, flags included (`chat_overlay.cpp`, `chat_command_arguments`); command completion skips flag words when picking the current parameter and ghost-completes `--<name>` for boolean parameters, through the shared flag helpers.

### Tooling and docs

**Removed**

- Test account pool: the `kit` verb, the kit step in `provision`/`checkout`, `kit_expected` and the `last_kitted_at` field (old store entries still load); `provision` no longer snapshots the database. `check_tool_drift.py` loses its kit-versus-fixture check.

**Changed**

- The test agent brief and the agent bridge playbook (index, 2b, 3c, 8) tell agents to equip pool characters with the bot commands instead of kits.
