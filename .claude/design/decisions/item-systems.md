# item systems roadmap, localization split, and the effects plan

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

Parked design for the next three item-system slices, agreed 2026-06-30. The ground-item slice is
being built now and folds its own summary into `decisions.md` when it lands; the localization audit
and the effects system are PLANs captured here so they are not lost.

## order of operations (user-directed)

1. **Ground item system** (in progress) - drop, pickup, per-tile stacking, despawn, owner window,
   plus the presentation layer (owner-window fade, Alt name labels, Hold/Toggle preference).
2. **Localization audit** - find and remove server-origin prettified text stored/sent to the client;
   switch to internal names for all server-origin localization until the cache system arrives.
3. **Effects system** - the item use-effect feature (heal effect + Small Health Potion as the first
   content).

## localization split (refines the "all strings in lang.json" hard rule)

The split is by ORIGIN, not by "is it user-facing":

- **Client-only UI text** -> `stage/client/data/lang.json`. Button labels, settings chrome, menu
  text, AND enum-code labels (item.type.*, item.subtype.*, item.material.*, item.equip.*, effect
  trigger names) - these are prettifications of SHARED codes the client already understands.
- **Server-authored content** -> the future client cache system (pulled from the server, stored
  locally, refreshed when stale). Item names + descriptions, effect description templates, map
  display names, NPC names. NEVER lang.json, NEVER pre-resolved on the wire.

The wire therefore carries only internal identifiers + raw values; the pretty localized form is a
cache deliverable. Until the cache exists, the client shows the internal name RAW (no display
transform - a deliberate choice, 2026-07-01, so un-localized content stays visibly obvious as
snake_case instead of being cosmetically hidden) and injects values locally for templated text it
cannot yet localize.

UPDATE (2026-07-02, migrations 0029 + 0030): the per-system authoring tables `item_localization` +
`effect_localization` were CONSOLIDATED into one world.db `localization` table - a FLAT `(key, locale, text)`
store keyed by a dotted `<identifier>.<entity>.<field>` (`item.dagger.name`, `effect.heal.description`,
`archetype.warrior.name`, `map.aresden.name`); no field column/enum. Grammar + key builder live in
`shared/game/localization.h`. Map display names also moved OFF lang.json into this table (0030). Old per-
system tables dropped; `item_service` routes rows by entity name. This is the single authoring home + future
cache source. The cache DELIVERY (server -> client bulk cache, load + refresh, raw-name fallback) is
planned in `.claude/design/plans/partial/cache-system.md` (per-resource FNV-1a hash handshake; definition + localization
caches in v1, spawn/teleport atlases deferred). Details in `hard-rules.md` rule 3.

### localization audit (phase 2 task list)

- `inventory_item.name` / `inventory_item.description` on the wire are server-resolved
  `item_localization` strings today - the prime offender. Switch the wire to the internal `item_name`;
  drop the resolved strings. (The effects/ground work already assumes this.)
- `map.<name>` display names live in lang.json per the current ledger, but are authored in the
  world.db map registry = server content -> cache candidate.
- Confirm the enum-label keys (item.type.* etc.) correctly STAY in lang.json (client prettification
  of shared codes).
- When the audit lands, update the `CLAUDE.md` / `hard-rules.md` summary of the lang.json rule to the
  origin-based wording above.

## effects system (phase 3 - LANDED 2026-06-30)

Built as planned below. Resolved: max_stack 50 confirmed; one-effect-per-item is the shape (junction
table stays a future migration); cooldown lives on the effect (item_effects.cooldown_ms), gated per
effect_id on the session. Wire carries internal names + raw effect values only; the client shows a
minimal built-in effect line ("Restores {v1} to {v2} HP") until the cache delivers effect_localization.
Interim DESCRIPTION handling: the description text stays OFF the wire (cache deliverable), but the wire
carries a `has_description` existence bit so the client shows a placeholder line "description:
<internal_name>" for items that have one (instead of a blank), replaced by the real text when the cache
lands. Stacked items render their quantity as a small count badge on the bag icon and a "Quantity: N" tooltip line.
Bag cap: a stack counts toward the pickup cap (worldserver.json ground_items.inventory_item_max, default 50)
by its FULL quantity, not one-per-row; the new item_type::currency (gold) is EXEMPT and never counts. The
row-count helper (bag_item_count) still drives the pickup panel-slot fan-out; the cap uses bag_item_load
(sum of non-currency bag quantities), and a pickup is refused if it would push the load past the cap.
Still PARKED (not part of this slice): the quantity-split dialog - dropping a stack currently drops the
WHOLE stack (drop_item_request carries only the guid); splitting N-of-a-stack on drop is the next step
and lands with that dialog. Original plan retained below for reference.

## effects system PLAN (phase 3)

Storage (world.db):

- `item_effects` (effect catalog): `id` PK (stable code mirrored by a shared enum, never renumbered),
  `effect_name` (internal), `cooldown_ms`. The COOLDOWN lives on the effect (the effect has a
  cooldown, not the item), so the same effect on a potion and on a ring shares it.
- `effect_localization` (tall, mirrors item_localization): `effect_id` -> item_effects CASCADE,
  `field`, `locale`, `text`. Template carries `{v1}/{v2}` value-injection keys. Authoring home and
  future cache source; NOT resolved server-side onto the wire.
- `items` gains: `effect_id` (-> item_effects, 0 = none), `effect_value1`, `effect_value2`,
  `effect_type` (the TRIGGER - stays on the item, since the same effect fires differently per item),
  `max_usage` (uses per unit before the unit is destroyed).
- `player_items` (and dropped ground items) gain `usage_count` (per-instance, uses consumed on the
  active unit; at `max_usage` one unit is destroyed -> stack quantity -= 1, or the row is deleted).
  Added to player_items AND ground_items in the same effects migration.

Shared (`shared/game`, so client and server share enums AND the heal/cooldown logic):

- `item_type += consumable`, `item_sub_type += potion`, `material_type += glass`.
- `effect_trigger { none = 0, on_use = 1 }` - only what is needed now; append as needed.
- `item_effect { none = 0, heal = 1 }` - the dispatch code, mirrors item_effects.id.

Wire/snapshot: internal names + raw values only (no server-side localized strings). The client injects
`{v1}/{v2}` from the wire values; the template comes from the cache later (until then the effect
tooltip line shows minimally).

Trigger: double-click a consumable = use (context-aware, mirrors double-click-to-equip).

First content:

- Heal effect: `item_effects (1, 'heal', cooldown_ms = 1000)`;
  `effect_localization (effect 1, field 0, 'enUS', "Heals the user for {v1}-{v2} health.")`. On use,
  the server rolls `[value1, value2]` inclusive and adds to HP (clamped to max); HP streams via the
  existing vitals path. Consumes one usage (max_usage 1 -> one drink destroys one unit).
- Small Health Potion: `small_health_potion`, display_id 33, equip 0, material glass, type consumable,
  sub_type potion, is_equippable 0, max_stack 50, max_usage 1, effect_id heal, value1 5, value2 35,
  effect_type on_use.

Open when this resumes: confirm max_stack 50; one-effect-per-item is the chosen shape (junction table
is a clean later migration if gear ever needs stacked effects); quantity dialog (numeric field + -/+
steppers modeled on character creation) lands with the first stackable drop.
