## New fonts, sharper interface art, solid buildings you can walk behind, a usable mailbox, and live server settings

**Fixed**
- A typing mistake in the server settings file no longer makes the world quietly run on default settings; the server now refuses the file and says where the mistake is, and also points out any misspelt setting names in it.
- Buying or picking up more of an item than one stack can hold now starts a new stack rather than making one oversized stack.
- New items no longer land outside the bag window when the bag holds many items.
- Large buildings no longer pop into view late; they appear as soon as any part of them reaches the screen.
- Your character is now hidden by the part of a large building that stands in front of them, instead of drawing over its walls.
- Thin objects such as lamp posts and fence rails can no longer be walked through.
- The experience numbers under the action bar are no longer cut off by the bottom of the window.
- The character, bag, spellbook and settings buttons now show a pressed look while held.
- The close button on a window no longer covers its scroll bar or its first line.
- A minimap placed at the bottom of the screen no longer hides under the action bar.
- Esc now cancels every confirmation popup, and a failed world entry shows a clear button back to character select.
- Opening a window no longer causes a brief stutter, and reopening one costs nothing.

**Added**
- Most server settings can now be changed while the world is running, and take effect a few seconds after the file is saved.
- The settings file now explains every setting beside it, including whether a change applies at once or needs a restart.
- Creature damage, health and respawn speed can each be scaled for the whole world with one number.
- Wounded creatures that are left alone now slowly heal back to full health.
- More of the world's rules can be tuned, such as creature attack pacing, chat limits, equipment wear, shop prices and how much health a revived character returns with.
- Server rule changes reach players without relogging, and the character sheet, level-up window and shop follow them.
- Picking up a stack that only partly fits now takes what fits and leaves the rest on the ground.
- A new set of fonts across the game, with smooth text and separate faces for combat numbers, small overlay text and the general interface.
- Buildings, trees and other placed objects now block the tiles they stand on, while the open ground beside and behind them is walkable.
- A see-through bubble fades the part of a building around your character when you stand behind it, so you can always see where you are and who is near you.
- Mailboxes can be clicked to open a mailbox window, with their own envelope cursor, and interactive objects light up under the mouse.
- Your coordinates now show in a small tab under the minimap, which moves above it when the minimap sits at the bottom of the screen.
- Every popup has a button you can click, the main action stands out in bold, and a slow wait offers Cancel after 5 seconds.

**Changed**
- Lowering the stat or level limits below what an existing character already has is refused rather than applied.
- The bag limit now counts stacks and worn equipment as slots, not the total number of items, and gold never takes a slot.
- Characters with impossible stats are reset so their points can be spent again, instead of being refused entry.
- The action bar buttons, combat button, minimap frame, big map, window corners, checkboxes and close buttons use new, sharper artwork that stays crisp at any resolution and scale.
- The action bar's location panel has a new gold frame and shows only the map name.
- The big map is now a wide parchment panel.
- Objects are drawn from further away.

**Removed**
- The decorative damage-numbers option; combat numbers now always use the new combat font.

Summary: The game gets a new font set, sharper interface art and solid world objects you can walk behind with a see-through bubble, plus the first usable object, the mailbox. Server settings are documented, checked and reloadable without a restart, creatures heal when left alone, and the bag limit counts stacks. (2026-10-04)
