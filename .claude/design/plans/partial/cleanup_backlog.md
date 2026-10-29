# project cleanup backlog - the 2026-09-08 whole-project review

**Status: WAVE 1 SHIPPED 2026-09-08 (world.db 108, player 13, gamedata 8, deployed and serving).
Sections 1, 2a, 3a, 4b, 4c, 4d, 4e, 4f and all of 5 are DONE. Open: 2b, 3b, 4a, section 8, and the
client half of 4b - all client-side or a standing question, listed in section 10.**

**2026-09-29: every finding still open here is now a ticket (HB-0100..HB-0150, `.claude/docs/tickets.md`); each
entry below carries its ticket id, and section 12 is the full map, including what the code showed was already
fixed. This file is the history and the reasoning; the tickets are the live state - update those, not this.**

The user asked on 2026-09-08 for a review, dedupe and simplify pass over the **entire** project, not
just recent changes. It ran as three specialist passes - server (`src/server`, `src/loginserver`,
`src/shared`), SQL (`stage/server/db`, `src/shared/db`) and client (`src/client`, assets). This file is
the half that was deliberately NOT acted on: findings that change behaviour, cost a migration, or need
a design call.

**Read section 1 first. It is the only item that can lose work.**

Scale of what was reviewed: **310 files, 114,844 lines** of C++ (`src/client` 74,395, `src/server`
25,386, `src/shared` 13,433, `src/loginserver` 1,066), plus **125 migrations** across three databases
(76,437 lines in world alone).

---

## THE RULE THAT MADE THIS PASS SAFE, and it must survive into any follow-up

**This project deliberately lands vocabulary ahead of implementation.** `damage_type` declares
`poison`, `electric`, `blood`, `shadow`, `light` and `arrow` while only `magic` is ever produced.
`outcome_kind::satiate_hunger` exists so two vocabularies stay number-identical.
`status_effect_cache_row::magic_protection_pct` rides the wire unread. `spell_outcomes.required_skill_level`
is authored and read by nothing, on purpose.

A pass optimising for "remove what is unused" would strip the design, and **every deletion would look
defensible**. So the test given to all three agents was:

> **Unused AND explained = it stays. Unused with NO explanation = a finding, to report, not to delete.**

All three applied it to their own code, which is the evidence it works:

- The server agent found `faction_count` - unused and uncommented - and left it, noting that its
  neighbour `holiday_count` is equally unused but carries a one-line note.
- The SQL agent found `database::migration_history()` with zero callers and kept it, because
  `.claude/docs/versioning/database_versioning.md:69` names it as the sanctioned read path.
- The client agent kept `make_beam_glow`, `decode_ogg_file`, `cursor_frame_friendly` and four others
  for the same reason, and listed ten more that lack the note.

**Anyone picking up an item below inherits this rule.**

---

## 1. RESOLVED (wave 1, 2026-09-08) - Blizzard is tuned LIVE ONLY. Four values vanish on any `world.db` rebuild

**RESOLVED.** The recommendation below was carried out: `stage/server/db/world/0107_blizzard_geometry_recorded_from_live.sql`
(`-- release: 0.1.1-alpha`) records the live four as canonical - two guarded UPDATEs, `spells`
(`blizzard`: 1 / 1 / 13) and `spell_outcomes` id 3 (`radius` 1). Verified 2026-09-29: the migration file
exists with those values; no later world migration (0108-0118) changes Blizzard's geometry columns; and
the live `bin/server/data/world.db` reads `area_x_tiles` 1, `area_y_tiles` 1, `line_length_tiles` 13,
outcome 3 `radius` 1, with `schema_migrations` recording versions 107 and 108 (`backfilled = 0`, so 0107
ran for real) and 118 as the newest. The text below is kept as the record of why.

**The only item here with a deadline.** `world.db` is never written at runtime (no `world.insert/update/remove`
anywhere in `src/`), so replaying all 106 migrations into a fresh database must reproduce it exactly.
It does, for 50,794 gameobjects, 830 teleports, 101 creatures, 64 spells, 116 outcomes, 18 statuses and
448 localization rows - **except four values, all Blizzard**:

| | live | migrations (0055) |
|---|---|---|
| `spells.blizzard.area_x_tiles` | **1** | 3 |
| `spells.blizzard.area_y_tiles` | **1** | 3 |
| `spells.blizzard.line_length_tiles` | **13** | 9 |
| `spell_outcomes` id 3 (blizzard o3) `.radius` | **1** | 3 |

Someone narrowed the splash box from 7x7 to 3x3 and lengthened the corridor from 8 steps to 12, on the
live rows, and never wrote the migration. Every migration naming blizzard was traced (0076, 0084, 0086,
0087, 0090, 0092) and none touches geometry; 0101 even records that it verified it had **not** changed
Blizzard's geometry columns.

**The live values are the correct ones.** They are what has been played and tuned all branch, what the
changelog describes as *"Blizzard's ice reaches as far as you are allowed to aim it"*, what decision
4.64 was written against, and a backup set from 2026-09-06 is labelled `blizzard-line-length-13`.

**Recommendation: world migration 0107 recording the live four as canonical.** Not a revert.

**Why nothing detected it:** append-only integrity is perfect - all 125 migrations checksum-match what
`schema_migrations` recorded. This was a change made *outside* the migration system entirely, which is
the one thing the checksum cannot see.

---

## 2. Correctness decisions

