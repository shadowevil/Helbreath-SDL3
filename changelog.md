## Items can be dropped on the ground and picked back up, and healing potions can now be drunk to heal

**Added**
- Consumable items can be used: double-click a potion in your bag to drink it. The first, a Small Health Potion, restores 5-35 health, is consumed on use (a stack loses one), and has a short cooldown between drinks; a brief "wait before using that again" message shows if you drink too fast.
- Item tooltips now show a green use-effect line for consumables (e.g. "Restores 5 to 35 HP").
- Dropping a stack now asks how many: a "Quantity" window with a typed field, - / + steppers, and a range hint lets you drop part of a stack (the rest stays in your bag) with Drop / Cancel; dropping a single item is unchanged. With drop warnings on, the confirm is shown first, then the amount picker.
- Picking up a stackable item now merges into your existing stack of the same item instead of making a second one (overflow past the stack limit starts a new stack).
- The Quantity and Drop-confirm windows now size to fit their content instead of a fixed box, removing the extra whitespace.
- A stacked item shows its quantity as a small count in the corner of its bag icon, and its tooltip shows the stack size.
- Stacks now count toward your bag's item limit by their full quantity (so a stack of 30 potions uses 30 of the limit); gold is exempt and never counts.
- Drag an item out of your bag onto the world to drop it on the ground where you stand; it appears as its icon on that tile.
- Click your own character to pick up the item you are standing on; holding the button keeps grabbing the next one until the tile is clear or your pack is full.
- A tile holds a small stack of dropped items (a configurable per-tile limit); only the top item shows and is the one picked up, and a drop onto a full tile is refused rather than destroying an item.
- A freshly dropped item is reserved for the person who dropped it for 15 seconds - shown faded to everyone else - then becomes free for anyone to take.
- Dropped items disappear on their own after 5 minutes if no one picks them up.
- Brief on-screen messages explain a refused drop or pickup (no room here, pack full, not yours yet, the item is gone).
- Dropping an item now asks you to confirm first ("Drop <item>?", Drop / Cancel) with a "Don't ask again" checkbox; a "Don't warn me before dropping items" option on the Settings Game tab turns the prompt off.
- Holding Alt shows the name of the item on each nearby tile (with a "..." hint when a tile holds a stack); a "Ground item names" Setting chooses whether Alt is hold-to-show or a press-to-toggle.
- The mouse turns into an animated grab hand while hovering an item on the ground.

**Changed**
- Item, map, and creature names now show the game world's raw internal name (e.g. "small_health_potion", "default") until the translation-delivery system is built - a deliberate temporary state so any text that still needs localizing is obvious on screen rather than cosmetically hidden. Item descriptions show a matching placeholder line. (Menus, settings, and item stats like "Consumable" / "Glass" are unaffected - those are already-authored interface text.)

**Fixed**
- Dialog text (the Character window stats and the like) no longer looks jagged or fuzzy when a window is scaled - every letter sits on the same clean line and lands on whole pixels, and the scaled font size is rounded to a clean half/whole pixel, at any interface scale.

Summary: items can be dropped onto the world and picked back up, with per-tile stacking and a hard cap, a 15-second owner reservation (faded for everyone else), a 5-minute despawn, a full-pack pickup limit, and clear refusal messages. Dropping asks for confirmation (skippable), holding Alt names the items on the ground, and the cursor becomes a grab hand over them. Consumables can now be used - double-click a potion to drink it - with the first Small Health Potion healing 5-35 HP on a short cooldown. Server-authoritative throughout; the dropped item moves out of your saved bag onto the world and back. Also fixed: scaled-window text now renders crisp on a shared baseline. (2026-06-30)
