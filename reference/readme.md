# reference

Prior-work and source reference material. **Read-only by convention; nothing in here is
consumed directly by the build, the asset pipeline, or the game** — it informs design and
serves as ground truth for verification (see `docs/decisions.md`, *prior work*).

| item | what it is |
|---|---|
| `png_sprites.7z` | 1:1 PNG-payload versions of all original sprite paks (266MB archive; working copy extracted to `build/png_sprites/` when needed). Pixel source of truth for the asset compiler. |
| `sprites_final/` | Output of the previous remake attempt — semantically renamed/categorized processed sprites. Desired-output example, especially the effects; items were fully redesigned. |
| `item_sprite_metadata.json` | Prior item-system metadata (313 items, display-id binding, gender-merged paks, atlas views). Design reference for the new item system. |
| `pak_editor_settings/` | The 324 per-pak settings JSONs from ConvertPAK2 (`repos2`) — machine-readable human decisions (color keys, cluster/fuzzy modes, brightness thresholds, per-frame selections) keyed to original pak names. Recipe v0 for the batch replayer. File names keep their original casing because they mirror original pak file names. |

Related, outside this repo: ConvertPAK2 tool source at `C:\Users\ShadowEvil\source\repos2\ConvertPAK2`;
pak reader references at `C:\Users\ShadowEvil\source\repos\PAKLibC` (C++) and `...\PAKLib` (C#).