### 2a. `hunger_percent_per_stamina` - the two defaults disagree

*FIXED (checked 2026-09-29): both defaults are 0.05 (`app.cpp` `default_config()`, `combat_config.h`). Not ticketed.*

`app.cpp`'s `default_config()` says **0.1**. `combat_config.h` says **0.05**, with a dated comment
explaining the halving ("because passive regen now also charges hunger"). The live
`bin/server/worldserver.json` has 0.05.

**So a server started with NO config file burns hunger at twice the documented rate.** One of the two is
wrong. Reading: `combat_config.h` is canon and `app.cpp` was not updated. Left alone because it changes
fresh-install behaviour.

### 2b. `cell_int` vs `std::get<>` - a defensible split that is written down nowhere

*Not ticketed (2026-09-29): a standing design question, not a task; the header now states the split (5k).*

`src/shared/db/cell_readers.h` claimed *"server services share it instead of re-declaring it."* False:
`world_runtime.cpp` (`as_int64`, ~90 row reads), `map_service.cpp` (`as_int`) and `loginserver/accounts.cpp`
(~15 raw `std::get<>`) all re-declare it.

The real shape is a **deliberate split**: every CONTENT loader uses the tolerant readers, every
PLAYER/RUNTIME path uses strict `std::get` + `row.at()`.

**Both failure modes are real, which is why this is a decision and not a cleanup:**

- `cell_int` returns **0 for a missing column** where `row.at()` throws. A dropped or typo'd column
  stops being a loud failure and becomes a stat, level or quantity of 0 written back to `player.db`.
- A `bad_variant_access` escaping the tick loop kills the **whole world server**.

The header now records the split as a rule rather than the false claim. **What is still open is whether
the split is right.** Note in its favour: live NULLs exist (`spell_outcomes.item_id` and
`status_effect_id` are NULL on all ten seeded summon rows) and those columns ARE read through the
tolerant path, so the split is currently doing its job.

---

## 3. Structural - the two files that carry a quarter of the project

`world_runtime.cpp` is **16,029 lines** and `in_game_screen.cpp` **12,971**. Both were analysed the
same way: for each candidate seam, how many file-private symbols would have to be promoted into a
shared header. **That number, not the unit's size, is the cost.**

### 3a. `world_runtime.cpp` - start with the self-tests

The `DEF_CLAUDE_TESTING` self-tests are **2,312 lines (14.4%)**, all `static`, all called only from
`app.cpp`, **none called from inside the file**, and every declaration already lives in
`world_runtime.h`'s testing block. Moving them to `world_runtime_self_test.cpp` is a **cut-and-paste
with no header change at all.**

Every other seam is expensive for one specific reason: the file holds **66 namespace-scope `constexpr`s
and 19 file-local helpers** in two anonymous namespaces, and several of those constants carry comments
explaining precisely why they are file-private rather than data. A split promotes all of it.

If more is wanted after the self-tests: **ground fields (1,014 lines)**, then **chat + npc dialogue
(477)**. Spells (3,718) is the largest and the *worst* candidate - `resolve_spell_cast`,
`apply_spell_beat` and `apply_field_cell_tick` share the tile/strike key packers and the whole
diagnostic vocabulary.

**Risk to state plainly:** a split is compile-checked, not behaviour-checked. The self-test checks
cover the pure rules, not the wiring - a beat schedule assembled in a different translation unit still
passes every one of them. (This paragraph used to quote a count of 401 as though it were a live figure;
nothing counts checks - `world_self_test_verify.ps1` only greps for FAIL and PASSED - so the number was
never a guard, and the file has grown well past it. Corrected 2026-09-15.)

### 3b. `in_game_screen.cpp` - start with the spell client, NOT the testing block

*Ticket: HB-0108.*

The client measured every seam against its 121 file-private symbols:

| candidate | lines | must become shared |
|---|---|---|
| **spell client** (`arm_spell`..`handle_status_effects`, 21 fns) | **1005** | **1** |
| shop + drop + quantity dialogs | 373 | 1 |
| status auras + overlays | 569 | 3 |
| debug overlays + FPS counter | 597 | 4 |
| trailing `DEF_CLAUDE_TESTING` block | 470 | 6 |
| `poll_network()` | 1060 | 3 |
| `update()` | 755 | 13 |
| `render()` | 1391 | **25** |

**The server file's lesson does not transfer.** Here the testing block needs six shared symbols while
the spell client needs exactly one - `constexpr double milliseconds_per_second = 1000.0`, which is
separately declared in five client files anyway.

Recommended order:

1. **`in_game_screen_spells.cpp`** - 1005 lines, 21 contiguous functions, one shared constant, header
   untouched.
2. **`hud_layout.h`** - the seven HUD geometry helpers are the *only* thing blocking both the
   debug-overlay TU (597) and the testing TU (470). One small inline header unblocks ~1,070 lines.
3. **`in_game_screen_shop.cpp`** - 373 lines, a warm-up rather than a win.

**Do not start with `render()`.** Biggest single function, most tempting, 25 promotions - the exact trap
the server file had. The four giants (`render()` 1391, `poll_network()` 1060, `update()` 755,
`handle_event()` 414) are 3,620 lines, 28% of the file.

`in_game_screen.h` is a separate and larger problem: 2,098 lines, ~1,840 of them one class with 25
nested types. Nothing above touches it.

---

