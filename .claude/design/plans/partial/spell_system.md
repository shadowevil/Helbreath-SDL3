# spell system

> **Evidence document.** The plan `.claude/design/plans/partial/spells.md` wins where they differ (later, carries the user's decisions); this file is the cast pipeline, the `spells` table and the 1999 mechanics.


Architectural review and design for magic: the cast path, the `world.db` spells table, INT
requirements, real damage, and the multi-hit spells. **Built 2026-09-06..08 (as written 2026-09-04: no code yet)** - it was
the agreed shape before implementation, in the manner of `.claude/design/combat_design.md`.

The principle that decides every question below is the user's, stated 2026-09-04 and binding:

> **The client is the renderer, the server is the composer.**

Applied to spells: damage, hit counts, timing, range, cost and who is affected are server data or
server decisions. The client asks, renders what it is told, and decides nothing about outcome. Its
corollary, carried over from the chat work: **the seed writes the defaults, the renderer does not
hold them.** Where a client constant is currently the source of truth for something the server should
state, this document names it as a finding rather than a design.

_KEPT WHOLE (documentation_standards sec. 1/6). This is one continuous argument, not a set of
independent lookups: the schema in sec. 4 is only defensible from the 1999 findings in sec. 2-3, and
the wire in sec. 6 only from the schema. Splitting it would mean opening three files to answer one
question. Revisit if the seed data (sec. 4.6) ever grows into a table listing all 66 rows - that part
is a lookup and would split cleanly._

**Contents**

1. What exists today - the honest state of the cast path
2. What the 1999 original actually does - the oracle, measured
3. Multi-hit spells - Blizzard, Earth Shock Wave, and the rest
4. The `world.db` spells table
5. The content cache: `spells` + `loc_spell`
6. The wire contract
7. What the client renders, and what it must not decide
8. INT, MAG, and how damage reaches an entity
9. Phases
10. Open questions

---

> **SUPERSEDED IN PLACES - 2026-09-05.** The analysis here is sound; several of its CONCLUSIONS
> were overturned by decisions recorded in `spells.md` sect. 4, which is canonical and later.
> Corrected below where they appear; the short list is: magnitudes are `min`/`max`/`bonus`, not
> dice; `display_id` is TEXT; `character_spells` is keyed by internal name; `offensive` is a
> three-value `category`; `circle` is 0-9; and the resolve broadcast is ONE `spell_cast_resolved`
> carrying `beats[]`, not one `spell_cast_effect` per hit.

## 1. What exists today

### 1.1 The short version

| stage | state |
|---|---|
| client requests a cast | **does not exist** - no message is ever sent |
| server says yes or no | **does not exist** - the server has no spell code at all |
| server broadcasts it | **does not exist** |
| other players see it | **no** - a remote player casting is completely invisible |
| the spell does damage | **no** - nothing is applied to anything |
| mana is spent | **no** - MP is computed, persisted, regenerated and streamed, and consumed by nothing |

Casting today is 100 % client-local. The known fact holds and is **confirmed, not corrected**:
`data/spells.json` is a display catalog. It carries 66 spells and its top-level keys are exactly
`id`, `name`, `speed_tiles`, `count`, `jitter_ms`, `cast_ms`, `spread`, `projectile`, `impact` -
there is no mana, no INT, no damage, no range, no cooldown, no target kind anywhere in it. The
mechanical half of spells does not exist in this project. This review specifies it from scratch.

### 1.2 The client path, end to end

1. **Arming.** The spell book dialog lists `spell_player::spells()`; picking a row calls
   `on_select_spell` (`src/client/in_game_screen.cpp:2934-2946`), which stores
   `m_cast_spell_id` and immediately calls `begin_spell_charge()`. Selection *is* the cast start -
   deliberately matching the original, whose `UseMagic()` sets the magic command the moment a spell
   is chosen.
2. **The wind-up.** `begin_spell_charge()` (`src/client/in_game_screen.cpp:2963-3003`) roots the
   player, starts `entity_action::spell_charge`, plays `energy_ball_8` at the feet paced to fill the
   charge, and plays the cast voice at natural speed (it was scaled to the charge until spells.md 4.82 reversed that). The charge length is the client
   constant `spell_charge_seconds = 1.28` (`src/client/in_game_screen.cpp:200`).
3. **The release.** The next world click calls `release_charged_spell()`
   (`src/client/in_game_screen.cpp:3005-3040`): it computes the facing with `direction_to`, converts
   the caster tile and clicked tile to world pixels, and calls `m_spells.cast(...)` directly. It then
   locks movement for `m_spells.cast_length(...)` and disarms.
4. **The visual.** `spell_player::cast()` spawns projectile and impact layers from `spells.json` -
   volleys, spreads, emitter patterns, procedural bolts, per-layer lights (`src/client/spell_player.h`
   is the whole contract, and it is a large and capable one).

**No step of that touches the network.** `src/shared/net/protocol.h` has no spell message id: the
`message_id` enum runs 0x0010..0x00F1 plus the internal login channel, and the only combat pair in it
is `attack_request = 0x0090` / `attack_event = 0x0091`. Grepping `src/server/**` for "spell" returns
one hit, and it is the word "spelled" in a comment (`src/server/world_runtime.cpp:206`).

### 1.3 Consequences worth naming

- **Remote casters are invisible.** `entity_action::spell_charge` exists in the shared action table
  (`src/shared/game/entity_action.h:26`, timing at line 50) but is started only by
  `in_game_screen::begin_spell_charge` for the local player. No message would ever cause an observer
  to play it, so another player casting shows nothing at all - not the wind-up, not the missile, not
  the burst.
- **MP has no consumer.** `max_mp` is a `pool_formula` in `combat_config`, `current_mp` is loaded,
  persisted (`src/server/world_runtime.cpp:558, 1566`), regenerated and streamed via `vitals_update`.
  Nothing spends it. Spells will be its first consumer, and that means the current regen tuning has
  never actually been under load (see open question 8).
- **The client holds numbers the server should state.** Beyond `spell_charge_seconds`, `spells.json`
  authors Blizzard as `count: 24` shots over a `spread.path_width: 3.0` corridor with `jitter_ms: 21`,
  and Earth Shock Wave as `count: 10` instances `along_path` from `start_tiles: 1.0` with
  `jitter_ms: 25`. Those are hit counts, an area shape and a hit interval - server semantics, living
  in the renderer. This is the sharpest instance of the corollary in the whole feature.
- **The cast cannot be verified over the agent bridge.** A bridge-driven cast consumes the click and
  renders nothing (root cause undiagnosed, reproduced across two sessions). Any phase below whose
  acceptance is "the effect appears" must be verified by the user or by fixing the bridge first; the
  bridge can verify the load path and the wire, not the visual.

---

## 2. What the 1999 original actually does

`working/reference/original/` is the authority for mechanics, and the ledger already sanctions porting it:
`.claude/design/decisions/scope-and-fidelity.md` lists **magic** among the systems where "bug-for-bug fidelity
applies to core game logic", and lists **magic** among the static content the cache system is for.

### 2.1 There are two config files and they are not the same thing

| file | rows | what it is |
|---|---|---|
| `working/reference/original/Files/GameConfigs/Magic.cfg` | 65 | the **SERVER** config: the mechanics |
| `working/reference/original/Helbreath/CONTENTS/MAGICCFG.TXT` | 63 | the **CLIENT** config: what the spell book displays |

`Magic.cfg` alone carries Scan (67) and Haste (78). Its column order is fixed by the decoder
`CGame::_bDecodeMagicConfigFileContents` (`working/reference/original/HGServer/Game.cpp:21127`), which reads
tokens strictly in sequence:

    number, name, type, delayTime, lastTime,
    Value1 .. Value12, intLimit, goldCost, category, attribute

and the file's own header comment names them:

    Num Name Type Delay Last ManaCost range23 effect456 effect789 effect101112 ReqInt Cost Category Attr

Reading the handler back against that gives the real meanings, which the header comment only half
tells:

| field | meaning (from the code, not the header) |
|---|---|
| `Type` | the BEHAVIOUR selector - which resolver runs (`working/reference/original/HGServer/Magic.h:14-46`) |
| `Delay` | a post-cast special-ability lockout; non-zero only for Resurrection (600) |
| `Last` | duration in SECONDS of a status/field the spell creates |
| `Value1` | **mana cost** |
| `Value2`, `Value3` | **area half-extents in tiles (x, y)** - NOT a cast range. `DAMAGE_AREA` loops `dY-V3 .. dY+V3` by `dX-V2 .. dX+V2` (`Game.cpp:17832-17833`) |
| `Value4, 5, 6` | **primary payload**: `dice(V4, V5) + V6`, applied at the AIMED tile, and the one that grants experience |
| `Value7, 8, 9` | **secondary payload**: the same roll applied to splash tiles / path tiles, no experience |
| `Value10, 11, 12` | type-specific extras (freeze seconds, armour-break amount, field object id/size) |
| `ReqInt` | INT required to **learn** the spell |
| `Cost` | gold to learn; **-1 = not purchasable** (quest/drop only) |
| `Category` | 1 = an offensive spell, blocked on a no-magic tile |
| `Attr` | element: 1 earth, 2 air, 3 fire, 4 water/ice, 0 none (`Game.cpp:28295-28332`) |

`MAGICCFG.TXT` is a different layout entirely - `name, mana, reqInt, goldCost, <unused>, visible`
(`working/reference/original/Client/Game.cpp:8092-8171`) - and it is the client's own copy of the
requirements it shows in the spell book. **The two have drifted**: Illusion-Movement (77) is mana 150
in the client file and 130 in the server file. That is a 1999 bug and it is exactly the failure this
design's single-authority rule exists to prevent: one table, delivered through the cache, one number.

### 2.2 The cast sequence

A cast is **two client messages**, not one:

1. `DEF_OBJECTMAGIC` motion -> `iClientMotion_Magic_Handler` (`Game.cpp:17463`). Validates the
   claimed tile matches the server's, sets facing, confirms to the caster, and
   **broadcasts `DEF_OBJECTMAGIC` to nearby clients** so they play the caster's wind-up animation
   (`Game.cpp:1189-1200`). Also arms the anti-speedhack pause.
2. `DEF_COMMONTYPE_MAGIC` -> `PlayerMagicHandler(iClientH, iV1, iV2, iV3 - 100)`
   (`Game.cpp:12254-12255`). **The wire carries magic number + 100** - the same +100 that makes a
   client effect case number `magic + 100`.

`PlayerMagicHandler` (`Game.cpp:17531`) then validates, in this order:

- 1000 ms floor since the last attack/cast, or the client is disconnected as a hack (`17554`)
- spell number in range and configured (`17573-17574`)
- **the caster has learned it**: `m_cMagicMastery[sType] == 1` (`17576`)
- the map allows attacks; the caster is not silenced/inhibited
- **a weapon restriction**: a right-hand item must be a wand type (34-39), and no left-hand or
  two-handed item at all (`17586-17594`)
- a **cast success roll**, built from magic-skill mastery, the spell's circle (`sType / 10 + 1`,
  `17632`), the caster's level against that circle, weather, and INT:
  `if (INT > 50) iResult += (INT - 50) / 2` (`17644`). A failed roll plays a flinch and returns -
  **and returns before mana is deducted, so a fizzle is free** (`17700-17705`).
