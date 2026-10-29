# item systems roadmap, localization split, and the effects plan

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_Assessed 2026-09-28 at ~17 KB (grew from ~8 KB filing server batch G2). KEPT WHOLE for now: every section
is short enough on its own (a few KB) that a sidecar split would trade one file for four half-KB stubs, and
the sections already read as a single narrative - the roadmap that opens the file states the order the
later BUILT sections (effects, ground items) landed in. Reassess if the ground-item or effects section
individually grows past what the rest of the file carries combined._

Parked design for the next three item-system slices, agreed 2026-06-30. The ground-item slice is
being built now and folds its own summary into `decisions.md` when it lands; the localization audit
and the effects system are PLANs captured here so they are not lost.

## order of operations (user-directed)

1. **Ground item system** (BUILT - see "ground item system" section below; this line said "in progress"
   until the 2026-09-28 server-code sweep showed the full drop/pickup/despawn/owner-window pipeline
   already landed and documented nowhere. Reported here as a stale status line rather than silently
   corrected) - drop, pickup, per-tile stacking, despawn, owner window,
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
Bag cap (as built here; SUPERSEDED 2026-10-01 by HB-0282, plans/completed/inventory_limit.md): a stack counted toward
ground_items.inventory_item_max (default 50) by its FULL quantity (`bag_item_load`, since removed). Today the
limit counts SLOTS (`bag_slots_used` / `bag_intake_of`): a stack is one slot up to the item's max_stack, worn
pieces count, currency (gold) takes none, and a pickup takes what fits and leaves the rest on the ground.
The row-count helper (bag_item_count) still drives the pickup panel-slot fan-out.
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
  **The backend counts from 0, players count from 1** (user, 2026-10-05: "end-users will never count 0 as a
  usage. it will always be index of 1" / "We can keep it index of 0 on the backend"). `usage_count` stays 0-based
  in the server and database (0 = the active unit is fresh); anything a player sees counts uses from 1, so a
  3-use unit reads 1/3, 2/3, 3/3 as it is used, and 0 never appears on screen.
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

## effects system - rationale filed from server code (2026-09-28, server batch G2)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `handle_use_item`/`apply_item_effect`/
`consume_item_usage`/`bag_item_load`/`next_bag_slot` comments by the 2026-09-28 short-comments sweep._

- **The cooldown is per-EFFECT, not per-item, and its clock is a millisecond wall clock kept only in
  memory** - the one millisecond wall clock left in the server, distinct from the monotonic loop `now`
  every handler otherwise runs on (hence the two separate names in the code). Every item running the same
  effect shares its cooldown, so a potion and a ring authoring the same `effect_id` cannot be chained to
  bypass it.
- **Healing shares the damage function on purpose.** `apply_item_effect` rolls `[value1, value2]`
  inclusive and hands it to the SAME health path damage uses, as a positive delta - it clamps to the pool
  and streams the new HP so the bar updates. A roll at full HP heals 0 but still spends the potion
  (authentic to 1999). Growing a second, heal-only entry point would be the second HP path the shared
  damage funnel exists to prevent (see the combat-resolution rationale).
- **`max_usage` is how many activations one unit survives**, tracked per-instance as `usage_count` on
  `player_items` (server-only, never on the wire): each activation is counted, and reaching `max_usage`
  destroys one unit - a stack loses one and the next unit starts fresh, the last unit's row is deleted.
  `max_usage <= 0` means "spend the whole unit every use" (a single-use item that never tracks partial
  charges). NOTE: `usage_count` is not yet carried through drop/pickup (`ground_items` defaults it to 0),
  so a partly-used multi-charge unit dropped on the ground resets to full charges - harmless today because
  every shipped consumable is `max_usage` 1.
- **The bag limit counts SLOTS** (HB-0282, 2026-10-01; it counted quantity through `bag_item_load` before):
  a stack is one slot up to its `max_stack`, a worn piece is a slot, and a mint splits at `max_stack`
  (`bag_slots_used`, `bag_intake_of`, `grant_item`). Currency (gold) stacks freely and takes no slot.
- **The pickup fan spreads successive acquisitions across a small grid** centred on the panel
  (`pickup_fan_columns` wide) instead of stacking them on one pixel, walking once per visible icon (a
  stack is one row) and always landing ON TOP of everything already in the bag.

## ground item system - BUILT (rationale filed from server code, 2026-09-28, server batch G2)

_Moved verbatim (condensed) from `world_runtime.cpp`'s ground-item and drop/pickup handlers by the
2026-09-28 short-comments sweep. This is the "Ground item system" line item above, landed in full._

- **`spawn_ground_item` is the ONE way an item reaches the ground.** Originally inlined in `handle_drop`,
  it is now shared because a spell that places an item on a tile (the 1999 Create Food) is a second
  caller, and two hand-rolled copies would be two places to get the z-stack, the per-tile cap, the despawn
  clock and observer streaming subtly different. Everything ABOVE the placement decision - which owned
  stack to split, whether a worn piece left the equipped set, whose bag snapshot to resend - stays with
  the caller, because none of it is true of a conjured item. Returns the placed `ground_instance_id`, or 0
  when the tile's stack is already at its cap (the caller decides how to say so). Deadlines (despawn +
  owner window) are computed from one wall-clock reading and CEIL to whole seconds, so neither window is
  ever shorter than `worldserver.json` asks for. `display_id` and the internal name are DEFINITIONAL (not
  carried on the slimmed `inventory_item`) and are resolved from the item definition inside this function
  rather than by every caller.
