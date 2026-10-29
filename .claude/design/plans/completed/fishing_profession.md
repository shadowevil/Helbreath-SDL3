# fishing profession (BUILT: HB-0715/HB-0730; plan as written 2026-10-21)

Designed 2026-10-21 with the user in a browser simulation built on the water shader preview (source and bake
scripts in `.claude/scratch/pm/fishing/preview/`, gitignored: `make_fishing_sim.py` builds `fishing_sim.html`). The
user's constraint: "I want it simple, but challenging, but not too challenging", interactive but not overly so. The
bobber loop is confirmed (user, 2026-10-21: "The bobber loop feels right"). Water and ambient fish:
`water_and_fish.md`. The 1999 rules it starts from: `skills.md` (skill 1, Fishing).

## Contents
1. The loop
2. Numbers (simulation values)
3. What changes from 1999
4. Split by area
5. Open items

## 1. The loop

1. **Cast**: use the rod item from the inventory, then click a water tile (the `.map` water flag) in range. The cast
   needs open water: at least 8 px from the bank on the baked shore distance. No fishing animation on the character.
2. **Lure**: if a visible ambient fish is within 90 px (about 3 tiles) it swims over to the bobber; with none near,
   an unseen fish first nibbles 10-12 s after the cast (the minimum wait, HB-0730). A visible fish that loses interest leaves after 7 s.
3. **Bite**: the bobber (user art, `working/new_fish/bobber.png`) floats with its waterline at 72% of its height and
   bobs gently. Each nibble dips it for about a quarter second; nibbles come every 0.5-1.4 s after that.
4. **The real pull**: a hidden catch chance climbs every 500 ms tick, as in 1999. Each dip is the real pull with that
   chance, so an easy fish commits early and a hard one nibbles many times first. On the real pull the bobber goes
   fully under, the ripple rings burst, and a short window opens.
5. **Strike**: click the bobber (or a key) while it is under: the fish is caught, no further roll. Striking on a
   nibble spooks the fish; missing the window, the fish takes the bait. Either way, cast again.
6. **Mastery**: a catch raises fishing mastery when the fish is not far below it (difficulty >= mastery - 20).

## 2. Numbers (proposal; every value is authored data, re-authorable)

**Value decides difficulty; nothing is gated** (user, 2026-10-21: "Their difficulty should denote their value.
However, I don't want to gate the fish by profession level. I want to make the difficulty easier the higher your
profession level."). Every fish can be caught at mastery 0; mastery only makes it easier (a longer strike window,
a sooner real pull).