- hunger/SP exhaustion gives a 10 % failure chance (`17708`)
- **mana**: `if (m_iMP < iManaCost) return;` (`17713`) - again before deduction
- civilian / side permission against the target's owner
- for an offensive spell (`Category == 1`), the caster's own tile must not be a no-magic tile

Then the behaviour switch runs, then - at `MAGIC_NOEFFECT:` (`20108`), which every "no valid target"
path jumps to - mana is deducted (`20118`), MP is pushed to the caster, and the effect is broadcast:

    SendEventToNearClient_TypeB(MSGID_EVENT_COMMON, DEF_COMMONTYPE_MAGIC, mapIndex,
                                casterX, casterY, dX, dY, sType + 100, casterSpriteType);
                                                                    -- Game.cpp:20127-20128

That broadcast carries **the caster tile, the aim tile, and the effect number, and nothing else**. No
damage, no target list, no hit count. Damage reaches observers through the separate damage/HP
notifications that `Effect_Damage_Spot` sends. This is the shape our own protocol should copy: the
cast broadcast says *what was cast and where*; the damage events say *what it did*.

A second anti-cheat, `bCheckClientMagicFrequency` (`Game.cpp:46936`), disconnects a client whose
casts arrive less than **1500 ms** apart. Together with the 1000 ms floor in the handler, that is the
original's entire notion of cast speed: **there is no per-spell cast time in the 1999 data.** The
wind-up is the 16-frame magic animation at 40 ms, doubled by the sprite-omit rule to 1.28 s
(`MapData.cpp:36-37`, `1830-1836`), shortened by up to 17 ms/frame at magic mastery 100
(`MapData.cpp:1808-1810`) to about 0.74 s. Our client already encodes exactly this number and says so
in a comment at `src/client/in_game_screen.cpp:187-200`.

### 2.3 Damage

One function, three near-identical copies (`Effect_Damage_Spot` `Game.cpp:28147`,
`Effect_Damage_Spot_Type2` `28636`, `Effect_Damage_Spot_DamageMove` `29081`). The core is three lines:

    iDamage = iDice(sV1, sV2) + sV3;                          -- Game.cpp:28165
    ...
    dTmp2 = (MAG + AngelicMag) / 3.3;
    iDamage = round(iDamage + iDamage * (dTmp2 / 100.0));      -- Game.cpp:28212-28216
    iDamage += m_iAddMagicalDamage;                            -- Game.cpp:28218

then, on the target, a **percentage absorb by element** (`m_iAddAbsEarth/Air/Fire/Water`,
`Game.cpp:28295-28332`), then item/zone/mode modifiers. Note what is absent: **worn armour defense
does not reduce magic damage.** Magic is mitigated by element resistance and by the resist roll, not
by the melee defense curve.

The resist roll, `bCheckResistingMagicSuccess` (`Game.cpp:29704`), is a **binary all-or-nothing per
target per damage event**:

    hitRatio  = the caster's cast-success figure
    resist    = target magic-resist skill + AddMR + max(0, MAG - 50) + AddResistMagic   (NPC: cResistMagic)
    destRatio = clamp(hitRatio / resist * 50, MINIMUMHITRATIO, MAXIMUMHITRATIO)
    resisted  = dice(1, 100) > destRatio

A resisted target takes **nothing** from that event - not reduced damage.

### 2.4 INT versus MAG - the finding that matters most

"Make them require INT" is the user's ask, and the original's answer is narrower and more interesting
than it sounds:

