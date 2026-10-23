## /forgetspell all

### SQL

**Added**

- hb_world data migration 0140 (`0140_forget_spell_all_text.sql`) adds `chatcmd.forget_spell.ok_all` and `.fail.none` and rewords `.param.spell.desc` to name `all` (content hash PENDING).

### Server (login/world)

**Added**

- `/forgetspell all [player]` clears the learned book through `gm_forget_all_spells` in one save unit (`forget_spells`, shared with the single forget). Gear-granted spells stay castable, an armed cast of a no-longer-known spell ends first, and an empty book answers `fail.none`; the bot grant and target guard are unchanged.

**Changed**

- `spell_forgotten` (0x0235) is a bundle: u16 count, then count x u16 spell_id (`spell_ids`). A single forget sends count 1; deserialize refuses count 0, short and trailing bytes. Self-tests cover the round trip, `all` with a gear-granted spell, and the empty book.

### Client

**Changed**

- `spell_forgotten` applies its whole list of ids, with one spell-slot save and one spellbook refresh per message instead of per spell.
