## Wings, Gods Hand and a new mailbox

### Client

**Added**

- God's Hand effect: a crown above the caster after the uniform wind-up, a ray stretched from the crown to a front moving out from tile 1 at 60 ms a tile (`draw_frame_stretched`, along the length only, nearest filter, the one user-approved `// scale-ok` stretch), a travelling contact head repacked offline into 8 headings N..NW, an echo on each band beat and the impact on the aim-tile beat; crown, beam and contact cast light. New `ray` block in `spells.json` (`start_tiles`, `ms_per_tile`, `linger_ms`, `crown` / `beam` (`length_px`) / `contact` / `impact`), documented in `effects/schema.md` 6r. `effects.hba` gains five `sprites/effects/gods_hand_*` sheets and records; `sounds.hba` gains `effect_gods_hand_beam` (on cast) and `effect_gods_hand_impact` (on the impact). No packet change.

**Changed**

- Mailbox art: display ids 1031 (sw) and 1032 (se) draw from a new 25x50 own sheet `sprites/dynamic_objects/mailbox/mailbox` in `tiles.hba` through `object_art.json`, pivots (3,-22) for both (the old se frame sat 4 px lower, an authoring slip); sheet 04 frames 6-7 are now unused; footprint, DB and server unchanged.

### Server

**Added**

- Spell outcome targets 7 `ray_band` and 8 `ray_impact` (`src/shared/game/spell.h`) for God's Hand: the band walks from tile 1 toward the aim, up to `line_length_tiles`, each step tile taking the full roll and its side tiles the splash share, every tile once, stopping before the zone (band tiles that would land with or after the zone are dropped); the zone is a square of the row's radius on the aim, centre full and ring splash, landing as one beat after the band. The caster is never struck by either; the loader accepts both and refuses multi-strike on them. No wire change: `emits_beats` 3 (direct_only) gives a beat per centre-line tile, 2 (single_at_aim) one beat at the aim.
- Self-test `self_test_ray`: sweep of aims and radii (no repeats, no caster or zone tiles, band stops before the zone, length cap, diagonals land before the zone) and a full path (one zone beat, exactly one hit per creature, caps hold).

### SQL

**Added**

- Trial wing items added and withdrawn (the art did not reach the wanted quality): world 0231 seeded items 310-312 (display 459-461); player 0012 clears their `player_items` copies and world 0232 deletes the items and their enUS rows in a later boot (the player 0004 / world 0089 order). Net world content is unchanged: 0232's content sha256 56ff1563... equals 0230's.
- World data migration 0233 adds God's Hand (spell 66, `gods_hand`, set 72, outcomes 243 band 30-50 and 244 impact 50-80, 50% splash, both INT-scaled like Earth Shock Wave): circle 9, INT 200, mana 190, magic, line from tile 1 up to 13 tiles at 60 ms a tile, caps 1/1, can_target_self 0, learnable via GM `/learnspell` only; enUS name and description; content sha256 819bfe31... measured from a fresh chain. Cast range stays the shared 15-tile reach (HB-0415).

Summary: New mailbox art; the God's Hand spell on the server.