- **INT gates ACQUISITION, not casting.** `m_sIntLimit` is read in exactly two places:
  `_iGetMagicNumber` (`Game.cpp:21764`), which feeds `RequestStudyMagicHandler`
  (`Game.cpp:21637-21700`) - you may only *learn* a spell if `ReqInt <= INT`, and you pay its gold
  cost - and `bCheckMagicInt` (`Game.cpp:24200-24212`), which **revokes** mastery of every spell whose
  `ReqInt` now exceeds your INT whenever INT drops. There is no `m_sIntLimit` test in
  `PlayerMagicHandler` at all.
- **INT improves reliability.** Above 50 it adds `(INT - 50) / 2` to the cast-success roll
  (`Game.cpp:17644`).
- **MAG is the potency stat.** It scales damage by `MAG / 3.3` percent (`Game.cpp:28214`), feeds
  max MP, and is the target's magic resistance above 50 (`Game.cpp:29718-29719`).

So the honest port is: **INT is access and reliability; MAG is power.** Both stats already exist on
our characters (`str, vit, dex, int, mag, spi, agi`, `src/shared/net/protocol.h:758`), so this needs
no stat work - only that we do not silently redefine INT as a damage stat because the request said
"require INT".

---

## 3. Multi-hit spells

### 3.1 The finding: 1999 multi-hit is multi-TILE, not multi-TICK

This is the single most load-bearing thing in the review, and it contradicts the natural reading of
the request.

**Every damage spell in the original resolves completely, in one server tick, at the moment of the
cast.** There is no scheduling, no per-tick loop, no re-scan. A "multi-hit" spell is one whose
behaviour visits *more tiles*, and can therefore roll damage against the *same entity* more than once
within that single instant. The impression of a storm arriving over two seconds is produced entirely
by the client, from a controller effect that spawns child effects frame by frame.

The one genuine exception is `DEF_MAGICTYPE_CREATE_DYNAMIC` (type 14 - Fire Wall, Fire Field, Poison
Cloud, Spike Field, Ice Storm), which places a persistent dynamic object with a `Last` duration in
seconds; that object ticks on its own afterwards. Those are fields, not casts.

### 3.2 Blizzard (91, `DEF_MAGICTYPE_ICE_LINEAR` = 26)

Row: `type 26, Delay 0, Last 20, mana 170, area 3x3, primary 5d1+20, splash 7d8+16, V10 = 2,
ReqInt 195, cost 43000, category 1, element 4 (water)`.

Server (`Game.cpp:18099-18670`): for `i = 2 .. 9`, walk the Bresenham line from the caster to the aim
point with `CMisc::GetPoint2(sX, sY, dX, dY, &tX, &tY, &iErr, i)`
(`working/reference/original/HGServer/Misc.cpp:135-200`) and, at each step, damage the entity on `(tX, tY)`
with the **splash** roll, and additionally freeze it for `V10` seconds
(`DEF_DELAYEVENTTYPE_MAGICRELEASE`, `Game.cpp:18123`) if it fails a separate ice-resist roll
(`bCheckResistingIceSuccess`, `Game.cpp:29758`). Break once within one tile of the aim point. Then the
`V2 x V3` area around the aim point, then the aim tile itself with the **primary** roll.

That is 8 line steps plus a 7x7 area, all in one instant. An entity in the corridor is rolled against
once per step it stands on and once more for the area - not once.

Client (`working/reference/original/Client/Game.cpp:6584` spawn, `15287` update): `case 191` is a controller
with 8 frames at 80 ms. Each frame it spawns effect 71 at `target +- 60 px` on both axes and plays a
sound. Eight bursts over 640 ms, scattered around the target, driven by nothing but the frame counter.

**Our client already renders it differently and more elaborately**: 24 falling ice shards over a
`path_width: 3.0` corridor, `jitter_ms: 21`, three random shard sheets, a 269 ms fall from 220 px.
That is a better-looking Blizzard and it is closer to the *server's* line-plus-area footprint than the
1999 client's own version was. It is also entirely the renderer's invention.

### 3.3 Earth Shock Wave (96, `DEF_MAGICTYPE_DAMAGE_LINEAR_SPDOWN` = 30)

Row: `type 30, Last 0, mana 180, area 2x2, primary 5d1+20, splash 7d8+16, ReqInt 200, cost -1
(not purchasable), category 1, element 1 (earth)`.

Server (`Game.cpp:18755+`): the same `i = 2 .. 9` line walk, but each entity found on the line takes
**three** effects in sequence: `Effect_Damage_Spot_DamageMove` with the splash roll (which also
knocks it back), then `Effect_Damage_Spot` with the **primary** roll (`bExp = true`), then
`Effect_SpDown_Spot` draining stamina by the splash numbers, then `ArmorLifeDecrement` by `V10`. So a
single entity standing in the path takes **two independent damage rolls plus a stamina drain plus
armour wear**, per line step it occupies.

Client (`Game.cpp:6606` spawn, `15303` update): `case 196` walks a point 40 px per frame toward the
target with `GetPoint`, spawning two `effect 80` instances with jitter at each step, for 30 frames at
25 ms - a moving front, 750 ms, plus a camera shake sized by distance. Ours: 10 `earth_shock_rock` +
10 `earth_shock_dust` instances `along_path` with 25 ms jitter.

### 3.4 The rest of the >1-hit set

Grouped by what makes them hit more than once:

| mechanism | type | spells |
|---|---|---|
| line walk, plus-shape per step, then area, then the aim tile | 19 `DAMAGE_LINEAR` | Lightning-Bolt (51), Bloody-Shock-Wave (70) |
| line walk + freeze rider | 26 `ICE_LINEAR` | Blizzard (91) |
| line walk + primary AND splash on the same entity + stamina drain + armour wear | 30 `DAMAGE_LINEAR_SPDOWN` | Earth-Shock-Wave (96) |
| aim tile with primary, then a `V2 x V3` rectangle with splash | 3 `DAMAGE_AREA` | Energy-Bolt (10), Fire-Ball (20), Fire-Strike (30), Triple-Energy-Bolt (47), Mass-Fire-Strike (61) |
| rectangle only, no aim-tile bonus | 21 `DAMAGE_AREA_NOSPOT` | Energy-Strike (60), Lightning-Strike (74), Illusion-Movement (77), Meteor-Strike (81), Mass-Magic-Missile (82), Mass-Illusion-Movement (95) |
| rectangle + armour break | 28 | Armor-Break (66) |
| rectangle + stamina drain | 25 | Earthworm-Strike (64) |
| rectangle + freeze | 23 `ICE` | Chill-Wind (45), Ice-Strike (57), Mass-Ice-Strike (72), Mass-Chill-Wind (63) |
| rectangle + tremor knock | 22 `TREMOR` | Tremor (38) |
| a persistent field that ticks for `Last` seconds - **the only true over-time repeat** | 14 `CREATE_DYNAMIC` | Fire-Wall (40), Fire-Field (41), Poison-Cloud (46), Spike-Field (54), Ice-Storm (55), Cloud-Kill (73) |

`DAMAGE_LINEAR`'s per-step footprint is a **plus**: `(tX,tY)`, `(tX-1,tY)`, `(tX+1,tY)`,
`(tX,tY-1)`, `(tX,tY+1)` (`Game.cpp:18013-18072`). Consecutive steps overlap, so an entity can be
inside two or three steps' plus shapes and take a roll from each.

### 3.5 What this means for the schema, and the choice it forces

There are **two independent axes** and the schema needs both, named apart:

- **Footprint** - how many TILES one resolution touches, and with which payload. This is 1999's
  `area_shape` + extents + the primary/splash split. It is instantaneous.
- **Repetition** - how many RESOLUTIONS one cast produces, and how far apart. 1999 uses this only for
  dynamic fields; our client already uses it for the *look* of Blizzard (24) and Earth Shock Wave (10).

