## Cleanup and bug fixes: bag limit, per-shop buy-back, durability deltas, a unified attack circle and data-driven content

**Fixed**
- A failed shop purchase no longer keeps your gold.
- Logging in with an empty game cache no longer leaves items, monsters and shops missing.
- A character saved somewhere invalid now arrives at their home town instead of being unable to log in.
- Monsters naming an unknown spell no longer risk crashing the server.

- Buying back an item now costs exactly what you sold it for, and selling a stack pays exactly the price shown.

- Double-clicking an item while a shop is open now sells it instead of equipping it.
- Faction shops now check your citizenship on every purchase, sale and repair.
- Repairs show the item's true maximum durability.
- Tab always switches stance, even while moving, swinging or reeling from a hit.
- The Falchion now makes a proper sword swing sound.

**Added**
- Fifteen classic dyes and a Clear dye are sold at the general store: use one, then click a piece of gear to recolour it, and it keeps its colour when dropped or sold back.
- Game masters can create items for and remove items from online players.
- A Black Cat and Black Widow Spider join the bestiary.
- Forty-two classic weapons, shields, armor and helms arrive with their original stats, and the smithy, general store and wizard shop stock the ones they sold in the original game.
- Buying from a shop plays the pickup sound.
- The Arrow Protection tooltip shows its real percentage.
- Berserked creatures and players show a 'Berserked' line on their nameplate.
- Right-click the combat button to toggle safe attack mode.
- Action bar buttons show a tooltip naming what they open.

**Changed**
- Shops buy items back at half price as in the original game, less wear on weapons and armor, and travelers get half again for goods; the tooltip shows the exact offer while a shop is open.
- Every older weapon, armor piece and shop good now uses its original stats and price, and wands save mana by their original MS rating, with new Magic Wand and Advanced Magic Wand tiers at the wizard shop.
- The starting area no longer has mailboxes.
- Your bag limit counts equipped items, and gold never takes a slot.
- Each shop keeps its own buy-back list, and the oldest sale drops off when it fills.
- Gear wear updates instantly without resending your whole inventory.
- Every attack, melee or spell, now reaches the same 15-tile circle.
- Safe attack mode now toggles with the Home key.
- Fonts load only when first shown, so startup and resizing are quicker.
- Walking near sleeping creatures costs the server less.
- The game is smoother when creatures first appear.
- Logins no longer stall other players while a password is checked.

Summary: Classic item prices and half sell-back, dyes, reliable stance switching, bag limits, per-shop buy-back, smoother wear updates and creature loading, one shared attack range and action bar tooltips. (2026-10-15)
