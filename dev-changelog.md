## Citizenship, city tax, City Hall knights, vendor pricing and a command palette

### SQL
- Added: world 0061 adds William, the City Hall Officer, with his conversation and citizenship offering; the old `npc_offerings` kind CHECK is retired via `retire_check` (HB-0515).
- Added: world 0062 adds William's Civilian/Combatant engagement offering, and `characters.engagement_changed_at` (nullable, NULL = never switched) (HB-0519).
- Added: gamedata 0001 seeds `town_treasuries` (faction, gold); `town_treasuries.tax_remainder` (hundredths of a gold, CHECK 0-99) carries the city tax's dropped fraction (HB-0516).
- Added: `shop_item_costs` and `shop_items.gold_price` give vendor listings multi-currency prices (HB-0506).
- Added: world 0063-0066 add The Aresden Knight and The Elvine Knight (creatures 102/103) at (33,44) in cityhall_1/cityhall_2, their conversations, buy-only shops 4/5 and hero gear pricing (HB-0520).
- Added: world 0067 adds the Recall Scroll (item 70: scroll 32, paper 9, `cast_on_self` effect 48 casting Recall, spell 56) (HB-0524).
- Changed: Schemata vendored at v0.1.0-rc.20 (SCH-0041 `renamed_from` column rename, SCH-0042 expand/contract docs), with `table_builder::renamed_from` in `models.h` (HB-0521).
- Changed: `items.sell_price` renamed in place to `items.value`; added `items.is_sellable` (default 1) and `shops.buy_rate` (per mille, default 1000); gold is an ordinary `shop_item_costs` row (currency 1) (HB-0521).
- Added: world 0068 is a new baseline in the renamed shape; world 0069 marks currency, hero and worthless items unsellable, values hero gear at 12500 and backfills a gold cost row for every listing; `items.buy_price` and `shop_items.gold_price` stay until HB-0526 (HB-0521).
- Added: `shops.faction_restriction` (0 anyone, 3 Aresden, 4 Elvine), and world 0070 restricts shop 4 to Aresden and shop 5 to Elvine (HB-0527).
- Removed: `items.buy_price` and `shop_items.gold_price` (the HB-0521 contract step, a DEV destructive boot); world 0071 is a new baseline without them (HB-0526).
- Added: `chat_commands.category` (0 general, 1 admin, 2 movement, 3 items, 4 social); world 0072 files `/gm` under admin (HB-0529).
- Added: world 0073 seeds `/reload` (id 2, admin, role 50) and its replies; world 0074 makes `/gm`'s parameter boolean (value_kind 9) and counts cache resources in the reload reply (HB-0477, HB-0529).
- Changed: `schema::apply_pending_data_migrations` can return the applied count through an optional out-parameter (HB-0477).

### Server (login/world)
- Fixed: tokens were counted as gold when pricing vendor listings (HB-0506).
- Fixed: `item_effect_key` maps `cast_on_self`, so its tooltip line and effect description bind (HB-0524).
- Added: citizenship at William for a level-19 Traveler, raising them to level 20 and setting engagement to civilian (HB-0515).
- Added: Civilian/Combatant switching at the player's own town hall, with cooldown `city_hall.switch_cooldown_minutes` (default 60); a criminal cannot return to Civilian (HB-0519).
- Added: city tax `shop.city_tax_percent` (3%), charged on the whole trade total and rounded down, credited to the shop map's town treasury with the fraction carried in `tax_remainder`; the rate never travels to the client (HB-0516).
- Changed: a shop values each unit at floor(value x `buy_rate` / 1000), taxes the stack total once, and refuses unsellable or worthless items; repair and the cache `sell_price` use the after-tax value (HB-0521).
- Changed: a listing's price is only its `shop_item_costs` rows, gold being currency 1; a listing with no cost row is dropped (HB-0521).
- Changed: the item cache row drops `buy_price` and gains `u8 is_sellable` (HB-0521).
- Added: a faction shop opens only for its own citizens, otherwise notice 42 `shop_wrong_faction`; GM mode opens any faction shop and lists, buys and buys back faction-restricted wares (HB-0527).
- Added: self-tests for the sale rules, the tax carry and faction shops.
- Added: `chat_command_request`/`chat_command_result` carry a `u16 request_id` echoed on every path; resource 19 rows carry `u8 category`; `chat_command_result::max_arguments` is 5 (HB-0529).
- Added: `/reload` (GM) applies pending data migrations, runs the content sweep and answers the caller when it finishes with groups, migrations and cache resources, or `command_failed` with the restart reason; chat commands can defer their result (HB-0477).
- Changed: `/gm` reads a parsed boolean and still toggles when omitted (HB-0529).
- Fixed: content reload fingerprints now cover every table each loader reads: `shop_item_costs` and `items` for shops, item sets and localization for items, localization for spells, so price-only and text-only edits reload (HB-0530).

### Client
- Fixed: the Character window doll draws the cape behind armour (layer constants in `character_sheet_dialog.h`), and the lamp shadow cutout excludes worn gear, so shadows no longer show through capes (HB-0520).
- Fixed: NPC dialogue bar buttons wrap instead of overflowing (HB-0520).
- Fixed: the item tooltip no longer draws an empty divider band, and `cast_on_self` shows "Casts {spell} on you." (HB-0524).
- Fixed: dropping an unsellable or worthless item on a shop is refused without a sell confirm and posts `world.notice.not_sellable` (HB-0525).
- Fixed: the `not_enough_currency` notice names the currency (HB-0521).
- Added: a Yes/No confirm (`yes_no_dialog`, replacing `drop_confirm_dialog`) for the engagement switch (HB-0519).
- Added: the knights' portraits and conversations, and shop listings priced in several currencies (HB-0506, HB-0520).
- Added: notice 42 shows "This merchant serves only the citizens of their own town." (HB-0527).
- Changed: shop costs draw every currency as `<icon> <amount>` on one line via `gold_price::draw_currency`, with a hover tooltip naming non-gold currencies (HB-0528).
- Changed: the tooltip hides the price of unsellable items; repair still quotes from `sell_price` (HB-0521).
- Added: the command palette on `/`: commands grouped by category with Recent first, fuzzy search over invoker and description, ghost completion, the current argument underlined, live per-argument validation, and "No commands available"/"No commands match" states (HB-0529).
- Changed: a sent command keeps the input open ("Sending...") until its matching reply; errors stay under the line instead of the chat log; ok texts fill `{0}..` from the reply args and `command_failed` shows its reason (HB-0477, HB-0529).
- Added: `DEF_CLAUDE_TESTING` bridge widgets for the chat input and palette plus `chat_command_sending`/`chat_command_reply` journal events (HB-0529).
- Removed: the unused `shop.cost_line` lang key (HB-0528).

### Project
- Added: `src/tools/npc_builder/` bakes NPCs from player bodies and gear, with a local web editor and an equipped doll view (HB-0517).
- Changed: `forge_drift.py` compares `value` and `is_sellable`; `extract_world_seed.py` adapts `sell_price` to `value` and drops the retired price columns (HB-0521, HB-0526).
- Added: `db_migrate_verify.ps1` step 10 boots copies of the live schemas with the new build, catching live-only upgrade failures (HB-0518).
- Added: `dev_servers.ps1 -AllowDestructiveSchema` passes `--allow-destructive-schema` to the first start only.

Summary: City Hall citizenship and engagement switching, a carried city tax and town treasuries, the faction knights' hero shops, the value/is_sellable pricing reshape on Schemata rc.20, the Recall Scroll, a command palette and in-game content hot reload. (2026-10-13)