- **The wire speaks object ids and milliseconds, so a stored CHARACTER owner is translated at the wire
  boundary**: `ground_item_appeared` sends the owning character's live object id, or 0 while they are
  offline - the accepted at-most-one-window mismatch the protocol comment describes. The despawn deadline
  is sent whether or not the owner is online, since it is the same instant either way.
- **An unknown item_id is a backstop, not the primary defence.** `load_ground_items` removes a row whose
  definition cannot be resolved, but the boot reference sweep (`reference-sweep.md`) has already deleted
  such rows before the server ever reaches this load - so this backstop only fires for a definition that
  failed `item_service`'s own load rather than a genuinely missing row.
- **Drop: place first, then take the item out of the bag.** The order matters - a tile already at its
  per-tile cap refuses the placement, and the item must still be in the player's hands when that happens,
  or taking it away first and then failing would destroy it. Wear travels with the dropped instance (a
  broken item cannot be laundered back to full through the ground; a partial drop's remainder keeps the
  same wear, since stacked items never wear). The owner is the dropper's CHARACTER, sent to clients as
  their live object id, which the client fades for non-owners.
- **Pickup: `blocks_pickup` now answers instead of staying silent.** A status that blocks picking up
  (`status_effects.blocks_pickup`) used to be handled by staying silent - the frozen `notice_code` set had
  no "a status is stopping you" value, and `item_gone` would have claimed the item vanished, which was
  untrue. `notice_code::status_forbids` closed that gap; nothing seeded today sets `blocks_pickup`, so this
  is a rule that answers correctly the first time it can fire rather than one that had to be caught failing
  in play.
- **Hand pickup and Possession (#26) share `take_top_ground_item` on purpose** - the user: "as if they
  were standing on the tile and using pickup". Possession is a REMOTE pickup, and keeping it on the same
  code means the two can never disagree about bag caps, stack merging, the currency exemption, durability
  restoration or the vanish broadcast. What is left in the hand-pickup handler is only what is true of a
  HAND pickup and nothing else: it happens on the player's own tile, and `blocks_pickup` gates it there.
- **The owner window is keyed by CHARACTER id, and Possession respects it too.** Before
  `owner_protect_until`, only the owning character may take an item - compared by character id so a
  relogged owner keeps their claim, which an object-id comparison could not honour. Possession is deliberately
  NOT exempted (`enforce_owner_window` is true at both call sites, and the parameter exists so that choice
  is visible rather than assumed): "it's like a thief spell" is about reaching past distance and past
  whoever is standing on the loot, not about defeating the few seconds a kill's own drops belong to the
  killer.
- **The bag cap is all-or-nothing on pickup** (no partial pickup yet): a pickup that would push the
  carried total past the cap is refused outright. Currency is exempt, exactly as at the cap check on drop.
- **Stacks merge into existing bag stacks before minting a new instance** (stackable items only;
  `max_stack` 1 never merges, -1 = unlimited): re-picking-up what you dropped, or a partial pickup,
  coalesces back into an existing stack instead of littering the bag with a duplicate. The distribution is
  computed BEFORE any write, so a mint failure leaves both the bag and the ground item untouched for a
  retry. An "unlimited" stack (gold) still merges against a sane ceiling, since quantity rides the wire as
  a `u32` and this keeps the arithmetic well clear of overflow even at billions of gold.
- **The mint (the failure-prone step) happens first**, and lands in the middle of the bag via the same
  `next_bag_slot` fan every shop purchase and conjured grant uses.

## shop purchases are not one transaction (server batch G3, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s shop-buy comments._

Shop purchases are NOT one transaction, unchanged since the plan/write/apply split - the item shop writes
every stack it can and keeps the session in step with what it wrote. An all-or-nothing learn (`grant_spell`)
uses the same three helpers inside a transaction.

## rationale filed from server code (2026-09-28, server batch G2) - localization

_Moved verbatim (condensed) from `world_runtime.cpp`'s `send_scan_result` comment by the 2026-09-28
short-comments sweep; illustrates the origin-based localization split above with a concrete case._

Scan's result (spells.md 4.60) is one small message to the caster alone, and NEITHER existing generic
channel can carry it: `action_notice` is a bare `u16` code with no payload, and `chat_message` carries
free text - exactly what the origin-based localization rule above forbids the server to compose (the
1999 server built `" Player: %s HP:%d MP:%d."` server-side; doing the same here would be a pre-resolved
localized string on the wire). So the raw VALUES ride the wire and the client composes them into a
`lang.json` template; the target's name rides raw for the same reason send_scan_result's neighbours do -
it is server-authored content, resolved through the client's content cache or shown raw.

- **`clamp_ground_windows` pulls a resumed item's deadlines back to no later than "now plus the configured window" (server batch G4, 2026-09-28).** A config that shrank a window, or a system clock that moved backwards while the server was down, cannot leave an item unpickable or undespawnable for longer than one fresh drop would be; deadlines already inside the window are left exactly as stored. `ground_item_windows` (dropped_at floors, both deadlines ceil, `owned` false yields no protect deadline) and the clamp are pure and static so `self_test_ground_item_windows` drives them (`world-runtime-self-tests.md`).

## repair cost (filed 2026-09-30, HB-0168 wave 3)

The gold to fully restore an item is `ceil(missing / max * sell_price * repair_rate)` (`shared/game/shop.h`), and 0
when the item is indestructible, already whole or worthless. A `sell_price <= 0` repairs for nothing, which the server
REFUSES, so a valueless item simply cannot be repaired instead of being repaired for free. Fully broken therefore
costs about half the sell value at the default rate.