## 4. Dead weight - each needs a yes/no, none is urgent

### 4a. 72 dead keys in `data/lang.json` (13% of 565)

*Ticket: HB-0111 (2026-09-29: the `charsheet.*` group is in use again, so that row no longer holds).*

Three retired features left their strings behind. **None carries an explanatory comment**, so by the
rule above they are findings, not deletions.

| group | keys | why |
|---|---|---|
| `test.*` | 24 | the retired dev test screens |
| `charsheet.*` | 19 | an earlier character-window design |
| `settings.opt_fps_cap_*` + 2 rows | 19 | FPS cap replaced by `refresh_rate`; retirement is documented in `.claude/design/decisions/rendering.md` (one render-rate setting), the strings were never swept |
| `settings.opt_scale_175/200` | 2 | the UI-scale ceiling dropped to 150% on 2026-09-08 |
| misc | 8 | `npc.action.buy/chat/sell`, `shop.cost`, `shop.durability`, `shop.sold_full`, `charselect.empty`, `charselect.deferred`, `login.connected`, `world.exit_hint` |

**Nothing is missing** - all ten apparent gaps are false positives (agent-bridge widget ids, include
filenames, a `std::format` prefix).

### 4b. `tile_registry` / `object_registry` - dead CLASSES, not just unused

