# Item requirements and full swing - contract (HB-0775)

Binding for the sql, server and client agents. User rulings 2026-10-29; the full wording is in ticket HB-0775.

## 1. Data (sql)

- `items` gains `required_level`, `required_str`, `required_dex`, `required_spi`, `required_agi`. All are INTEGER NOT NULL DEFAULT 0, where 0 means no requirement. Check ranges: level 0 to 160 (the shipped `experience.max_level`), each stat 0 to 200 (the per-stat cap). They sit in the item's restriction group, beside `sex_restriction` and `faction_restriction` (columns are grouped by purpose, never appended).
- Seed: the user-approved table `.claude/scratch/pm/HB-0775/requirements.tsv`. Use the level, str, dex, spi and agi columns. `str_equip_min` is derived and never stored.
  The six angel pendants (items 62-67) carry no requirements (user, 2026-10-29: "the pendants do not have stat
  requirements, they are primarily stat boosters"); stat bonuses come in HB-0776.
  Bows put AGI first, then STR, then DEX (user, 2026-10-29: "agility should be main stat requirement for bows. Then
  str, then dex"). In the table, AGI takes the 1999 STR value, STR is 60% of it and DEX 40%, rounded to 5.
  - Floor rule (user, 2026-10-29: "Minimum stat requirement is whatever the authored setting is for starting stat values. Which right now is 10, so anything below that value should not show up"): a stat requirement below `net::character_stat_base` (10) is stored as 0. A melee weapon's `required_str` is stored as authored even when its half is below 10, e.g. long_sword keeps 14.
- New migrations carry the `-- release:` header; existing migrations are never edited. A fresh schema must build in the new shape.

## 2. Rules (shared, server enforces)

These live in ONE shared header in `src/shared/game/`. The client and the server both call it; neither keeps a copy.

- **Full computed stat** = base + gear + status bonuses. That is the value every requirement is checked against.
- **Hard requirements:** level, dex, spi and agi on every item, and str on every item that is not a melee weapon. A requirement R is met when stat >= R. A requirement below `character_stat_base` (10) never applies.
- **Melee weapons (full swing):**
  - Equippable when STR >= max(ceil(R / 2), character_stat_base).
  - `swing_slow_fraction` = 0 at STR >= R, and the setting `combat.full_swing.slowest_pct / 100` (default 50) at the equip minimum. It is linear in between and clamped.
  - A melee weapon is the swing pick in `game::swing_mastery.h` (a damaging, non-ranged weapon).
- **Swing timing (wind-up only):**
  - The full swing is `combat.attack_swing_ms` (S), with the impact at `attack_impact_fraction` (f, 0.45).
  - A slow swing is S x (1 + k), where k is `swing_slow_fraction`. All of the extra time goes into the wind-up: impact = f x S + k x S, and the follow-through is unchanged at (1 - f) x S.
  - The art plays frames before the impact frame slower and the rest at normal speed, so the impact stays on the same art frame.
  - This gives the server's swing floor and impact delay, and the client's animation.
- **Stats fall below a worn item's requirement** (for a melee weapon, below its equip minimum): the item moves to the bag, or drops at the player's feet when the bag is full. The event message is "<item> was unequipped due to stat requirements not met." Re-check whenever the full stats can change: stat reset or allocation, gear on or off, a status gained or lost, a level change.
- **Equip refused:** the server refuses and tells the client why (which requirement). The client pre-checks, using the same shared rule, so the player gets the message immediately; the server decides.

- **AGI scales bow damage** (user, 2026-10-29: "Agility should increase dodge, and bow damage"; supersedes the
  2026-10-06 "No stat scales a shot"). It works like STR on melee: `stat_ramp(full AGI) x combat.agi_damage_bonus_max`
  (default 0.5; user: "200 AGI should offer 50% more weapon damage"), applied after falloff and before armour. STR's melee bonus stays at
  +100% (user: "Melee lacks the range, so it gets the higher brute damage"). Dodge already scales with AGI (`combat.hit.dodge`).

## 3. Wire (server <-> client agree the exact placement BEFORE writing it)

- The item cache row appends the five requirements: u8 level and u8 per stat.
- The client must learn the live `combat.full_swing.slowest_pct`, through whatever message already carries `attack_swing_ms` / world rules.
- Observers need each swing's slow fraction. The existing swing/attack broadcast gains a u8 `swing_slow_pct` (0 = full swing). Bundle it into that packet; no new message flood.
- The equip-refused reason and the auto-unequip event both travel as codes plus ids. The client renders them from lang.json. The item name is cache content, shown RAW.

## 4. Client

- **Tooltip "Requires" rows:** a requirement below 10 (stored 0) is not shown. An unmet requirement is drawn in red.
- **A melee weapon's STR shows `Strength <equip min> (<full swing>)`,** e.g. "Strength 52 (104)", with the equip min clamped up to 10. The full-swing value is dimmed while the player's swing is slow.
- **Wind-up stretch:** own and observed swings stretch only the frames before the impact frame.

## 5. Tools (PM)

- The item Forge gains the five fields plus the missing `block_chance`, and is resynced from the game DB.
- forge_drift reports 0 differences after the resync, apart from the known draft 0115.

## 6. Round 2 (user hand test, 2026-10-29) - supersedes the matching lines above

- **10 is the minimum, so 10 is hidden** (user: "Primitive Battle Staff requires 10 spirit and 10 strength, those
  should be hidden because 10 is the minimum"). `stat_requirement_applies(R)` becomes `R > character_stat_base`.
  A melee weapon's STR still shows when R > 10 (long_sword "Strength 39 (78)").
- **Full swing is 1999 `m_cSpeed x 13`** (user: "Flameberge ... In the 1999 game, it's 130 to full swing"; 1999
  HGServer Game.cpp: swing speed = m_cSpeed - STR / 13, full at 0). Every melee weapon's `required_str` is re-derived
  as speed x 13 (capped 200); the equip minimum stays max(ceil(R/2), 10). The tools keep their old values so a new
  character can still gather: hatchet 14, pick_axe 0. Table: `.claude/scratch/pm/HB-0775/full_swing_rederive.py`.
- **Three more stats: VIT, INT, MAG.** Columns `required_vit`, `required_int`, `required_mag` (0-200, default 0),
  so the group holds all seven in canonical order: `required_level, required_str, required_vit, required_dex,
  required_int, required_mag, required_spi, required_agi`. Hard requirements, like DEX / SPI / AGI. Battle mages
  need them (user: "most battle staffs will require low-mid str, mid-high int, low-mid magic, mid dex/vit").
- **Magic wands** (sub-type `wand`, worn in the right hand) need Magic (user: "Magic only") and a hard STR 14
  (user: "Magic wands should require intelligence/magic to wield with a minimum of 14 strength"). Their proposed
  SPI values move to `required_mag`; SPI goes to 0. A magic wand is NEVER a full-swing weapon: its STR is a hard
  requirement. One shared predicate `is_magic_wand(item_sub_type, equip_position)` = sub-type wand AND equip
  position right_hand.
- **Battle staffs are not wands** (user: "they are staffs that cast spells on attack"): sub-type `wand` worn
  two-handed; they ARE melee (full swing). Primitive weapons equip at level 1: primitive_battle_staff and
  primitive_short_bow carry no requirements.

### Wire (round 2, fixed by the PM)

- Items cache row: three more u8 appended after `required_agi`, in this order: `required_vit`, `required_int`,
  `required_mag` (fixed part 55 -> 58 bytes, plus the name). Read unguarded, like the first five: the cache is
  content-hashed and refetched whole on a mismatch, and a stale on-disk blob from an older layout reads as empty.
- `requirement_kind`: 6 = vitality, 7 = intelligence, 8 = magic. Check order: level, STR, VIT, DEX, INT, MAG,
  SPI, AGI (the canonical stat order). Notices: 66 `equip_requires_vit`, 67 `equip_requires_int`,
  68 `equip_requires_mag` (65 stays the auto-unequip). Same `action_notice.required_value`.
- Shared field names: `requirement_stats` and `item_requirements` gain `vitality`, `intelligence`, `magic`; item
  rows (server `item_definition`, client `item_cache_row`) gain `required_vit`, `required_int`, `required_mag`.
