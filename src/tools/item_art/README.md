# item_art

Turns one painted RGBA source PNG into an item's inventory icon and ground sprite (HB-0738).
Requires Pillow and numpy.

```
python src/tools/item_art/make_item_art.py make <out_dir> log=working/wood/log.png planks=working/wood/wooden_planks.png
python src/tools/item_art/make_item_art.py make --area 768 <out_dir> name=src.png
python src/tools/item_art/make_item_art.py preview --atlas-dir <extracted> --art-dir <out_dir> --dest <sheet.png>
```

- `make` writes `<name>_inventory.png`, `<name>_ground.png` and `pivots.json` to `<out_dir>`.
  Default size is `--longest 39` (ground is 0.5x); `--area N` sizes by content area instead.
- `preview` draws the new art beside existing items (inventory slots and 32px ground tiles, dark and light
  backs, plus 6x close-ups). `--atlas-dir` holds `inventory.png`, `ground.png`, `frames.json`, `items.json`
  extracted from the `item_atlases` entry of `items.hba`; `--compare 112:Ore 372:Potion` picks the neighbours.
- The recipe (trim at alpha 128, premultiplied bicubic, edge colour fill, UnsharpMask 0.5/60/0, alpha cut 128,
  centred pivots) is printed by `--help`.
- Adding the art to an archive is not part of the tool: the user approves the art first.
- Write scratch output under `.claude/scratch/`, and delete it afterwards.
