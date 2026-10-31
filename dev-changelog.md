## Herbalism

### Client

**Changed**
- Tree wind v2 (`tiles.hba`): the 19 wind trees' `sprites/trees/<id>/00` sheets go from 6 to 12 frames (v2 strips from `working/tree_animation/v2`, matched to current displays by pixels, including the HB-0809 renumbers 1, 2, 10, 49, 50, 51); each frame table is 12 equal cells with the old pivot; `data/object_animations.json` rows become `frame_count` 12 at 8.0 fps, the same 1.5 s loop. Stumps unchanged; no code change (count and rate are data).