*Tickets: HB-0109 (the client's include swaps), HB-0110 (the dead classes).*

**No C++ caller anywhere in `src/`.** Every client include of those headers is for the *free* parts
(`tile_pixels`, `tile_registry::none`, `tile_sheet_cell_of`, `object_sheet_cell_of`). Grepping for
`object_registry::`, `tile_entry`, `object_entry`, `get_or_add`, `entry_of` returns nothing outside the
registry files. `assetc`, the tool that wrote them, is gone from `src/tools/`; the `.json` files are now
read by three PowerShell scripts. So `object_registry.cpp` (144 lines) and `tile_registry.cpp` (130)
compile into `shared.lib` with no reader.

**Do not merge them.** The useful change is a **split**: `tile_pixels` and the two `*_sheet_cell_of`
helpers are the live half, and they currently drag `<filesystem>`, `<map>`, `<optional>`, `<string>` and
`<vector>` into eleven client translation units so that `light_field.h` can have
`constexpr int tile_pixels = 32`. A `tile_geometry.h` cuts that. Server-agent work (`src/shared`).

Both headers also describe the append-only registration pipeline in the present tense. Nothing
registers anything any more.

### 4c. `gamedata.spawned_creatures` - four dead columns, a flag nothing sets, an unusable index

*Ticket: HB-0146 (the `dead` read). The four columns and the index were dropped by gamedata 0008.*

4,709 rows.

- `ai_state`, `target_guid`, `respawn_at`, `last_damaged_at`: never written, never read, all four at 0
  on every row. No migration explains them.
- **`dead` is read but never written.** `world_runtime.cpp` skips rows where `dead != 0`; nothing sets
  it - corpses are `remove()`d. **That branch cannot execute.**
- Migration 0001's header states *"a dead one respawns once `respawn_at` passes."* There is no respawn
  timer; respawn tops each spawn up to its limit at boot. The header describes a replaced design and
  the columns are its residue.
- `idx_spawned_creatures_map` can never be used - the only read is a full scan.

Correcting the record needs a migration (drop the columns, or a comment-only correction).

### 4d. `localization.date_updated` - unread, and seven migrations keep maintaining it

448 rows, `NOT NULL`, **no code anywhere reads it**. Yet 7 migrations carry 24 `UPDATE`s restamping it,
and every new localization row hand-writes a `strftime` for it. It cannot even serve as a cache key -
the content cache hashes the serialized blob. This one does not break anything; it taxes every future
authoring pass forever.

### 4e. Twelve of eighteen explicit indexes cannot be used by any query the access layer can emit

The layer supports equality `WHERE` only - no `ORDER BY`, no ranges.

- **world (8 of 11)**: `idx_creature_spawn_members_spawn`, `idx_creature_spawns_map`,
  `idx_npc_greetings_creature`, `idx_npc_offerings_creature`, `idx_npc_talk_choices_node`,
  `idx_npc_talk_choices_next`, `idx_shop_items_shop`, `idx_spell_outcomes_set`.
- **player (2 of 4)**: `idx_player_items_account`, `idx_character_spells_account`.
- **gamedata (2 of 3)**: `idx_ground_items_map`, `idx_spawned_creatures_map`.

Earning their place: `idx_gameobjects_map`, `idx_map_spawn_points_map`, `idx_map_teleports_source`,
`idx_characters_account`, `idx_player_items_character`, `idx_buyback_history_character`.

Low cost today - these tables are small and read once at boot - but each one **implies a query shape
that does not exist.**

### 4f. Smaller items

- **`archetype_presets.lang_id`** (FIXED: dropped by world 0108) - five rows holding `archetype.warrior` etc. Unread and mechanically
  derivable: the column is `code` with a fixed prefix, and the client resolves names through
  `loc_archetype` keyed `archetype.<code>.name`.
- **`faction_count`** (`src/shared/game/entity.h:28`) - **HB-0150** - unused **and** unexplained. Wants either
  `holiday_count`'s one-line note or removal.
- **`shop_dialog`'s three dead `DEF_CLAUDE_TESTING` hooks** (**HB-0112**) - `preview_confirm`, `preview_repair_item`,
  `set_force_sell_cue` have zero callers, and their comments claim a bridge-capture capability that does
  not exist (no bridge command reaches them). Residue of the retired capture harness. **Open question:
  wire them to the bridge, or delete them?**
- **Ten unused-and-unexplained client symbols** (**HB-0113**), listed in the client pass: `entry_level_dy`,
  `creature_name_color`, `male_sex`, `chat_picker_pad_right`, `parchment_ink`, `parchment_value_ink`,
  and the member functions `item_catalog::get_by_model`, `map_environment::listed_count`,
  `dialog_manager::is_registered`, `light_emitters::find_tile`, `light_emitters::any_tile_lights`,
  `sound_manager::device_ready`, `sound_bindings::creature_count`/`event_count`.
- **Character select with no character: `Start` and `Delete Character` still report enabled** (**HB-0104**; test agent,
  2026-09-29, P4 session). Deferred by the user, with the fix decided: "darkening the sprite would make it look
  disabled and not take any action when clicked" - both buttons draw darkened and ignore clicks while the selected
  slot is empty. Client work.

---

## 5. Verification tooling - it reports PASS when it has proved nothing

**This section is the most alarming thing the pass found after item 1**, because it undermines the
evidence every other change rests on.

### 5a. `db_migrate_verify.ps1` tests one of three databases

*FIXED (checked 2026-09-29): it covers world, player and gamedata, plus the X1-X13 cross-schema checks.*

It boots the **login** server, whose config declares `databases = { player = ... }` only. It exercises
12 player migrations. The 106 world and 7 gamedata migrations are staged into the test dir and **never
opened**. It exits 0 having proved nothing about `world.db`.

### 5b. `world_boot_verify.ps1` reports PASS on a server that never served

*FIXED (checked 2026-09-29): its own ports (18192/18292/18392), asserts the post-bind `listening` line, fails on ERROR.*

Two independent findings on 2026-09-08 explain each other:

- **`world_boot_verify.ps1:54` hardcodes 18201** - the same defect as bug 0011, filed against
  `handoff_verify.ps1`. With the dev servers up the test server cannot bind.
- **Every line the script asserts on is logged during CONSTRUCTION**, before `run()`. So the bind
  fails, `run()` returns early, and every string the script looks for has already been printed.

It printed `PASS: world registry seeded...` while its own log held
`[ERROR] world: inter-server listen failed on port 18301`. **It passes precisely when a developer is
most likely to run it.** Bug 0011 has been amended with this.

(`world_self_test_verify.ps1` does NOT share the fault - it writes the same port but `--self-test`
never opens a listener. Clean by luck of the code path, not by design.)

### 5c. The runner detects an EDITED migration but not a DELETED one

*Ticket: HB-0143 (now a Schemata requirement).*

`reconcile_history` warns when a file's checksum differs from what was recorded. It cannot notice a
file that is **gone** - deleted migrations never enter `steps`, so their history rows are compared
against nothing. **Deleting a migration is the more destructive half of the append-only violation and
it is the half with no detector.**

Same shape: nothing warns when `PRAGMA user_version` is **ahead** of the highest migration file - an old
binary against a newer database. 0078 spends forty lines reasoning about that hazard; the runner does
not mention it.

### 5d. The header lint is weaker than the runner

*FIXED (checked 2026-09-29): the lint reads only the leading comment block.*

`db_migrate_verify.ps1` matches `-- release:` **anywhere** in the file. `parse_release_declaration`
accepts it only in the **leading** comment block. So a file with the header below its first statement
passes the lint and is recorded `unspecified`. Anchor the lint to the leading block.

Cheap static lints it could add without booting anything: `NNNN` gaps and duplicates across all three
dirs, and a leading-block `-- release:`. All three are clean today.

### 5e. No server change can be tested against a real client without deploying to the live pair

*Ticket: HB-0145.*

`src/client/server_request.cpp:13` uses `127.0.0.1` with a compile-time
`hb::shared::net::login_server_port` (18100). The live login server holds 18100, so a parallel stack on
another port is **unreachable by any client**, and the only stack a client can reach is the live pair.
This is why the invisibility chase-break shipped `unverified` at the behavioural level.

### 5f. RESOLVED 2026-09-29 - `dev_servers.ps1` killed every world/login server by name

`src/tools/scripts/dev_servers.ps1:125-127` stops ALL `worldserver`/`loginserver` processes at startup, so a
restart kills an agent's throwaway `*_verify.ps1` instances on other ports mid-run (the PM held a restart for
this during db_off_tick P2). Fixed: it now stops only processes whose `Path` is `bin/server\<name>.exe`.

### 5g. Agent-bridge gaps seen by the test agent (2026-09-29, db_off_tick P2 verification)

Filed as tickets for the next patch (user, 2026-09-29): login-socket journalling (T1), arrival time on every
received message (T2), modal popups in `hb_widgets` (T3) and a walk-to-tile command (T4) - `plans/next_patch.md`.
Those are now HB-0100..HB-0103; every other bullet below carries its own ticket id (2026-09-29).

- **HB-0118** A minimized client window makes `hb_screenshot` return stale frames with no error; `hb_get_state` or the
  screenshot reply should carry the window state.
