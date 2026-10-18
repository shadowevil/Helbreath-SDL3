## Primitive Battle Staff with cast-on-attack, Primitive Short Bow, and staff art

### SQL

**Added**
- World data migration 0098 seeds item 133 Primitive Battle Staff (two-handed `equip_position` 9, wand sub-type 12, Staff and Wand mastery 6, damage 1-4, durability 300, display 375, value 50), its effect row 69 `cast_magic_missile_on_attack` (kind 12, trigger 5, Magic Missile looked up by name), the `effect.cast_on_attack.description` text, and Gandalf's shop listing (`shop_items` 370, 50 gold).
- World data migration 0099 seeds item 132 Primitive Short Bow (from Item Forge 0132: bow sub-type 10, Archery mastery 7, arrows ammo 11, damage 1-4, durability 300, display 19, value 50) and lists it at tom_smithy (`shop_items` 371, 50 gold).
- `hb_world.item_effects.mana_cost` (non-negative, default 0, beside `cooldown_ms`) with CHECK `ck_item_effects_mana_cost_cast_on_attack` (non-zero only on kind 12); migration 0100 records the content hash after the new column (0028 precedent).

**Changed**
- `item_effects.kind` CHECK widened to `cast_on_attack` (12) and `trigger_type` to `on_attack` (5); the old ranges retired with `retire_check`.

### Server (login/world)

**Added**
- `effect_trigger::on_attack` (5) and `item_effect::cast_on_attack` (12): a melee hit with the swung weapon's effect casts its spell at the target when every cast gate passes (spell stat gate, silence, item-cast zone rule, the release's target gates via the shared `release_target_refusal`, mana); the hit then deals 0 physical damage, otherwise it is a normal melee hit with no bolt (HB-0630).
- The bolt is deferred to the swing's end minus its flight time (`spell_travel_ms`), clamped between the shared impact point and the swing floor; it is re-checked at fire time (wielder, same unbroken staff, gates, target alive and in reach, damage-allowed tiles, current safe/Ctrl modes) and paid only if it fires; one waiting bolt per wielder, flushed before the next swing (`flush_due_bolt`); anything that cancels a cast cancels a waiting bolt; once fired it is never recalled.
- Bolt mana is `item_effects.mana_cost` less worn mana save, through `mana_cost_after_worn_save` / `payable_mana` / `spend_cast_mana`, shared with released casts (unlimited mana honoured).
- A battle staff critical reaches `battle_staff_critical_reach_tiles` (5) when the bolt fires, otherwise `crit_attack_range`; no critical damage bonus either way; the charge is always spent.
- The free cast trains Magic and pays kill exp like a normal cast; worn magic gear applies (`on_attack_cast_applies_worn_gear`).
- Boot validation `item_effects_resolve` refuses a dangling effect slot, an `on_attack` / `cast_on_attack` mismatch, `cast_on_attack` outside a melee weapon slot, and an uncastable cast spell.
- Self-test `self_test_cast_on_attack` (54 checks).

**Changed**
- Player caster setup moved into `player_cast_caster`, the cast stat gate into `cast_stat_gate`, the no-damage-zone rule into `zone_refuses_cast_here`; normal casting behaviour unchanged.

**Fixed**
- A worn two-handed wand-family weapon (the battle staff) no longer blocks casting with "Hands not free" (`shared/game/caster_gear.h`); bows and other two-handers still do.

### Client

**Added**
- items.hba gains models `primitivebattlestaff` (display 375) and `staff_2` (display 376, art only), copied with frame tables and pivots from the reference `staff4_m/w` and `mabsorpwand/wabsorpwand`; atlas frames 392-393 and equip 221-224 with the user's equip pivots.

**Fixed**
- Item tooltips fill `{spell}` with the spell's localized name for any effect whose description contains it.

**Changed**
- Melee impact timing reads the shared `hb::shared::game::attack_impact_fraction`.

### Project

**Changed**
- Item Forge: docs 0132/0133 completed, 0134 removed (staff_2 is art only); effect editor and `forge_drift.py` carry `mana_cost`; icon sheet re-exported; Shop Forge wizard shop lists the staff.

Summary: New cast-on-attack weapon property and the Primitive Battle Staff and Short Bow across hb_world, the world server's combat and casting, shared caster gear, the client tooltip and items.hba, and the Item Forge. (2026-10-18)
