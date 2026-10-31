## Herbalism

### Client

**Added**
- HB-0815 herbalism: a herb plant (gameobjects 1175-1205, gather row action 4 in the interaction cache) is interactive only with Herbalism (profession 5) learned: hover brightens it with the interact hand, a click walks in and sends `object_interact_request`. `herb_gather_state` (0x023E) drives the local pick: the pick-up motion holds its second frame for the 2 s pick (bounded ~25 s, stands up if no end state arrives) then finishes; `herb_gather_motions` (0x023F) shows other players the same hold. A world click cancels with `herb_gather_cancel_request` (0x023D); a click on the plant in hand is ignored (PM ruling over A.5). Feed lines `feed.herb_gathered` / `herb_ruined` / `herb_interrupted` / `herb_gone`, notices 73-75 (`world.notice.herb_*`), item material 12 shows `item.material.plant`. New `in_game_screen_herbs.cpp`; shared `entity` gains `release_frame_hold` and `action_seconds_left` (client-only callers).
- HB-0815 sound: `sounds.hba` gains `sounds/world/herb_gather.ogg` (user-supplied `gathering.mp3`, `convert_to_ogg.py` at its supplied level), id `effect_herb_gather`, world event `herb_gather`; played positionally for the whole pick (own pick at the plant, others at the gatherer) and cut when the pick ends.
- HB-0815 art: `tiles.hba` objects/06 frames 52-82 (displays 1589-1619; the four herbal roots two variants each), tile-centred pivots (`16 - w/2`, `32 - h`), normal object layer (not ground); Glowcap (1618) light emitter (brightness 0.5, tint 140/255/210, flicker 0.03, pool 3.0 x 1.8). `items.hba` bag and half-size ground frames 438-464, `items.json` displays 424-450. Seven lang keys plus `item.material.plant`.
- Grass: displays 1589-1619 opt out of grass intrusion (`HERB_DISPLAY_IDS` in `export_grass.py`); the user's newest painter work re-exported into `general.hba`.

**Changed**
- Tree wind v2 (`tiles.hba`): the 19 wind trees' `sprites/trees/<id>/00` sheets go from 6 to 12 frames (the user's v2 strips, re-rendered once, matched to current displays by pixels including the HB-0809 renumbers 1, 2, 10, 49, 50, 51); each frame table is 12 equal cells with the old pivot; `data/object_animations.json` rows become `frame_count` 12 at 8.0 fps, the same 1.5 s loop. Stumps unchanged; no code change.

### Server

**Added**
- HB-0815 herbalism: a 2 s server-timed pick started by `object_interact_request` on a herb; gates at start and at completion (learned, no weapon equipped, rank skill, bag room, range 1, plant present / not claimed); success 20% at skill 1 to 80% at 400 (`herb_success_permille`); a ruin uses the plant up and still trains (same gain curve as mining); the herb goes to the bag (a full bag refuses before the wait, or cancels at completion leaving the plant); every cancel trigger (step, attack, cast, hit, death, warp, equip, other clicks, a fishing cast) ends the pick through `interrupt_gathering`; viewers' pick-up motion bundled per tick (at most 255 per message). Wire 0x023D-0x023F, notices 73-75. New `world_runtime_herbs.cpp`, `shared/game/herbalism.h`.
- HB-0815 herb spawner (`herb_spawner.{h,cpp}`): pools from terrain at map load (flowers on open grass from `stage/server/data/herb_ground.json`, roots at the foot of trees and rocks, berry bushes on forest edges in clusters of 2-4, mushrooms in tree shade, Glowcap on underground maps), exclusions for buildings, entries, NPCs and other plants; cap = pool x `maps.herb_density` / 5000 per group (at most 300; first value 1/200 measured too sparse: 9 plants on travelerzone); a used plant respawns in its 32-tile area after 15-30 min; a short group tops up 8 plants a minute until it holds its cap. Per-map pool bake cost logged (10-82 ms). Self-test suite `self_test_herbs` (world self-test 3626/3626).
- `export_grass.py` writes `stage/server/data/herb_ground.json` (tiles whose grass mask covers at least half the tile; 2322 tiles), shipped to `bin/server/data` by `deploy_assets.py`.

### Database

**Added**
- HB-0815: world migration 0182 adds Herbalism: profession 5 (primary, skill 400, learn 1000 gold), Marta's trainer offering 4113, 27 herb items 196-222 (item_type 6, sub_type 38 herb, material 12 plant, profession_id NULL, stack 100, value by rank), 31 plant gameobjects 1175-1205 (category 5, no footprints), new tables `herbs` (27: group, rank skill, item, weight) and `gameobject_herbs` (31 variant links), `maps.herb_density` (0-100, after `rock_tier`; 50 on 27 maps, 25 on middledungeon and middlemine) and English names and descriptions. Inserts never overwrite a row they did not create. Proven on an hb_verify copy (re-run a no-op); applied on DEV boot. 27 Forge drafts synced (drift: only the unrelated Dye draft).

### Tools

**Added**
- HB-0816 grass painter: per-pass `bald_mode` ("noise" default, "connected"). Connected bald patches grow from seeds on grass pixels through connected grass only (stopping at mask gaps and footprint tiles), with a noise wobble on the edge; a mask edit rebuilds only around the edited tiles (60-110 ms; a whole area takes 0.3-1.4 s). Noise mode renders byte-identically (efarm checksums unchanged); patches spanning more than one grass region dropped from 2-6 to 0 in four test settings. `clean_pass` validates the key. The client ignores `bald_mode` until the port (`.claude/design/plans/grass_bald_connected.md`).