- **HB-0120** (discover half fixed) `hb_clients discover` kept a stale, unreachable `t1` (port 8795) that became the default client.
- **HB-0119** `hb_batch` returns only a `saved:` path, never the screenshot inline - one extra call per look.
- **HB-0121** In a monster field `entity_moved`/`entity_stopped` overflow the journal (487 rows / 70 s, 15,916 evicted);
  a per-object last-position read would make client-vs-DB position checks cheap.
- **HB-0131** The town map's 120 aggressive slimes kill a level 1 warrior in ~50 s - matters for combat test setups.
- **HB-0122, HB-0123, HB-0124, HB-0103, HB-0129** A dialog on top swallows `hb_click_widget` clicks on covered widgets and still returns ok; an unknown
  widget id aborts a whole `hb_batch` with partial state; inventory/dialog item slots have no widget ids
  (screenshot pixels only); click-to-move reaches ~9x4 tiles, so crossing a town is ~40 clicks (an
  auto-walk-to-tile command would remove it); a second client's bridge takes ~10 s to be discoverable.
- **HB-0100, HB-0125** (P5 live test) Only the world socket is journalled: login/char-select traffic (`cache_sync_request` at login)
  is invisible, so a login-side check needs screenshots plus log hashes; a `net.packet` channel for the login
  socket would fix it. `hb_wait_for` with `since:0` returns the whole journal trail (596 lines, over the tool's
  token cap) - omit `since`.
- **HB-0102, HB-0125, HB-0120, HB-0103, HB-0131** (MySQL P5 session) Modal popups ("Account created!", "Character created", "The character has been deleted.") are
  not in `hb_widgets` - a synthetic `modal.ok` id would fix it; `hb_wait_for` on a busy channel returns 260+ trail
  lines (a `trail: false` option); `hb_clients` keeps re-registering a stale `c1` after `forget`; no "click tile
  (x,y)" projection helper (tile pitch differs per axis, ~76 x 55 px at 1920x1080), which makes long walks costly;
  the magic shop (Gandalf, `wzdtwr_1`) is 220+ tiles through slime-dense aresden, so a spell-learn test needs a
  seeded teleport or safe route.
- **HB-0130** (P5 live test, tooling) `Invoke-HbMysql` is documented SELECT-only but runs an UPDATE without complaint - a
  read-only guard plus a separate write helper would be safer; backticks around the reserved `key` column are
  eaten inside a PowerShell double-quoted string (use an alias, `l.key`).

### 5i. RESOLVED 2026-09-29 - `build/generated` was shared by Debug and Release (found by the P4 server agent)

Fixed: the hash header is `build/generated/<Configuration>/hb_schema/`, ahead of `build/generated` in both
servers' include paths; `build_id_generated.h` does not vary by configuration, so it stays shared. Side
finding: a COMMENT edit in a shared header hb_schema includes (`protocol.h`) moved both library hashes
(/Z7 debug info carries source checksums), so "the hash moves with the schema, not with shared" holds for
link-time content only - sql's call whether that matters. Also seen on the rebuild: client
`say_bubbles.cpp(192)` warning C4189 (unused local `current`), pre-existing, visible only on recompile.

Original finding:

`hb_schema.vcxproj`'s post-build writes `build/generated/hb_schema/hb_schema_hash.h` with the hash of the
config that built LAST; server/loginserver/shared all include one `build\generated`. A server-only build of
the other config then compiles the wrong hash, and its world refuses its own login at the link check (both
Release P4 load arms failed this way). Fix (PM, after P4): generate into `build\generated\$(Configuration)`
and put that ahead of `build\generated` in the consumers; check `build_id_generated.h` for the same issue.

### 5h. Game findings from the P3 live test (2026-09-29) - unrouted

*Every bullet is now a ticket (2026-09-29), id at the start of each.*

- **HB-0132** Monsters drop no gold or items: `creature_service.cpp` loads `gold_min`/`gold_max` and nothing grants them.
- **HB-0133** Selling meat at the smithy (quantity prompt -> Sell) did nothing and logged no `shop audit` line - a silent
  refusal or a bug, unverified which.
- **HB-0134** Dragging a stack onto another of the same item does not merge them (they overlap); stacks merge only on pickup.
- **HB-0135** A stackable's `current_durability` NULL becomes 0 after a load and save (gold) - probably harmless.
- **HB-0136** A potion's `healed 33 -> hp 78/78` log line appeared when HP was already full - possibly misleading.
- **HB-0137** (P4 live test) Consuming from a stack resets its `usage_count` to 0 (seeded 1 -> 0 on the first use) - intended?
- **HB-0133** (P4 live test) Marta refused to buy bread and meat with an `action_notice` and no server log line.
- **HB-0102** (P4 live test) After a refused enter, every char-select widget shows disabled, the dialog's dismiss path included.
- **HB-0102, HB-0126, HB-0127, HB-0128** (P4 live test, bridge) Modal notices ("Could not enter the world", "Character could not be deleted") are not in
  `hb_widgets`; `hb_wait_for` on `state screen` dumps a 20-line font-cache block per wait; `hb_probe` cannot hit an
  NPC because its hit point sits above the tile centre; an open big map silently swallows world clicks.
- **HB-0105** (MySQL P5 session, 2026-09-29) The bag's gold label loses its leading digit: 5000 reads "000", 4820 "820",
  4920 "920" (confirmed against `player_items`). The gold sat at seeded position (10,10) on the bag's left edge, so
  it may be clipping for an item placed there - unproven either way; seeded (10,10)/(40,10)/(70,10) items also draw
  on the bag's top clasp. Client.