The design below carries both, because carrying only the first would make our own renderer's
behaviour unrepresentable. Whether Blizzard's damage should actually follow its 24 shards, or resolve
once as the original did while 24 shards fall, is a gameplay decision and is **open question 1**. The
recommendation there is: seed 1999 behaviour (one resolution), because the schema then describes what
the oracle did, and turning the visual into damage is a one-row edit afterwards.

---

## 4. The `world.db` spells table

Static content: the gameplay DEFINITION of a spell. It follows the shape `items` (0023) and
`item_effects` (0026) already established - a catalog table keyed by a stable integer, text out in
the unified `localization` table (0029), delivered to the client by the cache and **never resolved
server-side onto the wire**. The next free migration number is `0055`.

### 4.1 The table

    CREATE TABLE spells (
        id                 INTEGER PRIMARY KEY,          -- STABLE, never renumbered. Mirrors the 1999
                                                         -- magic number, so 91 is Blizzard forever.
        spell_name         TEXT    NOT NULL UNIQUE
            CHECK (spell_name = lower(spell_name)),      -- internal snake_case name; the 'spell.<name>.*'
                                                         -- localization key and the raw fallback.
                                                         -- CORRECTED: lowercase CHECK, binary compare
        display_id         TEXT    NOT NULL,             -- client display catalog (data/spells.json).
                                                         -- CORRECTED: the catalog is STRING-keyed
                                                         -- ("blizzard"); there are no integer ids in it.
                                                         -- VISUAL ONLY - the server never validates it

        -- WHAT IT DOES (all four are ENUMS of implemented behaviour - see 4.3)
        behaviour          INTEGER NOT NULL,             -- spell_behaviour: which resolver runs
        target_kind        INTEGER NOT NULL,             -- spell_target: self|entity|ground|direction
        area_shape         INTEGER NOT NULL DEFAULT 0,   -- spell_area: point|rect|disc|line|line_plus
        element            INTEGER NOT NULL DEFAULT 0,   -- damage_element: none|earth|air|fire|water

        -- REQUIREMENTS
        required_int       INTEGER NOT NULL DEFAULT 0,   -- INT to LEARN it (1999 ReqInt)
        required_level     INTEGER NOT NULL DEFAULT 0,   -- 0 = none. New: 1999 had no level gate, only
                                                         -- a level PENALTY on the success roll
        mana_cost          INTEGER NOT NULL DEFAULT 0,
        learn_cost         INTEGER NOT NULL DEFAULT -1,  -- gold; -1 = not purchasable (quest/drop)
        circle             INTEGER NOT NULL DEFAULT 0
            CHECK (circle BETWEEN 0 AND 9),              -- CORRECTED: 0-9, matching the spell book's
                                                         -- own numbering. Band by QUANTILE, not by
                                                         -- equal ReqInt width - see spells.md 4.19.
        learnable          INTEGER NOT NULL DEFAULT 1,   -- CORRECTED: two independent gates, replacing
        buyable            INTEGER NOT NULL DEFAULT 1,   -- is_learnable + the learn_cost = -1 sentinel.
                                                         -- learnable 0/buyable 1 is incoherent: reject
                                                         -- it in the seed validator.

        -- TIMING (milliseconds; the server states them, the client obeys)
        cast_ms            INTEGER NOT NULL DEFAULT 1280,-- wind-up: how long the caster is rooted
        cooldown_ms        INTEGER NOT NULL DEFAULT 0,   -- per-spell recharge after the cast
        duration_ms        INTEGER NOT NULL DEFAULT 0,   -- how long a status/field this spell creates lasts
                                                         -- (1999 LastTime * 1000)

        -- GEOMETRY (tiles)
        cast_range_tiles   INTEGER NOT NULL DEFAULT 0,   -- max caster->aim distance. 0 = self only.
                                                         -- NEW: 1999 had no cast range at all (see 4.5)
        area_x_tiles       INTEGER NOT NULL DEFAULT 0,   -- rect half-width  / disc radius (1999 Value2)
        area_y_tiles       INTEGER NOT NULL DEFAULT 0,   -- rect half-depth                (1999 Value3)
        line_length_tiles  INTEGER NOT NULL DEFAULT 0,   -- line behaviours: max steps walked (1999: 9)
        line_start_tiles   INTEGER NOT NULL DEFAULT 0,   -- first step damaged  (1999: 2)
        line_width_tiles   INTEGER NOT NULL DEFAULT 0,   -- half-width around each step (1999 plus = 1)

        -- PAYLOAD. Two rolls, exactly as the original: the AIMED point and everything else.
        primary_dice       INTEGER NOT NULL DEFAULT 0,   -- 1999 Value4  } damage = dice(n, faces) + bonus
        primary_faces      INTEGER NOT NULL DEFAULT 0,   -- 1999 Value5  }
        primary_bonus      INTEGER NOT NULL DEFAULT 0,   -- 1999 Value6  }
        splash_dice        INTEGER NOT NULL DEFAULT 0,   -- 1999 Value7
        splash_faces       INTEGER NOT NULL DEFAULT 0,   -- 1999 Value8
        splash_bonus       INTEGER NOT NULL DEFAULT 0,   -- 1999 Value9
        payload_kind       INTEGER NOT NULL DEFAULT 0,   -- spell_payload: none|damage|heal|mana|stamina
        grants_experience  INTEGER NOT NULL DEFAULT 1,   -- HB-0881: every damage application of a non-field spell pays, splash included; field outcomes author 0

        -- SCALING
        scale_stat         INTEGER NOT NULL DEFAULT 0,   -- stat_code: none|str|vit|dex|int|mag|spi|agi
        scale_floor        INTEGER NOT NULL DEFAULT 0,   -- points below this contribute nothing (1999: 0)
        scale_percent_per  REAL    NOT NULL DEFAULT 0.0, -- +this % of the roll per point above the floor
                                                         -- (1999 MAG: 1/3.3 = 0.303)

        -- REPETITION (see 3.5 - this axis is ours, not the original's)
        hit_count          INTEGER NOT NULL DEFAULT 1,   -- resolutions ONE cast produces
        hit_interval_ms    INTEGER NOT NULL DEFAULT 0,   -- gap between them; 0 with hit_count 1 = instant
        retarget_each_hit  INTEGER NOT NULL DEFAULT 0,   -- 1 = re-scan the footprint per hit;
                                                         -- 0 = the target set is fixed at cast

        -- STATUS RIDER (one per spell; a second would be a second table, not a second column set)
        -- SUPERSEDED (spells.md 4.5 + 4.12): the status rider is NOT a column set on `spells`.
        -- It is a `spell_outcomes` row of kind apply_status, carrying status_effect_id and
        -- duration_ms, so a spell can apply more than one and each can differ in magnitude.
        -- The whole payload block above (primary_*/splash_*/payload_kind) moves there too.

        -- PERMISSION
        can_target_self    INTEGER NOT NULL DEFAULT 0,
        can_target_friendly INTEGER NOT NULL DEFAULT 0,  -- a heal needs this; a fireball must not have it
        can_target_enemy   INTEGER NOT NULL DEFAULT 1,
        category           INTEGER NOT NULL DEFAULT 1,   -- CORRECTED: spell_category enum, NOT a bool.
                                                         -- Magic.cfg uses all three: 0 support (10),
                                                         -- 1 offensive (50), 2 defensive (5). The
                                                         -- no-magic-tile refusal is category==offensive.
        requires_wand      INTEGER NOT NULL DEFAULT 1    -- 1999: a wand in the right hand, nothing else worn
    );

    CREATE INDEX idx_spells_name ON spells(spell_name);

