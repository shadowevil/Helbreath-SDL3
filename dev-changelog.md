## Combat stats (HB-0770, HB-0771), UI kit audit fixes and docs tightening (HB-0772, HB-0773)

Combat design and every user ruling: `.claude/design/plans/combat_stats.md`, contract `combat_stats_contract.md` (sect. 4a binding, sect. 4 PM defaults). Rule recorded in CLAUDE.md (user rule, 2026-10-29): a dialog draws its own UI only when that piece could never be used anywhere else.

### Server

**Added**
- One physical resolver (`combat_resolve.h/.cpp`) runs every melee, bow and creature blow in a fixed order: refusals (reach, zone, permission, god mode, arrival grace, invulnerable, leash) before any roll; hit roll (hit ratio vs dodge x 50, clamped 15-99, dodge halved from behind); shield block roll; critical; hit location; percent absorb (shared 80 cap); flat cut; floor 1.
- Hit ratio = weapon mastery + 50 + max(0, DEX - 50) + gear; dodge = AGI x 2 + gear (VIT only feeds life).
- Hit location for players: body 35 / legs 20 / arms 15 / head 10 / shield 20 (the shield share is handed back when none is worn); the struck piece's flat defense cuts, plus 50% of a shield not struck.
- Shield block: `items.block_chance` (the shield's own value at Shield skill 0) plus up to `combat.block.skill_bonus_pct` (50) of itself at full Shield skill, then the % and flat block effects, hard cap 50 (no base cap); shields only, never from behind, bows blockable; a block wears the shield and trains Shield +2. Creatures block only through the new `creature_before_block` hook (none yet).
- Flat defense rolls (user ruling 2026-10-29): each landed blow removes a roll in [max(1, ceil(cut x 33%)), cut], capped at 75% of the blow, then the floor of 1; the shield share rolls inside the cut. Live settings `combat.defense.roll_min_pct` (33) and `combat.defense.flat_cap_pct` (75); the floor helper `game::defense_roll_floor` lives in `shared/game/item.h` so the client's tooltip ranges match the server.
- Player critical: flat max(10, level / 10) plus the worn critical-damage %; creature criticals add no damage (range only). Bow criticals get no hit bonus by default (setting).
- HB-0774: a critical needs 100% mastery (`net::mastery_max`) in the swing's skill, else it goes out as a basic swing or shot and keeps its charge. The skill pick is the shared pure rule `game::swing_mastery_id` (`shared/game/swing_mastery.h`: a drawn bow's skill, else a damaging unbroken weapon's, else Hand to hand), used by the server's hit ratio, mastery training and critical gate and by the client.
- Dodged / blocked outcomes: `swing_outcome` and `ranged_impact.hit` 4 and 5. A dodged or blocked PvP blow still records the aggression mark, and a dodged or blocked blow still provokes the creature (`consider_retaliation`).
- `combat_stats` 0x023A (owner only, 24 bytes): hit ratio, dodge, defense per location (top of the roll), absorb %, block %, critical flat and %, the location-weighted average cut per hit, and the roll-min and cap %; sent at world entry and on change, at most once per tick.
- Item effect kinds 15-22 (on_equip): hit_ratio, dodge, defense, defense %, physical absorb %, critical damage %, block chance, block chance %; boot checks report misplaced combat effects (block on a non-shield, dodge on a shield, a wrong trigger, defense with no hit location).
- `worldserver.json` gains the `combat.hit / location / absorb / block / critical / defense` blocks. The world self-test passes, with a new `combat_resolve` (scripted rolls) and `combat_stats` suite.

**Changed**
- Defense Shield / Greater Defense Shield absorb 10% / 20% of physical damage instead of a flat cut.
- Creature `defense_min/max` became `dodge_min/max` (the 1999 DR they always held); creatures gain `hit_ratio` and a flat `defense` (0).

**Removed**
- `mitigated_damage`, `player_defense`, `creature_defense`, `landed_shot_damage`, the old `combat.defense.k` / `cap` and `critical_flat_bonus` settings, and the two `world_rules` defense fields.

### Client (HB-0772: all 176 audit findings fixed)

**Added**
- Kit pieces: footer band, empty-list notice, label/value row, list row line, field labels, sectioned tooltips + cursor anchor, shadowed pixel text, shared popup message body (`ui_message_popup`), `gold_price` (`ui_gold_price`, moved from the shop).
- Kit pieces: meter row, detail header, placeholder frame, cooldown text, drop cue, section rule, stack count, fit-to-label button width, typewriter caret, scrollbar rail reserve, pane viewport inset. Every piece has its ui-kit catalogue entry.
- `sentence_choice_row` (settings_controls): a sentence with an inline dropdown, optional trailing text and an always-visible explanation of the current choice; the Social pane privacy rows use it (no visible change). Distinct from `settings_row_painter`, which hides the explanation behind a hover marker.
- `row_list` keeps the pointer, so its hover follows a wheel scroll, refill or newly opened page under a still cursor (fixes every list).
- Floating "Miss" (`world.combat.miss`, attacker and target only) and "Blocked" (`world.combat.blocked`, over the blocker, all observers) for melee and bow shots.
- HB-0774: the HUD critical-strike count draws faded (`ui_colors::critical_count_text_dim` / `_shadow_dim`, alpha 110) below 100% mastery in the swing's skill, and the client does not arm or request a critical then (`weapon_mastery_full`, `wielded_swing_item`).
- The character sheet's combat column shows the server's `combat_stats`; the shield tooltip shows Block Chance (the shield's own value).
- One Defense row (the server's average cut per hit) replaces the five per-part rows; hovering it opens a tooltip of each part's lo-hi roll range (Shield only when worn, a single value when lo = hi) and the cap note, drawn by the kit's sectioned tooltip; keys `charsheet.defense`, `charsheet.defense_note`.
- Character window Attributes tab (`attribute_page`, HB-0771): seven -/+ rows, points to spend, Reset and Apply, DEX/AGI hit and dodge hints; the tab title carries the unspent badge and pulses (`tab_strip::set_pulse`, `dialog::set_tab_pulse`); the HUD Character button opens on it while points are unspent.

**Changed**
- Every dialog uses those pieces: one 4 px footer pad, one centred empty notice, gold field labels, the 3-tap kit shadow, edge-flipping spell/status tooltips, message-sized popups.
- Path-choice cards, the settings-screen nav and the login remember box use `row_list` / `toggle` instead of hand hit-tests (bridge `login.remember` now spans the row).
- lang.json templates carry no format specs (9 keys); the code formats the numbers. Added `charsheet.location`, `charsheet.sample_x/y`, `levelup.stat_hint`, `levelup.staged_value`; removed `charsheet.sample_coords`.
- Character tab: the stat columns extend into the freed footer (rows 15 -> 18 px); the right- and left-hand slots swap screen positions (layout only). Bridge: `level_up` replaced by the Attributes tab's `*_plus`, `*_minus`, `apply`, `reset`.

**Fixed**
- Every lang template is filled by `lang::format`, so a malformed translation can no longer throw from `std::vformat`.

**Removed**
- Every screen-local alias of a `ui_colors` entry, nine single-dialog colours, and the per-dialog pane gutter / inset / scroll gutter constants.
- The client-side defense / damage-reduction math and the `charsheet.defense` / `charsheet.damage_reduction` keys.
- `stat_allocate_dialog` (+ `dialog_id::stat_allocate`), the Character footer Level-Up button, the Attributes column category, and the keys `charsheet.attributes`, `charsheet.level_up`, `levelup.title`.

### SQL

**Added**
- `items.block_chance` (shields, 5-20 from 1999 value1 x 20 / 35), `creatures.hit_ratio` (1999 NPC.cfg, all 106), `creatures.defense`, the eight effect descriptions; migrations 0158-0161, the world baseline 0162 (a fresh schema builds in the new column shape), and player 0007 (worn Chain Hose to the bag).

**Changed**
- `chain_hose` (103) moved to the pants slot; `status_effects.defense_bonus` -> `physical_absorb_pct`; `spawned_creatures.defense` -> `dodge`; the item-effect kind CHECK widened to 1-22. `db_migrate_verify.py` passes all 10 steps; the DEV upgrade needed the one-launch `--allow-destructive-schema` (a CHECK on a renamed column).

### Tools

**Changed**
- `extract_world_seed.py` TABLE_ORDER lists the tile-flag and rock-tier tables (the 0162 extraction had put a child before its parent); `forge_drift.py` checks `block_chance`.

### Project (docs, HB-0773)

**Changed**
- Agent briefs: the STOP/SOON/FYI, dev-server, scratch, versioning and reporting blocks are one-line pointers to their owning docs (3.4, 2-project-manager, 1-the-team, 5-versioning, 7-reporting); the shared hooks block is untouched.
- Contradictions fixed to current truth: 3.1 and 4a use the Haiku / Sonnet / Opus tiers; 1-the-team lists client-assets and review; Schemata gaps go as tickets; the training dummy has no fixed tile (no spawn row in hb_world).
- `assets.md` is an index with `assets/{pivots,emoji,forge-and-drift}.md`; `tickets.md` and `database_versioning.md` lose copied procedures and retired SQLite sections; CLAUDE.md tightened (backup + deletes merged, screenshot cap, scratch) with every rule and quote kept.
- Design: 13 shipped plans moved to `plans/completed/`, 6 part-built to `plans/partial/`, new `design/plans.md` index; `spells.md` gains an 88-row decisions index (numbers unchanged); "Split out of" boilerplate in 43 files and Schemata R34-R44 copies replaced by pointers; the 18 `bugs/` files carry a fixed/open/unknown status line.
- References to the moved plans repointed in docs, briefs, tickets and tools (`repoint` is bytes-preserving); migrations keep their old paths (append-only).