- **HB-0104** (MySQL P5 session) After deleting an account's last character, char-select's `hb_widgets` still reports Start and
  Delete Character enabled and slot0 on over an empty list (widget values only; not clicked). Client.
- **HB-0106** (MySQL P5 session) The connection-lost dialog is centred horizontally but its centre sits ~26 px above the screen
  middle at 1920x1080 (likely centred in the view above the HUD band, `dialog_view_height`) - confirm intended.
- **HB-0138** (MySQL P5 session) Login tick hitches of 176 ms (first login) and 80 ms, and two client connect/disconnect pairs
  logged for one login.
- **HB-0139** (P5 live test) World tick hitches of 60-110 ms in the `sim` phase (nine between 21:21:18 and 21:22:26, Debug)
  while one client stood in town among the slimes; `cache recheck 0 ms` in each, so not P5 - unmeasured.
- **HB-0107** (P5 live test) The new-account password field accepts 12 characters but shows 10 asterisks. Confirmed by the
  client agent the same night: the field silently cuts a password to 10 characters (its 12-character test
  password was stored as 10), with no hint to the player.

### 5l. `db_snapshot.ps1` guards and restores (found 2026-09-29, sql P5 audit X5/X6) - PM

*Tickets: HB-0141 (the guard), HB-0142 (the orphan check).*

- Lines 41 and 112 refuse an `hb_prod_*` restore target, but since 2026-09-29 PROD's schemas are `hb_world` etc.
  on another MySQL server: the guard matches nothing, and PROD protection is now "which server", not "which name".
- A restore replays mysqldump's `SET FOREIGN_KEY_CHECKS=0`, so a restored set can hold rows no key checked (a
  player dump restored over a world that lost an item). Add an orphan check after a restore.

### 5k. `cell_readers.h` header comment is stale (found 2026-09-29, server agent) - sql

*FIXED (checked 2026-09-29): the header now describes the `row_set` readers on hb_world and states the split.*

It still describes the map-per-row readers and SQLite storage classes; since 4f43272 the readers take a
`row_set` row plus a column position, on MySQL. Fix with the next sql touch of `src/shared/db`.

### 5j. `world_boot_verify -Configuration Release` can never pass (found 2026-09-29, PM)

*Ticket: HB-0140.*

`--run-seconds` is parsed only under `DEF_CLAUDE_TESTING` (`src/server/app.cpp:386`, `src/loginserver/app.cpp:706`),
so a Release pair ignores it, runs until the 600 s timeout and the script FAILs. Measured on the rc.11 + P5 Release
build: both servers booted clean (serving, 4,684 creatures landed, hello agreed, no ERROR), then timed out. Fix
(project): either drop the Release option, or in Release stop the pair itself after it reports SERVING.

---

## 6. What the pass BUILT (for context - no action needed)

Server: -199 lines. 26 copies of the self-test reporter collapsed to one shared
`hb::shared::util::self_test_checks`; the eight formula term keys behind one `stat_term_value()`;
`begin_creature_swing` and `next_bag_slot` extracted; `entity::start_move` delegating to `slide_to`; a
**dead `combat.attack_cooldown_ms` config key** replaced with the `attack_swing_ms` it should always
have been; twelve contradicting comments corrected; eleven bare `1000.0` divisors named.

Client: 57 files, +223/-283. `draw_backdrop_flames()`, `apply_item_definition()`,
`dialog::layout_active_page()`, `chat_overlay::append_line()` and `local_time_string()` each collapsed
from two or three copies; four compile warnings fixed; nine contradicting comments corrected; ten stale
`.claude/design/plans/...` citations repointed; **48 unneeded includes removed**, verified against Debug AND
Release because a testing-only transitive include only surfaces in Release.

SQL: `database::select` no longer truncates a TEXT column at an embedded NUL;
`placeholder_list`/`column_name_list` collapsed into one `join_names`; two false header claims
corrected.

Self-tests went **393 -> 401**. The solution builds warning-free apart from vendored zstd link noise.

---

## 7. Clean bills of health - all measured, not assumed

Worth recording, because a findings list read alone gives a false impression.

- **Append-only integrity: TRUE FOR `world.db` ONLY. This bill of health was WRONG and is corrected
  below - see section 11.** All 106 world migrations genuinely checksum-match what was recorded at apply
  time. `player.db` (11 of 12 rows) and `gamedata.db` (7 of 7) are **backfilled**, and a backfilled
  checksum is reconstructed from TODAY's file, so it can never mismatch by construction. Their
  checksums are not evidence of anything.
- **`stage/` and `bin/server/db/` are byte-identical** for all 125 files.
- **No numbering gaps or duplicates** in any database (world 1..106, player 1..12, gamedata 1..7), and
  every migration has a `-- release:` header in the correct leading block.
- **All three databases replay cleanly from zero** - no fresh clone is broken.
- **Every CHECK constraint holds** against live data (57,000+ rows re-inserted through fresh schemas,
  zero violations). `integrity_check` and `foreign_key_check` clean on all three.
- **No orphaned spell data**: no empty outcome set, no unreferenced set, no spell without one.
- **Localization coverage complete** for every status, spell, item, creature, map and dialogue node.
- **No raw SQL outside `src/shared/db/`.**
- **ASCII / `new`/`delete` / `shared_ptr` / `goto` / `printf` / PascalCase scans clean** across all
  server and client files, before and after.
