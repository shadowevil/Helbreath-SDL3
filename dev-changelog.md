## Wood Gathering: a new profession that fells trees for logs, leaving stumps that regrow

### SQL

**Added**
- `hb_world` data migration `0142_wood_gathering.sql` (release 0.4.0-alpha): profession 4 `wood_gathering` (primary, cap 400), taught by the Mining trainer (`npc_offerings` 4112, creature 59).
- Items 194 `tree_log` and 195 `wood_plank` (type 6, sub-types 36 log / 37 plank, stack 100, profession 4, displays 422/423, values 10/30), plus their localization rows.
- Drop table 29 `wood_gathering_log` (entry 178) and one resource rule per tree-category gameobject type (42 rules, `hits_to_deplete` = max logs).

**Changed**
- Item 5 `hatchet` gains `profession_id = 4`, so it is the Wood Gathering tool as well as a weapon.

### Server (login/world)

**Added**
- Static tree placements (gameobject category 1, 3,661 across 22 maps) are strikable resource nodes: `map_service` tracks a `felled` flag and `world_runtime_trees.cpp` runs strike, fell and the 30-minute regrow (`game::tree_respawn_seconds`).
- Strikes reuse `attack_request` / `swing_resolution`: 10-20 strikes per log at skill 1 down to 5-10 at 400 (`game::wood_strikes_per_log`), 3-6 logs per tree, the finishing striker gets the log; skill gains on the normal curve.
- A player without Wood Gathering walks up and is refused with a notice; peace-stance strikes do nothing.
- `object_appeared.felled` (u8, appended last): a felled tree streams as a stump to everyone in range, including late viewers; a fell re-sends `felled=1` instead of `object_vanished` and regrow re-sends `felled=0`, tracked per client in `known_felled_object_ids`.
- `item_cache_row.profession_id` (u16, appended last; 0 = none) so the client can name an item's profession.
- Self-tests in `world_runtime_self_test_trees.cpp` cover strike yield, fell, stump streaming to known and newly entering viewers, refusals, catalog swap and regrow.

**Changed**
- A felled tree keeps its footprint blocked (user rule), so fell and regrow no longer rebuild path regions and regrow waits on nothing.
- A felled tree is refused by `handle_object_interact` and by strike targeting.

### Client

**Added**
- Trees shake 1-2 px over 100 ms when struck (`object_shake_steps_px`), play `wood_chop` per swing and `tree_fall` once on the fell.
- Felled trees fade out over their stump; a late viewer sees the stump alone; the stump blocks movement, takes no strike, click or hatchet cursor, casts no see-through bubble and is no occluder; tree types without stump art draw nothing.
- The hatchet cursor (`cursor_frame_hatchet`, `general.hba` `sprites/ui_widgets/00` frame 14) shows over trees only while the Hatchet is equipped.
- Item tooltips show a Tool row naming the item's profession (`item_text::tool_value`, lang key `item.tooltip.label.tool`).
- `items.hba` displays 422 (log) and 423 (wooden planks); `sounds.hba` `wood_chop_1..8` and `tree_fall_1..2`.

**Changed**
- `tiles.hba`: the shared `sprites/trees/00` sheet is replaced by one folder per tree, `sprites/trees/<display_id>/` (sheet 00 the six wind frames, sheet 01 the user's stump); `object_animations.json` drops `first_frame` for trees and the loader fills one slot per tree.
- All 19 stump pivots measured against each trunk's own pixels; display 88 uses the user's reworked stump.
- The tree-fall sound is driven by `object_appeared.felled`; the "vanished soon after a strike" heuristic is removed.

### Project

**Changed**
- `map_footprint_strip.py` gains `--per-placement`, `--categories` and `--list-rows`; 3,307 blocked bits under object footprints cleared across 31 `stage/shared/maps/*.map` files (user rule: objects block through footprint data, never the map file).
- `footprint_data.py` gains a `connect_world()` helper.

Summary: Wood Gathering across hb_world migration 0142, the world server's tree nodes and stump streaming (`object_appeared.felled`, `item_cache_row.profession_id`), the client's strike, shake, stump and tooltip work, per-tree art folders in tiles.hba, and the map-file footprint strip. (2026-10-27)