### 4.2 The learned-spell store lives in `player.db`

Which spells a character knows is per-character live state, so by the three-database rule
(`.claude/design/decisions/server-data.md`) it belongs in `player.db`, not `world.db`:

    -- CORRECTED 2026-09-05 (spells.md 4.13). Addressed by internal NAME, not id; account_id is a
    -- checked convenience, never identity; learned_at dropped as unused.
    CREATE TABLE character_spells (
        id                  INTEGER PRIMARY KEY AUTOINCREMENT,
        account_id          INTEGER NOT NULL,
        character_id        INTEGER NOT NULL,
        internal_spell_name TEXT NOT NULL
            CHECK (internal_spell_name = lower(internal_spell_name)),
        UNIQUE (character_id, internal_spell_name)
    );

The 1999 equivalent is the `m_cMagicMastery[100]` byte array on the client record. A row here is the
same fact, normalized.

### 4.3 Which columns are ENUMS of implemented behaviour, and which are free

This is the honest floor on "the server can change them at will", and it is the same boundary the
chat-channel design drew:

**ENUM columns - a new VALUE needs code on the side that owns it.** `behaviour`, `target_kind`,
`area_shape`, `element`, `payload_kind`, `scale_stat`, `status_effect`. These are shared enums in
`src/shared/game/spell.h` (the `item.h` precedent), the single source of truth for both sides.

**Free-value columns - a new number is pure data.** Everything else: costs, INT, circle, all the
timings, all the extents, all the dice, `hit_count`, `hit_interval_ms`, every permission flag,
`display_id`.

So: **a new spell using existing behaviour values is one INSERT and a cache push.** A new
`area_shape` nobody draws, or a `status_effect` nobody applies, is code first. The client must
tolerate a row whose enum value it does not know: accept the spell, show it raw, refuse to arm it,
log once - never crash and never guess.

The proposed initial vocabularies, sized to the 1999 set:

    spell_behaviour : 0 unimplemented, 1 damage_point, 2 damage_area, 3 damage_line,
                      6 restore (hp/mp/sp), 7 status_only, 8 field, 9 teleport, 10 summon,
                      11 create_item, 12 dispel, 13 resurrect
    spell_target    : 0 self, 1 entity, 2 ground, 3 direction
    spell_area      : 0 point, 1 rect, 2 disc, 3 line, 4 line_plus
    damage_element  : 0 none, 1 earth, 2 air, 3 fire, 4 water
    spell_payload   : 0 none, 1 damage, 2 heal, 3 mana, 4 stamina_drain, 5 stamina_restore
    spell_status    : 0 none, 1 freeze, 2 poison, 3 hold, 4 paralyze, 5 invisible, 6 protect,
                      7 berserk, 8 confuse, 9 armor_break, 10 haste, 11 inhibit

`unimplemented` earns its place: it lets the seed carry all 66 rows on day one - Possession, Polymorph,
Summon and the rest included - with the server refusing them and the client greying them out, rather
than the table quietly pretending they do not exist.

### 4.4 What is deliberately NOT in this table

- **Cast success / fizzle.** The 1999 roll is dominated by magic-skill mastery, and we have no skill
  system. The circle and level inputs are in the table; the roll's coefficients belong in
  `worldserver.json` next to the melee tunables, so tuning needs no DB tool - the same reasoning
  `combat_config` already applies. See open question 3.
- **The global cast floor** (1999: 1000/1500 ms). Server config, not per-spell.
- **Anything visual.** `speed_tiles`, projectile sheets, emitter scatter, layer blends, bolt geometry
  stay in `data/spells.json`. The server states *what happens*; the client states *what it looks
  like*. The single join between them is `display_id`.

### 4.5 Two places this design deviates from the oracle, on purpose

1. **`cast_range_tiles` is new.** The original has no cast range: `Value2`/`Value3` are the area, and
   a cast is bounded only by what the client could click, which was the visible screen. Leaving it
   unbounded is a genuine exploit surface for a server that must validate. Recommend seeding it from
   the AOI radius the server already streams at, so v1 behaves as 1999 did within sight and refuses
   beyond it.
2. **`hit_count` / `hit_interval_ms` / `retarget_each_hit` are new** (sec. 3.5). Seeded to
   `1 / 0 / 0` for every 1999 row, so the seed reproduces the original exactly and the columns are
   there for the decision in open question 1.

Both are flagged rather than smuggled in, per the ledger's quirks rule.

### 4.6 The seed

One migration, 66 rows, transcribed from `working/reference/original/Files/GameConfigs/Magic.cfg` with the
column mapping in 2.1 - **not retyped by eye**: the migration is generated from the file so a
transcription error is impossible, and the generator lives with the migration. `Magic.cfg` is
authoritative wherever it disagrees with `MAGICCFG.TXT` (2.1), because it is the file the server read.

Text goes into the existing `localization` table under the `spell` namespace, exactly like items:

    spell.magic_missile.name         'Magic Missile'
    spell.magic_missile.description  'A bolt of raw force. {primary} damage.'

Value-injection keys follow the `{v1}`/`{v2}` convention `effect_localization` established in 0026.
Localization splits by ORIGIN, so spell names are server-authored content and **never** enter
`lang.json`; the client shows the raw internal name until the cache delivers them, as everything else
does.

---

## 5. The content cache

Two new resources, following `items` (2) and `loc_item` (11) step for step. Ids are stable and never
renumbered; structure resources live in 1..9 and localization slices in 10..19, so:

    cache_resource::spells    = 5    // structure, world-enter phase
    cache_resource::loc_spell = 16   // strings,   world-enter phase

The row the client receives:

    struct spell_cache_row
    {
        uint16 id;                 // world.db spells(id) - what the wire references
        string spell_name;         // internal name: loc_spell key + raw fallback
        uint16 display_id;         // the visual to play (data/spells.json)
        uint16 behaviour;          // so the client knows if it can render it at all
        uint16 target_kind;        // decides the cursor and what a click means
        uint16 area_shape;         // decides the ground preview under the cursor
        uint16 element;            // tints the tooltip / damage number
        uint16 required_int;       // spell-book gating (display only)
        uint16 required_level;
        int32  mana_cost;          // spell-book display + the client's own pre-check
        int32  learn_cost;
        uint16 circle;
        uint16 cast_ms;            // the client paces its wind-up to THIS, not to a constant
        uint16 cooldown_ms;
        uint16 cast_range_tiles;   // the client greys the cursor beyond it
        uint16 area_x_tiles, area_y_tiles;   // the ground preview footprint
        uint16 hit_count;          // how many repeats to render
        uint16 hit_interval_ms;
        int32  magnitude_min, magnitude_max, magnitude_bonus;      // TOOLTIP ONLY - CORRECTED:
                                   // a plain range, not dice. See spells.md 4.16.
        uint16 category;           // support|offensive|defensive (spells.md 4.21)
    };

The tooltip dice are the `items` precedent, which ships `damage_min`/`damage_max` for exactly this
reason: the client shows a range, the server rolls it. **Splash dice, scaling, status magnitudes,
permissions and `retarget_each_hit` are deliberately absent** - the client has no use for them and no
authority over them, and shipping them would only give a modified client something to lie about.

Because it is a cache resource, a designer editing a spell's mana cost in `world.db` reaches every
connected client through the existing `cache_update` force-push. No rebuild, no relog.

---

## 6. The wire contract