**A fishing drop table sets the base chance** (user, 2026-10-21: "a drop table for fishing, and base percentage
values based on the items value, where we can re-author them as needed"). It uses the existing `drop_tables` /
`drop_table_entries` (`weight` per item). The first weights are derived from value (`weight ~ 1 / value`), written
once, then edited freely; mastery does not change the odds.

1999 already tied the two: its fish items carry a difficulty beside a price (`Item2.cfg:182-190`, e.g. Crucian Carp
0 / 200, Red Carp 30 / 1200, Gold Carp 60 / 3000). Proposed seed (game items 136-145 all hold `value` 2 today, a
placeholder):

| item (id) | value | source | difficulty | base chance |
|---|---|---|---|---|
| raw_crucian_carp (137) | 200 | 1999 | 0 | 30.7% |
| raw_sardines (138) | 300 | new, guess | 15 | 20.5% |
| raw_gray_mullet (145) | 500 | 1999 | 34 | 12.3% |
| raw_walleye (136) | 650 | new, guess | 44 | 9.4% |
| raw_salmon (143) | 800 | 1999 | 51 | 7.7% |
| raw_tench (140) | 1000 | new, guess | 59 | 6.1% |
| raw_red_carp (139) | 1200 | 1999 | 66 | 5.1% |
| raw_blue_sea_bream (142) | 2000 | 1999 | 85 | 3.1% |
| raw_red_sea_bream (144) | 2000 | 1999 | 85 | 3.1% |
| raw_golden_carp (141) | 3000 | 1999 | 100 | 2.0% |

- Difficulty: `100 * ln(value / v_min) / ln(v_max / v_min)` over the table, so 0 for the cheapest fish, 100 for the
  dearest (derived, then stored and editable).
- Values are the 1999 prices as a relative scale; the economy's real numbers are the user's call.
- Mastery is read as a percent of the fishing profession's `skill_max` (mining uses 400) before the formulas below.
- The simulation's stand-in species and size bonus are retired by this table.
- Chance gain per tick: `(4 + rand*6) * skill / 200` (1999 used 40; slowed by HB-0730 for the 10-30 s wait), with `skill = clamp(mastery - difficulty + 40, 5, 100)`,
  kept fractional, capped at 99.
- Wait (HB-0730, user 2026-10-22: "10-30 seconds"): no dip before 10-12 s, so no pull before 10 s; the dip due 30 s
  after the cast is the cap (user: "Cap is a 50/50 if the fish bites"): a real pull with `cap_bite_chance_percent` = 50,
  else the line ends `lost` / `missed` (the fish is gone). Simulated: easy/high mastery median ~11 s, hardest ~22 s median with
  p90 30 s.
- Strike window: `0.45 + 0.6 * clamp(mastery - difficulty + 40, 0, 80) / 80` s, so 450 ms against a fish far above
  you up to 1050 ms against an easy one.

## 3. What changes from 1999

- 1999 needed a server-spawned fish object within 2 tiles (`HGServer/Game.cpp:34376`); here any water tile works.
- 1999 had no bobber: a dialog showed the climbing % and a "Try Now!" button, and the catch rolled d100. Here the
  % is hidden and drives when the bobber goes under; the player's timing replaces the roll.
- The catch-chance shape (climbs each tick, capped at 99, mastery minus difficulty) is kept.

## 4. Split by area

- **sql**: fish catch tables per map (species, size, difficulty, weight), the rod item, the fish items.
- **server**: authoritative loop. Cast validation (water flag, range, rod equipped or used), the chance ticks, when
  the real pull happens and its window, strike validation with latency allowance, the catch, mastery gain. The
  client never decides a catch.
- **client**: rod use, the cast cursor on water, the bobber sprite (baked sizes on the asset), dips and the pull
  under, ripple rings, striking by clicking the bobber; luring a nearby ambient fish is cosmetic.
- **protocol**: cast, nibble/pull events (bundled), strike, result. Contract agreed client <-> server first.

## 5. Open items

- Real species, sizes and catch tables per map (the sim's species are stand-ins).
- Cast range, and whether moving or taking damage cancels the cast.
- Strike latency allowance on the server.
- Bait (optional): a later lever on bite speed or rare fish.
- The bobber art goes into an `.hba` at baked sizes (art rule: resize on the asset).

## 6. Server design and wire contract (server agent proposal, 2026-10-22; not yet agreed with the client side)

Messages (ids follow 0x022E, the last in `protocol.h`; layouts follow `cook_request` / `cook_progress`):

| name | dir | fields | send |
|---|---|---|---|
| `fishing_cast_request` 0x022F | C->S | u64 rod_guid, i16 x, i16 y | input |
| `fishing_strike_request` 0x0230 | C->S | u16 event_seq (newest bobber event seen) | input |
| `fishing_cancel_request` 0x0231 | C->S | empty | input |
| `fishing_state` 0x0232 | S->owner | u8 state (accepted, nibble, pull, caught, lost, cancelled), u8 loss_reason (none, spooked, missed, interrupted, bag_full), u16 event_seq, i16 x, i16 y, u16 window_ms (pull), u32 item_id (caught) | immediate |
| `fishing_bobbers` 0x0233 | S->viewers | u8 count, {u32 object_id, i16 x, i16 y, u8 state} | bundled, on change |

- The `event_seq` echo makes a strike aimed at a nibble that crosses the pull on the wire count as spooked, never a catch.
- New notice codes 56 `fishing_not_water`, 57 `fishing_out_of_range`; `profession_not_learned` (49) reused.
- Server state: `std::optional<fishing_job>` per session, stepped on the 20 Hz tick (dips quantized to 50 ms). Species rolled
  from drop table 8 at cast. Strike deadline = pull + window + a fixed latency allowance (proposed 0.25 s; the server cannot
  measure round trip today, so the gap is logged and tuned on dev).
- Cancel: move, real hit (not DoT), swing, cast, death, warp, rod leaving the bag; logout grants nothing.
- Mastery gain uses `profession_gain_hundredths(skill, min(skill, required))` so a fish above you still earns the full unit.
- SQL: `professions` row 3 `fishing` (kind 2, skill_max 100, copying Cooking), lang `profession.fishing.name`,
  `items.profession_id = 3` for item 13 `fishing_pole`, a trainer `npc_offerings` row.
- Files: `shared/net/protocol.{h,cpp}`, `shared/game/profession.h`, new `server/fishing_rules.h`,
  `server/world_runtime_fishing.cpp`, `server/world_runtime_self_test_fishing.cpp`, plus world_runtime, interrupt hooks,
  content_reload, server.vcxproj.

Decided (user, 2026-10-22):
- Other players see your bobber from v1 (`fishing_bobbers`, bundled).
- One catch table for every map (drop table 8); a per-map table can come later.
- The rod wears per catch only; no recast cooldown.
- Cast range is the attack range: `hb::shared::game::attack_reach_tiles` (15, a circle), reused, never a second constant.
  The server checks only that the tile is water; the 8 px shore rule stays client-side cosmetics.
- The 0.25 s latency allowance stands until dev measurements exist.
- Trainer: the Cooking trainer (creature 53) trains Fishing too (user, 2026-10-22); a second `npc_offerings` row, kind 9, profession 3.
