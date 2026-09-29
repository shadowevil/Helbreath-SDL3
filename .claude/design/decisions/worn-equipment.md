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

## rationale filed from server code (2026-09-28, server batch G2)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `build_worn` comment by the 2026-09-28
short-comments sweep._

`build_worn`'s `display_id` and `equip_position` are DEFINITIONAL fields - they no longer live on the
slimmed `inventory_item` - so they are resolved from the item definition here. Observers still need both
on the wire to draw the on-character overlay even though the owning client itself does not (it already
holds its own bag with the definitions resolved).

## the draw pipeline's own rules, filed from `player_renderer.cpp/h` and `entity_renderer.h` (2026-09-28 sweep)

- **`equip_layer_rank` is scaled x10** so a cape can slot at a half-step between two integer ranks (see the
  cape depth rule below) without renumbering every other slot.
- **A weapon's per-facing depth is a direct port of the original's `_cDrawingOrder`** (`{0,1,0,0,0,0,0,1,1}`
  indexed by direction 1-8; our facing 0-7 is that index minus one, giving `{1,0,0,0,0,0,1,1}`). The main-hand
  weapon draws BEHIND the body at facings N (0), W (6) and NW (7) - the far-hand side at those facings, where
  drawing it over the body would make the blade "show through" - and over the body everywhere else. The
  off-hand/shield keeps its own fixed over-body rank regardless of facing, matching the original's separate
  shield handling; only the main-hand weapon (one- or two-handed) takes the facing-dependent rank.
- **A cape's depth changes with facing**, mirroring the original client's `_cMantleDrawingOrder` table
  (indexed there by direction 1-8; our facing 0-7 equals that index minus one). Three phases: BEHIND the body
  (drawn in the under-body pass, the body then occludes it) at the facings that show the camera the character's
  front (SE/S/SW); OVER all other gear (frontmost) at the facings that show its back (N/NE/E, where the cape
  covers the back); and above the head but below the hands at the sideways facings (W/NW). Phase-0 (behind the
  body) capes are skipped in the ordinary over-body draw, since the under-body pass already drew them.
- **The hair sheet slot is action-major, style-minor**: hair sheets are laid out style-major, action-minor, so
  style S at action A lives at `S * entity_action_count + A`. The helper is named once and shared by both
  character-composite draws so they cannot disagree about the indexing.
- **The self-composite sheen is drawn immediately after each layer's own blit, not as a separate pass over the
  finished character, and the ordering is load-bearing.** Each of the three equipment draws
  (`draw_equipment`, `draw_equipment_under_body`, the base composite itself) has a self-composite counterpart
  that replaces it rather than following it: every layer and every worn piece is re-drawn ADDITIVELY in its own
  colours, scaled per channel by the status's modulate, immediately after that layer's ordinary blit, so the
  NEXT layer's opaque blit covers both the pixels and the sheen of the one below. Interleaved this way, the
  ordinary draw order does the occluding for free - underwear draws over the body and hair over both, so a
  layer's sheen is laid down before the layer above covers it, and only the topmost art at a pixel contributes.
  Running the additive pass as ONE loop over the finished entity instead would have added a behind-the-body
  cape's or weapon's own texels straight THROUGH the body that hides it (additive blending does not occlude) -
  a ghost of a blade across the character's chest, or pants ghosting through armour. What a behind-the-body
  piece keeps under this scheme is only the sliver the body does not cover, which is the correct answer rather
  than a compromise: that sliver is the only part of it actually on screen, and the body's own opaque blit
  wipes the rest of the sheen exactly as it should. Hair is included in the self-composite trio unlike the
  flat silhouette the same trio replaces (there never was a coverage bake for the hair layer), because this
  walks the real layer list rather than a bake. `alpha` (corpse fade x a status's own translucency) is applied
  to the opaque half exactly as the ordinary draw applies it, but does NOT scale the added pass - the body goes
  faint, the sheen does not. The base entity_renderer draws nothing for the two gear passes (creatures wear
  nothing separable, `entity-kinds-and-art.md`); the body pass alone is pure, so a renderer that could not
  re-draw its own art would silently drop every status tint.
- **The dash motion trail and the corpse fade both reuse the same layered composite**, so a slain player's
  corpse fades out exactly like a creature's and a dashing player leaves an afterimage in its own appearance
  colours at the captured pose - neither is a special-cased draw.
- **The upright footprint used for the shadow mask and the depth stamp deliberately answer different
  questions with the same call.** `worn` decides whether equipment counts, and the two callers want different
  answers, which is why it is a parameter with no default rather than a property of the entity. The SHADOW
  MASK passes nothing (body alone), matching the projected shadow being cast from the body sprite alone for
  1999 fidelity - a mask that did not match it would punch a hole the shadow never filled, and a mask a few
  pixels short at a shoulder is invisible anyway. The DEPTH STAMP passes the full worn list, because there
  those same few pixels are the whole point: the stamp tells a light "a sprite is in front of you here", and a
  shield or drawn weapon reaches well outside the body's outline - without it, a lamp would light straight
  through them. `blend` is named explicitly at every call site rather than defaulted, because a default
  argument on a virtual binds to the STATIC type: an override that disagreed with the base would silently do
  one thing through `entity_renderer&` and another through `player_renderer&`.