Following the header comment of `src/shared/net/protocol.h`: numeric ids then fixed, ordered
little-endian values; no strings; static content through the cache, never through gameplay messages.
Five messages, all new; nothing existing changes shape.

    spell_cast_request  = 0x00B6   // client -> server
    spell_cast_begin    = 0x00B7   // server -> observers
    spell_cast_resolved = 0x00B8   // server -> observers  [CORRECTED - see below]
    spell_hit           = 0x00B9   // server -> observers
    spell_learned       = 0x00BA   // server -> the owning client

    // CORRECTED 2026-09-05 (spells.md 4.9 + 4.18, canonical): 6.3 below describes ONE
    // spell_cast_effect PER RESOLUTION carrying hit_index/hit_count. That is superseded. The
    // resolve broadcast is a SINGLE spell_cast_resolved carrying a cast_id and a beats[] schedule
    // of (tile, offset_ms, variant, target_id). Two reasons the per-hit shape lost: it has no
    // cast_id, so a later damage or status message cannot be tied to the cast that caused it; and
    // per-observer beat culling is not expressible in it. Read 6.3 as the analysis, not the shape.

### 6.1 `spell_cast_request` (client -> server)

    uint16 spell_id;      // world.db spells(id), from the client's cache
    uint32 target_id;     // target_kind entity: the object id. 0 otherwise.
    uint16 tile_x;        // target_kind ground/direction: the aimed tile. 0 otherwise.
    uint16 tile_y;
    uint8  direction;     // the caster's facing at request time (0-7)

Every field is always present and unused ones are zero - the project's style, and it keeps the
message fixed-size. The client sends this on the **release** click; it does *not* send anything on
arming, because the wind-up is server-driven (6.2). The server validates, in this order, and drops
silently or answers `action_notice` per 6.5:

1. alive, entered, not flinching, not already casting
2. the spell exists and **the character has learned it** (`character_spells`) - the 1999 mastery gate
3. `cooldown_ms` for this spell elapsed, and the global cast floor elapsed
4. `required_int` / `required_level` still met (defence in depth - the learn gate is the real one)
5. `mana_cost <= current_mp`
6. the aim is within `cast_range_tiles` and on a passable, in-bounds tile of the caster's map
7. zone: `maps.damage_allowed` and the per-tile no-damage flag, for an `offensive` spell
8. permission: `compute_relationship` against the target, plus the Ctrl rule, exactly as
   `handle_attack` does today (`src/server/world_runtime.cpp:2552-2560`)
9. the cast-success roll (sec. 4.4). **A fizzle costs no mana** - the 1999 behaviour, and the kinder
   one.

### 6.2 `spell_cast_begin` (server -> everyone who can see the caster)

    uint32 caster_id;
    uint16 spell_id;
    uint32 target_id;     // 0 when the cast is aimed at ground
    uint16 tile_x, tile_y;
    uint8  direction;
    uint16 cast_ms;       // authoritative wind-up length

This is the 1999 `DEF_OBJECTMAGIC` motion broadcast (`Game.cpp:1189-1200`), and it is the message
that **fixes remote casters being invisible**: every observer starts `entity_action::spell_charge` on
the caster and plays the charge effect at their feet for `cast_ms`. The caster's own client, which
predicted the wind-up locally, reconciles against it.

`cast_ms` rides here as well as in the cache because the client must not have to look a spell up to
start an animation, and because a future haste effect will vary it per cast. The cache value is the
default; this one is the truth for this cast.

### 6.3 `spell_cast_effect` (SUPERSEDED - see the note in sect. 6; the shape is `spell_cast_resolved` + `beats[]`)

    uint32 caster_id;
    uint16 spell_id;
    uint16 from_x, from_y;   // the caster's tile at resolution
    uint16 to_x, to_y;       // the aim tile
    uint8  direction;
    uint8  hit_index;        // 0-based; which repeat this is
    uint8  hit_count;        // total repeats this cast will produce
    uint32 seed;             // so every observer's scatter/jitter matches

The direct analogue of the original's `sType + 100` broadcast (`Game.cpp:20127`). It says *what was
cast and where*, and nothing about outcome. One is sent per resolution, so a `hit_count > 1` spell
sends several spaced by `hit_interval_ms`; a client that renders the whole choreography from the
first one can ignore later indices, and one that drives each repeat individually can use them.

`seed` is new relative to 1999 (which let each client scatter independently) and is worth the four
bytes: our spells scatter far more than the original's did, and two players describing the same
Blizdesign differently is a bug report waiting to happen.

### 6.4 `spell_hit` (server -> everyone who can see the target)

    uint32 caster_id;
    uint32 target_id;
    uint16 spell_id;
    uint8  hit_index;
    uint8  element;
    uint8  result;      // 0 = resisted (no damage), 1 = landed, 2 = immune / no-damage zone
    uint8  killed;
    int32  amount;      // damage, or healing as a negative

A sibling of `attack_event`, not a reuse of it. `attack_event` drives the **attacker's swing
animation** on observers (`src/shared/net/protocol.h:1438-1458`); a spell has no swing, and giving it
a fake `attack_type` would make every observer play one. `spell_hit` drives only the target's flinch
and the floating number.

`result` distinguishes the three 1999 spell_outcomes that all look like "zero damage" and are not the same
thing: a resisted target (`bCheckResistingMagicSuccess`), an invulnerable target or a no-damage zone,
and a landed hit for 0. The client can then say "resisted" rather than showing a silent nothing.

The player's own HP/MP continue to ride the existing `entity_hp` and `vitals_update` channels. No new
message is needed for pools.

### 6.5 Rejections

Extend the existing `notice_code` enum (`src/shared/net/protocol.h:1574-1586`) rather than inventing
a second rejection channel:

    spell_not_known    = 10
    not_enough_mana    = 11
    spell_on_cooldown  = 12
    out_of_range       = 13
    no_valid_target    = 14
    cast_interrupted   = 15
    cast_failed        = 16   // the success roll fizzled
    magic_forbidden    = 17   // no-magic tile / no-damage zone
    int_too_low        = 18   // learn-time, and the cast-time backstop

`action_notice` already exists and the client already renders these from `lang.json`. A rejection
that is an anti-cheat signal (a forged spell id, a cast from a client that has not learned it) is
dropped silently and logged, as `handle_attack` does.

### 6.6 `spell_learned` (server -> the owning client)

> **CORRECTED 2026-09-05 (spells.md 4.17):** learning is PERMANENT and this message never revokes.
> Losing the INT for a spell DISABLES it - shown greyed with "Insufficient intelligence" - and
> restoring the points re-enables it with nothing to re-learn. Castability is DERIVED
> (`learned AND int >= required_int`), never stored, because a stored flag is wrong the instant a
> stat moves. `result` now means learned / refused-at-learn-time only; the revoke case below is gone.


    uint16 spell_id;
    uint8  result;   // 0 = learned, 1 = refused

Sent when a spell is acquired (NPC purchase, quest, item). The client adds the row to its spell book.
The reverse - a spell **revoked** because INT dropped, the `bCheckMagicInt` behaviour
(`Game.cpp:24200`) - reuses this message with `result = 1` and is why it carries a result rather than
being a bare notification.

---

## 7. What the client renders, and what it must not decide

### 7.1 The line

The client **never** decides: whether a cast succeeded, whether it was in range, what it hit, how much
damage it did, whether a target resisted, how much mana it cost, how long the wind-up is, how many
times it repeats, or which tiles are inside its area. Every one of those arrives from the server.

