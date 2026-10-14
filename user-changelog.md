## Cleanup and bug fixes: bag limit, per-shop buy-back, durability deltas, a unified attack circle and data-driven content

**Fixed**
- A failed shop purchase no longer keeps your gold.
- Logging in with an empty game cache no longer leaves items, monsters and shops missing.
- A character saved somewhere invalid now arrives at their home town instead of being unable to log in.
- Monsters naming an unknown spell no longer risk crashing the server.

- Buying back an item now costs exactly what you sold it for, and selling a stack pays exactly the price shown.

**Added**
- Buying from a shop plays the pickup sound.
- Action bar buttons show a tooltip naming what they open.

**Changed**
- Your bag limit counts equipped items, and gold never takes a slot.
- Each shop keeps its own buy-back list, and the oldest sale drops off when it fills.
- Gear wear updates instantly without resending your whole inventory.
- Every attack, melee or spell, now reaches the same 15-tile circle.
- The game is smoother when creatures first appear.
- Logins no longer stall other players while a password is checked.

Summary: Bag limits, per-shop buy-back, smoother wear updates and creature loading, one shared attack range and action bar tooltips. (2026-10-14)
