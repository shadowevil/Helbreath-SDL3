# item system direction: worn equipment on the in-world character

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

- **Worn equipment renders on the in-world character (local + remote), streamed on the player visual** (2026-06-29):
  equipped gear now draws over the world avatar, not just the Character-window paper-doll. A new
  `entity_renderer::draw_equipment` (base no-op; `player_renderer` overrides, `creature_renderer` does not)
  composites each worn item's on-character model pak (`stage/client/sprites/items/<model>.pak`, the SAME
  per-action layout as the body: sprite = `action + sex*entity_action_count`, frame = the body's
  `animation_frame`) over body+underwear+hair at the body's foot anchor, in a slot layer order
  (`equip_layer_rank`: clothing/armour first, shield then weapon last) so a held weapon sits on top. The model
  is resolved from the item display catalog (`item_catalog::get(display_id)->model`); per-model paks are loaded
  once and cached in `player_renderer`. The art bakes the per-facing weapon side, so no per-direction code is
  needed. **Equipment is part of the PLAYER VISUAL on the wire, never a separate item protocol** (user
  decision): `entity_appeared` gained a `worn` list (`{u16 display_id, u8 equip_position}` x count, appended
  last) that the server fills from the appearing player's equipped `session.inventory` (via `build_worn` +
  `find_session`); the client caches it per `remote_entity` (`remote_entity.worn`). On an equip/unequip the
  server broadcasts ONE `entity_equipment_updated {object_id, worn[]}` (full replace) to observers who already
  know that player (the `broadcast_npc_stopped` observer-gate pattern), overriding the cache so a visible
  player re-skins live; the changer itself still drives its own paper-doll from `inventory_update`. Animations
  are NOT touched - they keep flowing through the existing `entity_*` stream; equipment rides only on appear +
  the change event, so movement packets stay lean. The local player's overlay reads `m_equipped_items`; both
  paths feed the same `draw_player_equipment(subject, span<panel_item>, x, y)`. `appearance` itself stays the 5
  cosmetic bytes (equipment is item instances, not packed into the appr vector). NPCs/creatures are
  `creature_renderer` single-pak sprites and get no overlay by design.