The client **does** decide, entirely: which sprite sheets play, in what order, at what blend, with
what scatter, at what projectile speed, with what light, with what sound. That is the whole content of
`data/spells.json` and it should stay there.

### 7.2 How a visual is selected

`spell_id` (wire) -> `spell_cache_row.display_id` (cache) -> a `data/spells.json` entry. Three hops,
each with one owner. Today `spells.json` entries are keyed by string `id` with no numeric handle, so
**the client work includes adding a `display_id` integer to each of the 66 entries** - the same
relationship `items.display_id` has to the client item catalog, where the server never validates the
value and an unknown one draws a placeholder.

An unknown or missing `display_id` must render *something* - the project's raw-interim-display rule
applies: a visible placeholder burst plus one log line beats a silent nothing, because a silent
nothing is indistinguishable from a cast that never happened.

### 7.3 How multi-hit drives the renderer

Two cases, and the client handles both without deciding anything:

- **`hit_count == 1`** (every 1999 row as seeded): one `spell_cast_effect` arrives; the client plays
  the whole authored choreography, including a 24-shard Blizzard, because the choreography is
  presentation and the single resolution is mechanics. The shards fall, one damage figure per affected
  entity appears.
- **`hit_count > 1`**: one `spell_cast_effect` per repeat, `hit_index` incrementing. The client plays
  its choreography once per message. If the authored spell is a volley of `count` shots, `count` and
  `hit_count` are different numbers on purpose - `count` is how many missiles are drawn, `hit_count`
  is how many times the server resolved. They must not be conflated, and the client must not derive
  one from the other.

### 7.4 Damage numbers must stay impact-synced

The server resolves at cast; the client's missile is still in flight. Showing the number when
`spell_hit` arrives would put it on screen before the ice lands. The melee path already solved this -
`m_pending_impacts` schedules an `attack_event`'s number to the swing's impact frame
(`.claude/design/decisions/creatures-and-npcs/melee-combat-core.md:61`,
`src/client/in_game_screen.h:1160`) - and the spell path must reuse that mechanism, keyed off the
authored flight time of the layer that caused the hit. This is presentation timing over server truth,
which is exactly the split the principle asks for.

### 7.5 The defaults that must move out of the renderer

Concrete list, for the client phase:

| what | where it lives today | where it belongs |
|---|---|---|
| 1.28 s wind-up | `in_game_screen.cpp:200` `spell_charge_seconds` | `spells.cast_ms`, seeded 1280, on the wire per cast |
| the charge visual `energy_ball_8` | `in_game_screen.cpp:202` | keyed off `display_id`, so a fire spell can charge differently |
| Blizzard's 24 shots / 3-tile corridor | `spells.json` `count` / `spread.path_width` | `hit_count` + `line_width_tiles` state the semantics; the visual keeps its own `count` |
| Earth Shock Wave's 10 steps from 1 tile out | `spells.json` `count` / `start_tiles` | `line_length_tiles` / `line_start_tiles` |
| Mass Fire Strike's 5-tile plus pattern | `spells.json` `impact.position.tiles` | `area_shape` + extents |

Two client constants **stay** client-side and should not be moved: `caster_body_height = 80` and
`cast_launch_fraction = 0.75` (`in_game_screen.cpp:184-185`). How tall a sprite is and where on its
body a missile leaves are facts about the art, and the server has no business knowing them. So is
`speed_tiles`: the original resolved damage instantly and let the projectile be pure decoration, so
flight speed carries no mechanics.

---

## 8. INT, MAG, and how damage reaches an entity

### 8.1 Where INT is checked, and why in both places

- **Server, at learn time - the real gate.** `RequestStudyMagicHandler` refuses when
  `required_int > INT`. A row appears in `character_spells` only if it passes.
- **Server, on stat change - the revoke.** The `bCheckMagicInt` behaviour: when INT drops (a future
  respec, a curse, an item unequip), every learned spell whose `required_int` now exceeds INT is
  revoked and a `spell_learned{result=1}` is pushed. Without this, INT is a one-way ratchet and a
  player can learn at 200 INT, respec to 20, and keep casting.
- **Server, at cast - the backstop.** Cheap, and the only defence against a client that forges a
  `spell_id` it never learned. Failure is silent + logged, not a notice.
- **Client, for feedback only.** The spell book greys a row whose `required_int` exceeds the
  character's INT and shows the requirement in the tooltip, from the cached row. It never blocks
  anything the server would have allowed, and never allows anything the server would refuse - it just
  saves a round trip and tells the player why.

### 8.2 Damage must go through one application point, not a fourth parallel one

Today the server applies damage at **three** sites, each with its own inlined arithmetic:
`handle_attack` (`src/server/world_runtime.cpp:2645-2650`), `creature_attack`
(`world_runtime.cpp:2762-2767`), and `creature_attack_creature`. They share only
`mitigated_damage(raw, defense)` and `player_defense`. Adding spells as a fourth inlined site is how
combat systems rot.

The spell phase should therefore introduce, and route all four through:

    // Apply `amount` of damage from `source` to a target, resolve death, stagger, retaliation and
    // the HP push. The ONE place damage is applied - melee, spell, field tick and future DoT.
    struct damage_source { uint32 attacker_id; damage_kind kind; uint8 element; };
    int apply_damage(target&, int amount, const damage_source&, double now);

with `damage_kind` selecting mitigation: **melee is reduced by `mitigated_damage(defense)`; magic is
not.** That is the original's rule (sec. 2.3) - worn armour has no bearing on a fireball; element
absorb and the resist roll do. Encoding it in the source kind keeps both rules in one readable place
instead of two.

### 8.3 The magic damage pipeline, in order

For each affected entity, per resolution:

1. **resist roll** - `dice(1,100)` against `clamp(castRoll / targetResist * 50, min, max)`. Resisted
   means zero, not reduced (`Game.cpp:29740-29751`).
2. **roll the payload** - `dice(primary_dice, primary_faces) + primary_bonus` on the aimed tile,
   `splash_*` everywhere else.
3. **scale by `scale_stat`** - `amount * (1 + (stat - scale_floor) * scale_percent_per / 100)`,
   seeded MAG / 0 / 0.303 to reproduce `MAG / 3.3` percent exactly.
4. **element absorb** - the target's percentage resistance for `element`.
5. **zone clamp** - a `damage_allowed = false` tile leaves the victim at >= 1 HP, per
   `.claude/design/combat_design.md` sec. 10.
6. **apply** through `apply_damage`; broadcast `spell_hit`; push `entity_hp`.
7. **experience** on a kill, only when `grants_experience`, on every damage application of a
   non-field spell, splash included (user, 2026-11-05, HB-0881; 1999 paid the aimed tile only, `bExp` at
   `Game.cpp:17808` versus `17837`). Field outcomes (anything leaving a ground field) author it 0 and pay none.

### 8.4 Mana

Deducted **after** the resolution, at the point equivalent to the original's `MAGIC_NOEFFECT` label -
so a cast that finds no valid target still costs mana (`Game.cpp:20118`), but a cast that fizzled the
success roll or failed validation costs nothing. Push the new MP with the existing `vitals_update`.

---

## 9. Phases

Each phase is one dispatch. The two coordinated pairs are marked; in a pair, both sides land in the
**same change set** and the contract is agreed before either is written.

