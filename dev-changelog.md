## Hero flames and Enemy Kill Token

### Client
- Changed: `hero_item_flameburst` draws with additive blending (`"blend": "add"` in effects.hba data/effects.json) (HB-0500).
- Added: Enemy Kill Token art, display_id 374 in items.hba data/items.json, inventory 24x24 and ground 14x9 atlas frames 391, Lanczos-reduced from the 71x71 source (HB-0501).

### SQL
- Added: world 0056 adds the Enemy Kill Token, item 68 (currency, unlimited stack, display 374, not for sale), with its enUS name and description (HB-0501).

### Project
- Branch `dev-17-hero-flame-and-ek-token`: client 0.5.3-alpha (server 0.4.1-alpha and sql 0.3.0-alpha unchanged).

Summary: Hero flames glow additively; new Enemy Kill Token currency. (2026-10-13)
