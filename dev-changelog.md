## Item affixes as 1999, and the ticket board brought up to date

### SQL

**Added**
- HB-0840 schema in the model:
  - `affix_attributes` (id, internal_name, affix_kind 1 prefix / 2 suffix, item_classes bits 1 melee / 2 armor / 4 shield / 8 ranged, color_id);
  - `affixes` (id, internal_name, attribute_id FK, version 1-255 UNIQUE per attribute, effect_id1 NOT NULL UNIQUE + effect_id2..4 FK NO ACTION, price_flat, price_multiplier_pct);
  - `affix_stores` and `affix_store_entries` (roll_chance DECIMAL(5,4), affix_id ON DELETE CASCADE), plus `items.affix_store_id`;
  - a nullable indexed `affix_id`, with no FK, on `player_items`, `ground_items` and `buyback_history` (the server nulls dead ids).
- `item_effects.proc_chance` DECIMAL(5,4) DEFAULT 1, with CHECKs 0-1 and "= 1 or on_attack". New effect kinds 27 weapon_damage_bonus, 28 poison_on_hit (lifetime NULL = until resisted), 29 critical_strike_capacity, 30 attack_speed_percent, 31 durability_percent, 32 weapon_damage_dice_sides and 33 physical_absorb_location. New `items.damage_dice`, the 1999 dice count.
- World migrations:
  - 0190-0192: first affix seeds, `/createitem` parameters, and the SCH-0044 staged add for the proc_chance CHECKs (Schemata R50, SCH-0058).
  - 0193: affix tints use the 1999 weapon colours, `appearance_colors` usage 6 ids 38-47.
  - 0194: chat value kind 11 `affix_ref`.
  - 0195: removes the non-1999 "of Mana Save" affix.
- World migrations 0196-0200: the 1999 versions. Nine attributes, with 103 affixes (one per value 1999 could roll) and 116 dedicated effect rows. Prices follow the 1999 sell rule. Store 1 `weapon_common` and store 2 `armor_common` carry chances that reproduce the 1999 odds under the rarest-first roll. Dice counts are set for 18 weapons, and the descriptions are reworded.
- World baseline 0201, cut from DEV: the first baseline with DECIMAL columns, written as fixed-point literals.

### Server (login/world)

**Added**
- Fixed affixes: an affix is a version of an attribute, acting through up to four dedicated effect rows. `item_service::copy_effects` resolves type plus affix effects for combat, durability, price and the tooltip. Load faults cover slot gaps, repeats, duplicate kinds, more than one on_attack effect, an orphan attribute, a duplicate version and name clashes, through checks both servers share.
- `/createitem --store [id]` rolls an affix from a store, rarest first (`roll_affix_from`); `--affix <id|version|attribute>` sets one, where an attribute name picks its lowest version. Creature drops do not exist yet (HB-0132), so nothing else rolls; the drop gate is HB-0847.
- Effects:
  - 1999 poison on players and creatures: no stacking, resisted at landing, a `combat.weapon_poison_tick_ms` tick (12000), and a shake-off roll each tick.
  - Damage dice: max += sides * `damage_dice`.
  - Critical strike capacity and attack speed (`world_rules.attack_swing_floor_ms` 300).
  - Durability percent.
  - Absorption per hit location, with an 80% cap in total.
  - Evasion counts on a shield.
  - Broken pieces give nothing.
- Removing an affix reverts carried copies to the base item. `null_dead_affix_ids` runs at boot and on sweeps, guarded by a successful read. `/reload` refuses a catalog that reuses an affix id (read or faulted) for another attribute.
- Wire:
  - `inventory_item` 37 bytes (u16 affix_id);
  - `item_effect_cache_row` 20 bytes;
  - the item cache row adds a `damage_dice` u8;
  - cache resource 31 carries attributes, then affixes (attribute_id, version, four effect ids);
  - resource 32 is `loc_affix`;
  - `world_rules` 54 bytes, with `weapon_poison_tick_ms`.
- Shared `rich_text::parse(..., argument_inks, ...)` overload; chat value kind `affix_ref` (11).

**Changed**
- `affix_color_of(dye, affix, type, affix_item_class)`: an affix tints weapons only, as in 1999. A dye beats the affix, which beats the type. The world `copy_tint` and the login doll agree.

### Client

**Added**
- Affixed names via positional lang templates (`item.name.with_prefix` / `with_suffix`), one shared name per attribute (`affix.<attribute>.name`). Names are drawn everywhere in a pale version of the copy's tint (`pale_toward_white`).
- One tooltip line per affix effect, in the normal effect colour. Client-filled `{inflicts}`, `{duration}`, `{location}`, `{max_damage_gain}` and `{tick_interval}`, e.g. "Maximum damage +2", "inflicts Poisoned until resisted ... every 12 seconds".
- Tooltip and sheet damage, haste and dice sides sum the type's slots plus the affix's (`copy_effect_value`, `worn_effect_total`), matching the server.
- `--affix` suggestions list each version as "Name (vN)" plus the bare attribute.
- Kit: argument inks in `paragraph`, `message_popup_body`, `yes_no_dialog` and the status feed.

**Changed**
- `item_art::color_of_copy` resolves dye > affix > type with the weapons-only rule.
- In the command palette, Enter sends a value already typed exactly (case included, or a numeric id) instead of replacing it.
- The pale item-name ink applies only to affixed copies: `tint_name_ink` / `name_ink` take the affix id, `copy_tint_name_ink` serves the feed and drop prompt, and the pickup feed passes its copy's affix; dyed or type-coloured items without an affix keep their normal ink (HB-0849).

### Project

**Added**
- Ticket audit of all 71 active tickets against the code and git history:
  - closed with commit links: HB-0815, HB-0818, HB-0820, HB-0833, HB-0834 (merged in dev-53) and HB-0719 (built as HB-0727, d74b513a);
  - unblocked: HB-0536 and HB-0825;
  - moved to user_review: HB-0652 and HB-0675;
  - stale references and partial fixes noted on 11 tickets;
  - filed: HB-0839.
- HB-0840 design and contracts (`.claude/design/plans/item_affixes.md` D1-D16, `item_affixes_contracts.md` sect. F and G).
- Follow-ups filed:
  - HB-0842 On Activate;
  - HB-0843 uniqueness groups;
  - HB-0844 chat item links;
  - HB-0845 persistence desync;
  - HB-0846 armour mana affixes;
  - HB-0847 valuable-drop gate;
  - HB-0848 Forge affix page.
- Rules and docs:
  - The chance-rolls-rarest-first rule is in CLAUDE.md.
  - The kit docs are updated.
  - Schemata R51 is filed as SCH-0061, and R50 is noted as shipped in rc.26 (not yet vendored).
- `extract_world_seed.py` reads DECIMAL columns, and its TABLE_ORDER covers the affix, store and herb tables, parents first.

Summary: Item affixes end to end in 1999 form - schema, seeds and baseline (world 0190-0201), server rolls, effects, cleanup and reload guards, wire and cache, client names, tooltips and tints - plus a ticket board audit and seed-extractor fixes. (2026-11-03)