| # | owner | work |
|---|---|---|
| 0 | **PM** | This document reviewed and its open questions answered. Nothing starts until question 1 (multi-hit semantics) and question 4 (how spells are acquired in dev) have answers. |
| 1 | **PM** | **The contract.** `src/shared/game/spell.h` (the six enums) and `protocol.h/.cpp` (five messages, the nine `notice_code` values, `cache_resource::spells`/`loc_spell`, `spell_cache_row`). Nothing else may be written until this compiles. |
| 2 | **sql** | Migration `0055_spells.sql`: the `spells` table, the generated 66-row seed from `Magic.cfg`, the `spell.*` localization rows. Migration `0012` in `player.db` (its own sequence, currently at `0011`): `character_spells`. Declares the `sql_release` its rows require. **Pair with server** on column names and enum codes. |
| 3 | **server** | Cache: serve `spells` + `loc_spell` (the `items` path, step for step). Learn: grant/revoke, `spell_learned`, the INT gate and the `bCheckMagicInt` revoke. Cast: validate, resolve, broadcast. `apply_damage` refactor (8.2) with the three melee sites moved onto it FIRST, in its own commit, so the refactor is verifiable before spells depend on it. **Pair with client** on the wire. |
| 4 | **client** | `display_id` added to all 66 `spells.json` entries. Consume the `spells` + `loc_spell` caches. Spell book driven by cached rows, with INT/mana/cooldown gating and the greyed unknown-behaviour case. Send `spell_cast_request`. Render `spell_cast_begin` (including **remote** casters' wind-up), `spell_cast_effect`, `spell_hit` through the existing pending-impact scheduler. Delete `spell_charge_seconds` and the other defaults in 7.5. **Pair with server** on the wire. |
| 5 | **test** | Two clients. Learn gate at and below the INT threshold; cast at range and beyond it; mana floor; cooldown; fizzle costs nothing; a creature actually dies to Magic Missile; the second client sees the wind-up, the missile and the burst. Blizzard and Earth Shock Wave hit every entity in the corridor. Read `world.db` and the server log for the authoritative numbers rather than trusting the screen. **The cast click itself may not be verifiable over the bridge** - see 1.3; hand the visual to the user. |
| 6 | **server + sql** | Fields (`CREATE_DYNAMIC`): the persistent tick objects behind Fire Wall, Poison Cloud, Ice Storm. Deliberately after the core, because it is the only behaviour needing a scheduler. |
| 7 | **server** | NPC casting. Creature templates already carry `mp_min`/`mp_max` (`0008_creatures.sql:22-23`) and have never used them; the original's `NpcMagicHandler` picks a spell by remaining mana from a fixed per-creature ladder. |

Phase 3's `apply_damage` refactor is called out separately because it touches live, working melee
code. It must land and be verified on its own before any spell calls it - a regression there would
look like a spell bug and be a melee one.

---

## 10. Open questions

Each has a recommendation. None is settled; all are the PM's or the user's to call.

1. **Do Blizzard and Earth Shock Wave hit over time, or all at once?** The original resolves the whole
   line-plus-area in one instant and lets the client animate it (sec. 3.1). Our renderer already
   streams 24 shards and 10 eruptions. *Recommend:* seed 1999 behaviour (`hit_count = 1`) so the table
   describes what the oracle did, keep the repetition columns, and revisit as a tuning decision once
   it can be felt in game. Turning it on later is one UPDATE per row.

2. **Where does cast time come from?** There is no per-spell cast time in the 1999 data at all -
   only the fixed 1.28 s animation and a 1500 ms anti-spam floor (sec. 2.2). *Recommend:*
   `cast_ms` per spell, seeded 1280 for all 66 rows so the seed is bit-faithful, with the freedom to
   differentiate later. Alternative considered and rejected: derive it from `circle`, which invents a
   1999 behaviour that never existed.

3. **The cast-success roll depends on a skill system we do not have.** The 1999 formula is dominated
   by magic mastery (0-100), with INT, circle and level as modifiers; at mastery 0 most spells fizzle
   constantly. *Recommend:* implement the roll with a `worldserver.json` `magic_mastery_default` that
   seeds to 100 (never fizzle) so the feature is playable now, and the curve is already there when
   skills land. Do NOT implement the roll as always-succeed - that deletes the mechanic rather than
   deferring it.
   **Ruled 2026-10-06 (user, HB-0261):** magic failure is not built yet, so no cast fizzles at any INT; when it
   is built the roll is made once at the RELEASE (the target click), never during the wind-up, against INT and
   later the skill value. Built as `spell_success_chance` (constexpr stand-ins in `world_runtime.h`, not a
   `worldserver.json` key), which returns 100 until skills land; the INT term was clamped at 0 because it
   had made INT below 50 fizzle.

4. **How is a spell acquired in DEV?** There is no wizard tower, no magic-shop offering, and
   `character_spells` starts empty, so nobody can cast anything on day one. *Recommend:* a
   `DEF_CLAUDE_TESTING`-wrapped debug grant plus a seed that gives new characters the first circle
   (Magic Missile, Heal, Create Food), with the real purchase path arriving with the shop/NPC work.
   The alternative - seeding every character every spell - makes the INT gate untestable.

5. **Which 1999 file wins where the two disagree?** `Magic.cfg` and `MAGICCFG.TXT` differ on
   Illusion-Movement's mana (130 vs 150) and on category values (sec. 2.1). *Recommend:* `Magic.cfg`,
   because it is the file the server read and therefore the file that describes observed behaviour.
   Record the deviation in the quirks ledger.

6. **Spell PvP permission.** The original has an elaborate civil/side/crusade matrix that partly
   duplicates and partly contradicts the melee rules. Our project has one `compute_relationship`
   (`.claude/design/combat_design.md` sec. 2) that melee already uses. *Recommend:* route spells through the
   same function with the same Ctrl rule, and add only the `can_target_friendly` / `can_target_self`
   columns on top. Do not port the 1999 per-magic-type civilian switch (`Game.cpp:17752-17772`) - it
   is fork-era accretion, not core logic.

7. **The unimplemented behaviours.** Possession, Polymorph, Summon, Teleport, Resurrection, Scan,
   Confuse-Language, Invisibility and the illusion family need systems that do not exist. *Recommend:*
   seed all 66 rows with `behaviour = unimplemented` where applicable, the server refusing them with
   `no_valid_target`, and the client greying them in the book. A visible, refused spell is honest;
   an absent one reads as a missing feature.

8. **MP regen has never been under load.** Spells are its first consumer, so the current
   `regen_config` tuning is untested against anything. *Recommend:* do not pre-tune. Ship, measure
   sustained casting against the pool, then adjust `worldserver.json` - the numbers are config, so
   this costs nothing later.

9. **Should the resist roll be all-or-nothing?** The 1999 roll is binary: a resisted target takes
   zero (sec. 2.3). Against a high-resist target that reads as a spell simply not working, with no
   feedback. *Recommend:* keep the binary roll (fidelity) but make it legible - `spell_hit` carries
   `result = resisted` precisely so the client can say so rather than showing nothing. Revisit as a
   tuning decision, not a schema one.

10. **`retarget_each_hit` has no 1999 answer**, because nothing repeated over time except the dynamic
    fields, and those re-scan by their nature. *Recommend:* default 0 (target set fixed at cast) and
    seed fields to 1 when phase 6 lands. Stated as an unknown rather than guessed: the original
    simply does not answer this question.

11. **The agent bridge cannot drive a cast** (1.3), and this feature's whole acceptance is "a spell
    came out and something died". *Recommend:* treat diagnosing the bridge cast as a prerequisite for
    phase 5 rather than accepting a permanently manual verification loop for the largest gameplay
    system left to build. If it is not fixed, phase 5's report must say `unverified (visual)` for the
    render half rather than rounding it up.
