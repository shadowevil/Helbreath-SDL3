## Ground item labels

### Client
- Added: ground item labels draw on a borderless dark translucent plate with the shared tight corner radius (HB-0497).
- Added: overlapping ground labels are pushed apart vertically, Diablo 2 style, each staying near its own item (HB-0497).
- Added: clicking a ground label walks to its item's tile through `issue_move_to`, ahead of the world pick; the hit area is the nudged plate, with a lighter fill on hover (HB-0497).
- Added: ground currency labels show the grouped amount ("1,250 Gold") via `item_text::currency_label` and lang key `item.ground_label.currency` (HB-0497).
- Changed: the ground label font is 3 px smaller, and label widths are cached per text and scale (HB-0497).

### SQL
- Added: world 0055 restores the six tier-0 angel pendants as items 62-67 (display 341-346, effect_id1 = summon_pet t0 effects 12-17) with enUS names and descriptions (HB-0499).

### Project
- Branch `dev-16-ground-item-labels`: client 0.5.2-alpha (server 0.4.1-alpha and sql 0.3.0-alpha unchanged).

Summary: Ground item labels reworked; angel pendants restored. (2026-10-13)
