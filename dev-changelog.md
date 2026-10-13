## Bound item fixes and Forge sync

### Client
- Fixed: dropping a bound item is refused locally before the confirm, quantity prompt, sound or request, with the item_bound status line; GM mode included (HB-0511).
- Fixed: the drop sound plays only once the server's inventory snapshot confirms the drop, and the bag no longer hides an item optimistically, so a refused drop neither thuds nor makes the item vanish (HB-0511).
- Fixed: the condensed currency tooltip shows the binding line (Enemy Kill Token reads Soulbound); the bind and unique lines come from one shared helper for every layout (HB-0511).
- Added: sub-type 30 shows as "Angelic Pendant" and 31 as "Boots" on the tooltip sub line; lang `item.subtype.feet` retired (HB-0512, HB-0514).

### Server
- Fixed: GM mode no longer drops a bound item; only the future GM unbind command (HB-0505) frees it (HB-0511).
- Fixed: a refused drop (bound item or full tile) re-sends the inventory so the client restores the item (HB-0511).
- Added: item sub-types 30 `angelic_pendant` and 31 `boots`; 4 is retired as `retired_feet` and never reused (HB-0512, HB-0514).

### SQL
- Changed: world 0058 puts the six angel pendants (62-67) on sub-type 30 (HB-0512).
- Changed: world 0059 sets Walleye and Red Carp to material 8 (fish) and Shoes to sub-type 22, Forge proposals that never landed (HB-0512, HB-0513).
- Changed: world 0060 moves Boots (37) to sub-type 31 (HB-0514).

### Project
- Branch `dev-19-bound-drop-fixes`: no version change (client 0.5.3-alpha, server 0.4.1-alpha, sql 0.3.0-alpha).
- Added: `src/tools/item_editor/forge_drift.py` lists every difference between the Item Forge drafts and the live hb_world items; exit 1 on drift (HB-0513).

Summary: Bound items cannot be dropped by anyone; new sub-types for pendants and boots; Forge drift check. (2026-10-13)