- **No duplicate includes** anywhere in `src/client/`.

---

## 8. Two focused tasks that are not review work

*Tickets: HB-0114 (the renderer wrappers), HB-0115 (the light loops), both `target_patch: backlog`.*

Both were identified, deliberately left, and are one-sitting jobs for someone who can eyeball the
result.

- **`sdl_renderer.cpp`'s eight near-identical draw wrappers** collapse into one private helper taking
  `(blend_id, unsupported_flag&, blend_name)`, ~60 lines. Left because it is the light/blend hot path,
  it is eight functions so doing half is worse than doing none, and there is no way to verify a blend
  change short of eyeballing every effect. The long comments recording real on-screen failures (the
  REV_SUBTRACT trap, the ONE_MINUS_DST_COLOR alpha-factor warning) stay at the call sites.
- **Four copies of the same light loop inside `render()`** (`m_effects` and `m_spells` x spill-tier and
  core-tier), ~36 lines. Left because the four are not byte-identical - two draw the sprite, two do not
  - so the extraction needs a flag, and **casting a spell over the agent bridge renders no effect**, so
  it could not have been exercised. Worth doing alongside the `render()` split, by hand.

---

## 9. Recorded, no action proposed

- **The seven stats are enumerated in seven places** - `stat_term_value`, `to_wire_stats`,
  `handle_world_enter`, the cap check, `persist_stats`, `handle_allocate_stats`,
  `roll_outcome_magnitude`. An eighth stat means touching all seven. An X-macro or descriptor table
  collapses them but crosses the DB read/write and the wire field order.
- **`str_damage_bonus_bp` is per-mille, not basis points** (`protocol.h:648`, `1000 = +100%`). Renaming
  a wire field is a client contract change.
- **`service_clients`'s 40-branch `else if` chain** on `message_id` would be tighter as a `switch` with
  exhaustiveness checking - but it is the dispatch of every packet.
- **Universal constants declared per-file**: `milliseconds_per_second` in five, `two_pi` in three spelled
  three ways, `rgba_bytes` in three plus a fourth spelling, `view_width`/`view_height` in five and
  fifteen while `application.h` already carries `native_width`/`native_height`. No obvious home; a
  `client/units.h` is a structural decision. **Note this interacts with 3b** - wherever
  `milliseconds_per_second` lands must be reachable from `in_game_screen_spells.cpp`.
- **`player_renderer`'s self-composite pair is intentional** - `draw_equipment` /
  `draw_equipment_self_composite` differ only by `nullptr` vs `&modulate`, but they are `virtual` on
  `entity_renderer` and the split is documented at `entity_renderer.h:141`. Recorded so a future pass
  does not "fix" it.
- **The identity column has three names**: `items.item_name`, `spells.spell_name`, and `internal_name`
  everywhere else. Unfixable append-only; settle on `internal_name` for anything new.
- **`shop-dialog.md` has 8 orphaned citations** and no successor doc: `inventory_panel.h:47`,
  `in_game_screen.cpp:3836/6882/10943/11030`, `in_game_screen.h:1428`, `npc_dialogue_bar.cpp:205`,
  `ui_colors.h:61`. Nearest candidate is `.claude/design/decisions/item-systems.md`. **Needs a target.**
- **Migration churn density**, as context for how item 1 went unseen: 49 of the 106 world migrations sit
  in release 0.1.1-alpha alone, and `spell_outcomes.magnitude_min/max` is rewritten by ten different
  migrations.


---

## 10. What is still open after wave 1

Everything below is client-side or a standing question. Nothing here blocks anything else.

| item | why it is still open |
|---|---|
| **2b** `cell_int` vs `std::get` | The header now documents the CONTENT-tolerant / CHARACTER-strict split as a rule. Whether the split is right is a standing design question, not a task. Currently doing its job - live NULLs exist on ten summon rows and are read through the tolerant path. |
| **3b** `in_game_screen_spells.cpp` | 1005 lines, one shared symbol. Recommended first cut. |
| **4a** 72 dead `lang.json` keys | Needs an `.hba` edit; deliberately not done in a review pass. |
| **4b** client half | `tile_geometry.h` exists and every current includer still compiles. The eleven files that could drop to the light header are listed in wave 1's server report - swap `tile_registry.h` for `tile_geometry.h`, plus a two-token rename at `tile_atlas.cpp:33`, `in_game_screen.cpp:1841` and `:7770`. **Each swap needs a Debug AND Release compile** - some files may be getting `<vector>`/`<string>` transitively from the heavy headers. |
| **4f** `shop_dialog`'s three dead hooks | Wire to the bridge, or delete? Still a question. |
| **4f** ten unused-and-unexplained client symbols | Each wants a note or a removal. |
| **8** `sdl_renderer` wrappers + the four light loops | Both need a human eye on the result; neither is review work. |
| **9** `client/units.h` | Structural. Note `milliseconds_per_second` is the single symbol 3b needs, so its home must be reachable from the new spell TU. |
| **9** `shop-dialog.md` citations | **The doc was RECOVERED, not repointed** - it survived in the gitignored tree, has no successor, and durability/repair is documented nowhere else (zero hits for "durabilit" across `.claude/design/decisions/`). It now lives at `.claude/design/plans/completed/shop-dialog.md`; the eight citations need that path. |
| **9** `str_damage_bonus_bp` | Per-mille, not basis points. Renaming a wire field is a client+server contract change. |

