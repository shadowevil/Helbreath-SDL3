## Item binding and uniqueness

### Client
- Added: item tooltips show the binding line (Soulbound, Soulbound on Equip, Account Bound) and the uniqueness line (Unique, Unique - Equipped, Unique - Equipped (N)) under the name band (HB-0502).
- Added: status feed notices for a refused bound-item drop, the equip limit and a held unique item, notice codes 28-30 (HB-0502).
- Added: mastery gains play the 1999 skill-up sound (E23, event `mastery_gain`) and post "+N <mastery>" to the status feed, diffed from successive `character_masteries` snapshots (HB-0503).
- Fixed: a creature on the tile under the cursor can be hovered and clicked when the player's own body is drawn over it (HB-0504).
- Added: the chat channel is sticky - an invoked channel (faction today) stays selected across lines until another is invoked or the two-press empty-Backspace clear; stickiness is a property of the channel's invoker row, so new channels inherit it, and command mode stays one-shot (HB-0508).
- Added: Ctrl+Backspace and Ctrl+Delete delete the previous / next word in every text field, OS style, with key repeat (HB-0509).
- Added: Ctrl+Left / Ctrl+Right move the caret by word in every text field, and Shift+Ctrl extends the selection by word, OS style with key repeat (HB-0509).
- Fixed: hovering from item to item no longer hitches - flat kit rounded shapes draw as nine slices of one size-independent bitmap instead of baking and uploading three full-size rasters per new tooltip size; Debug sweep 16 bakes / 131.6 ms with 31-54 ms hitch frames -> zero bakes, no hitch frames, pixel-identical output (HB-0510).
- Removed: the empty item display 297 (no model, no frames, used by no item) from items.json (HB-0507).
- Changed: the tooltip's mastery name resolves through the shared `item_text::mastery_name` (HB-0503).

### Server
- Added: the world loads `items.unique_equipped_limit`, `is_unique` and `bind_type`, and sends them in each item cache row (u8 at offsets 46-48) (HB-0502).
- Added: a soulbound-on-pickup or account-bound item, or one bound by equip, cannot be dropped (notice 28); equipping past `unique_equipped_limit` is refused (notice 29); a held unique item cannot be obtained again by pick-up, shop buy, buy-back or spell grant (notice 30). GM mode passes all three (HB-0502).
- Added: the first equip of a soulbound-on-equip item sets `player_items.is_soulbound`; inventory item entries append u8 `is_soulbound` (28 bytes) (HB-0502).
- Fixed: selling a bound item keeps its bind through buy-back; nothing clears `is_soulbound` except the future GM unbind command (HB-0505) (HB-0502).

### SQL
- Added: `items.unique_equipped_limit`, `is_unique` and `bind_type` (0 none, 1 soulbound_on_pickup, 2 soulbound_on_equip, 3 account_bound) after `faction_restriction` (HB-0502).
- Added: `player_items.is_soulbound` and `buyback_history.is_soulbound` after `current_durability` (HB-0502).
- Changed: world 0057 makes the Enemy Kill Token (item 68) soulbound on pickup (HB-0502).

### Project
- Branch `dev-18-item-binding`: no version change (client 0.5.3-alpha, server 0.4.1-alpha, sql 0.3.0-alpha).

Summary: Items can be unique, unique-equipped, soulbound or account bound; mastery gains are announced. (2026-10-13)