**Held back deliberately, and worth doing next:**

- **An unknown-key warning in `parse_combat_config`.** Wave 1 found a THIRD dead config key
  (`combat.hand_damage`, where the parser reads `combat.hand.base_damage.{min,max}`) after
  `attack_cooldown_ms` and the hunger mismatch. The parser already warns on an unknown stat term; the
  same treatment for an unknown `combat` key would catch this class **at boot from any config**, not
  just a fresh one.
- **A round-trip self-test**: `parse_combat_config(default_config()["combat"])` must equal a
  default-constructed `combat_config` field by field. That is item 2a caught mechanically. It was
  deliberately NOT landed in wave 1 because it was thought to move the self-test count off the 401 that
  guarded the split shipping in the same wave. That guard was imaginary - no script has ever counted
  checks - so there is nothing to re-baseline: land it whenever (corrected 2026-09-15).
- **Two `static_assert`s in `tile_geometry.h`** making the `tiles_per_sheet <= max_frames` convention
  true instead of documented. The margin is currently zero - they are equal.
- **`spawn_npcs` should stop reading `spawned_creatures.dead`** (see section 11). One deletion, and it
  makes the column droppable with no coordination.

---

## 11. CORRECTION: the append-only rule HAS been violated, and the backfill hid it

**Section 7 claimed "all 125 migrations checksum-match what `schema_migrations` recorded. Zero drift."
That was wrong, and the way it was wrong matters more than the fact.**

A history row can be **backfilled** - reconstructed for a database that was migrated before the history
table existed. A backfilled checksum is computed from **today's file**, so it agrees with today's file
by construction and can never report drift. `player.db` has 11 of 12 rows backfilled and `gamedata.db`
7 of 7. Only `world.db` (106 of 106, recorded at apply time) has checksums that mean anything.

**And there is a fingerprint of a real violation that the backfill concealed.** `accounts` is created by
`0001_accounts.sql` and altered by no migration, so SQLite stores its `CREATE TABLE` text verbatim - yet
the live text differs from what today's file produces:

    live:  CREATE TABLE accounts (  id INTEGER PRIMARY KEY,  name ...
    file:  CREATE TABLE accounts (
	id INTEGER PRIMARY KEY,
	name ...

Every `
	` is two spaces in the live copy. **An already-applied migration was re-indented**, and
`0002_characters.sql` carries the same fingerprint. Semantically identical, harmless in effect - and
exactly the violation the append-only rule exists to prevent, invisible because the backfill overwrote
the evidence.

**Proposed third detector, not built (HB-0144):** warn when a database's history is ENTIRELY backfilled, so nobody
quotes its checksums as proof of integrity. Cheap, and it closes the gap that made section 7 wrong.

**The lesson worth keeping:** "the checksums match" is only evidence when the checksums were recorded at
apply time. Ask whether a row is backfilled before treating it as proof - which is precisely what the
new `db_migrate_verify.ps1` does, by asserting `backfilled` is 0 on a fresh database and 1 only in the
phase that deliberately drops the table.

---

## 12. Ticket map (2026-09-29)

Every open finding above became one ticket per distinct fault on 2026-09-29 (`.claude/docs/tickets.md`). Each
was checked against the code that day; the ticket body carries the current `file:line`. The tickets are the
live state from here on.

| section | ticket(s) |
|---|---|
| 3b `in_game_screen.cpp` split | HB-0108 |
| 4a dead `lang.json` keys | HB-0111 |
| 4b client swaps / dead classes | HB-0109 / HB-0110 |
| 4c + 10 `spawned_creatures.dead` read | HB-0146 |
| 4f `faction_count`, shop hooks, unused symbols, empty-slot char-select | HB-0150, HB-0112, HB-0113, HB-0104 |
| 5c deleted-migration detector | HB-0143 |
| 5e client reaches only the live login server | HB-0145 |
| 5g bridge gaps | HB-0100..HB-0103 (were T1-T4), HB-0118..HB-0125, HB-0129, HB-0130, HB-0131 |
| 5h game findings | HB-0102, HB-0104..HB-0107, HB-0126..HB-0128, HB-0132..HB-0139 |
| 5j Release verify | HB-0140 |
| 5l `db_snapshot.ps1` | HB-0141, HB-0142 |
| 8 renderer wrappers, light loops | HB-0114, HB-0115 |
| 9 + 10 `client/units.h`, `str_damage_bonus_bp` | HB-0116, HB-0117 |
| 10 held back: unknown combat keys, round-trip self-test, `static_assert`s | HB-0147, HB-0148, HB-0149 |
| 11 entirely-backfilled warning | HB-0144 |

**Not ticketed, and why** (checked 2026-09-29):

- FIXED in code: 2a (both defaults 0.05), 3a (`world_runtime_self_test.cpp`), 4f `archetype_presets.lang_id`
  (world 0108), 5a, 5b, 5d, 5k, the 5c `user_version` half (moot on MySQL), the 5g discover half, the 9
  `shop-dialog.md` citations (all repointed; `in_game_screen.h:1585` and `world_runtime.h:459` still name the
  file without a path), and probably the 5i `say_bubbles.cpp` C4189 (the local moved inside
  `DEF_CLAUDE_TESTING` and is used - not recompiled to confirm).
- 2b is a standing design question, and the rest of section 9 is "recorded, no action proposed".
