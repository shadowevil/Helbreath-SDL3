# client cache system (v1 BUILT 2026-07-02, user-directed)

STATUS (2026-07-02, updated): v1 localization/archetype caches PLUS the items + creatures STRUCTURE caches
are BUILT and verified. The `items` cache (display + enum codes + effect + raw names, keyed by item_id) lets
`inventory_item` collapse to `{guid, item_id, quantity, location, pos}` and `ground_item_appeared` drop its
display_id + name string - the client resolves the definition via `content_cache::item_of`. The `creatures`
cache (template id -> display_id + internal_name) plus a new `entity_appeared.creature_id` fixes the creature
nameplate localization (disambiguating shared art like the three guard templates via the template id) - the
name string is empty for creatures now. Cache files on disk are OPAQUE GUID-named `.bin` blobs (light
tamper-resistance; byte-obfuscation was considered and dropped as over-kill since the server never trusts the
cache). Review fixes applied: login opens world.db WITHOUT migrating (world server owns those), archetype
presets sort before the 32-cap truncate, `write_file` flushes before reporting success, the drop-confirm
prompt localizes the item name, transport soft cap raised to 48KB. STILL DEFERRED: (a) the `maps` structure
cache / map_id wire change (map_name is needed to load the .map and isn't a heavy stream); (b) the
kind-conditional `entity_appeared` byte-slim (dropping the player-only look/name/worn fields for creatures -
the fixed-width name means creature_id alone did not shrink the frame); (c) the spawn/teleport atlases; (d)
per-resource cache delivery (bundling is fine well under the 48KB cap; per-resource is the fix when it grows).

Original v1 status below.

STATUS: v1 is BUILT and verified end-to-end. Shared FNV-1a hash (`shared/util/hash.h`); protocol messages
`cache_sync_request/response` + `cache_update` + the `localization_row`/`archetype_preset` blob codecs
(`shared/net/protocol.*`); server authority `cache_service` (`shared/net/cache_service.*`) owned by the login
server (archetype_presets + loc_archetype) and the world server (loc_item/effect/map/creature, + the periodic
recheck force-push); client `content_cache` + `content_localization` (`src/client/content_cache.*`)
persisting to `bin/client/cache/`, handshaking at login and world-enter, and resolving every render site
(item name/description/effect, map name on the HUD + character sheet + big map, creature nameplate where the
key resolves, archetype buttons). `login_response.archetypes` was retired - presets now ride the cache.
Verified: fresh fetch localizes names; UNCHANGED handshake resends nothing; a live world.db edit force-pushes
and re-localizes without a relogin. STILL DEFERRED (below): the atlases + the item/creature/map STRUCTURE
caches and their wire simplifications.

---

# client cache system (PLAN, 2026-07-02, user-directed)

The client stores server-authored STATIC content locally, hash-verified, so gameplay messages carry only
ids + per-instance state and the client looks up the rest from its cache (the WoW client-DB / DBC model).
Localization strings already live in the unified `localization` table (decisions.md rule 3); this plan is the
DELIVERY of that plus the definition tables. Server authoritative throughout; a missing/stale key falls back
to the raw internal name (already how the client renders today, so the cache is purely additive).

## hashing (the one shared piece)

A single **FNV-1a 64-bit** function in `shared/util` is the ONLY shared code. Serialization stays server-side:
- Server serializes each resource to CANONICAL bytes (rows sorted by id, fixed field order), computes
  `fnv1a(bytes)`, and caches `{bytes, hash}` in memory at load.
- Client writes those exact bytes to `bin/client/cache/<resource>` and, on each loading screen, **re-hashes
  the stored bytes** and sends that hash up.

Because the client hashes the server's exact bytes (never re-serializes), the two can't disagree on
serialization - a hash mismatch means only (a) the content changed server-side or (b) the client's file
corrupted, and both correctly trigger a resend. This also makes the re-hash an integrity check, not just a
staleness check.

## handshake (the only thing that always crosses)

```
cache_sync_request  { locale, resources: [ { resource_id: u16, client_hash: u64 } ] }
cache_sync_response { resources: [ { resource_id: u16, UNCHANGED | { server_hash: u64, rows... } } ] }
```

Server authoritative: the server's hash is truth. Equal -> `UNCHANGED` (nothing shipped); different (or the
client had none) -> ship the full resource + its new hash. Each resource is hashed INDEPENDENTLY, so editing
one item's name resends only `items` (+ `loc_item`), nothing else. In steady state every resource is
`UNCHANGED` and only the hashes move.

### the ledger (HB-0796, server side built 2026-10-30; contract: `plans/cache_ledger.md`)

```
cache_ledger_request 0x00CA  { locale: string }
cache_ledger         0x00CB  { locale: string (served), count: u8, count x { resource_id: u16, hash: u64 } }
```

A ledger precedes each `cache_sync_request`: every resource the server serves for the locale (structure entries plus
the locale's localized ones; the world adds `chat_commands` at the session's own hash) with the FNV-1a 64 hash of its
canonical bytes. The client checks its files against it and sends `cache_sync_request(locale, wanted, client_hash = 0)`
only for what it lacks. An unknown locale is served as `cache_default_locale` and the reply names it. The reader
refuses a count over `max_cache_resources`, an id outside `[cache_resource_first_id, id_end)`, a repeated id and a
truncation. Pushes are per locale: `cache_service::locale_updates` maps each served locale to its list (all moved
structure resources plus that locale's localized ones); a world session is sent the list for the locale its ledger
request was served under.

All ids and enum codes on the wire are **u16 (uniform, by decision)** so widths never need changing; value
fields keep their natural signed types (`effect_value1/2` i32; `max_stack` i16 for the -1 "unlimited"
sentinel). Strings ride as the existing length-prefixed wire strings.

## what we send - the resource catalog

Two families. STRUCTURE is locale-free (ids + internal names) and is fetched once, ever. STRINGS is the
`localization` table sliced per namespace + locale, and is the ONLY thing re-fetched when the locale changes.

### structure resources (locale-free)
| resource | row projection |
|---|---|
| `archetype_presets` | id, code, strength, vitality, dexterity, intelligence, magic, spirit, agility |
| `items` | id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, effect_id, effect_type, effect_value1, effect_value2, effect_name, max_stack |
| `item_effects` | id, effect_name |
| `creatures` | id, display_id, internal_name |
| `maps` | id, internal_name, damage_allowed |

Omitted on purpose (server authority / never client-side): `items.max_usage`, `items.is_equippable`,
`item_effects.cooldown_ms` enforcement, and everything gameplay on `creatures` (hp/mp/damage/defense/crit/
exp/gold and especially `sight_range`/`chase_distance` leash radii). Names ride as the raw INTERNAL name (the
`<entity>` key segment); all human text comes from the string resources below.

### string resources (per-locale; the key already encodes its namespace)
| resource | row projection |
|---|---|
| `loc_archetype` / `loc_item` / `loc_effect` / `loc_creature` / `loc_map` | key, text |

## phasing (what is needed, when)
- **Login -> character select:** `archetype_presets` + `loc_archetype` (tiny). Served by the LOGIN server.
- **World-enter:** `items`, `item_effects`, `creatures`, `maps` + `loc_item`/`loc_effect`/`loc_creature`/
  `loc_map`. Served by the WORLD server.
- **As built (2026-09-30, from `content_cache.h`'s `cache_resources`; the lists above are the original plan):**
  char-select now also carries `loc_map`, and world-enter is twelve resources (`items`, `creatures`, `npc_dialogue`,
  `spells`, `status_effects` and the seven `loc_*` slices `loc_item`, `loc_effect`, `loc_map`, `loc_creature`,
  `loc_dialogue`, `loc_spell`, `loc_status`). `loc_map` rides the LOGIN phase because the character-select cards
  resolve each character's map to its localized name, so the map-name strings must be delivered before world-enter; it
  stays in `world_enter` too so a direct-to-world debug path still gets it (an UNCHANGED handshake when already cached at
  login). One list per phase serves both send sites and the startup disk-load, so the three cannot disagree about which
  resources belong to which phase.

## wire simplifications this unlocks (once a resource caches)
- `inventory_item` collapses to `{guid, item_id, quantity, location, pos_x/y/z}` - drops the enum-code block,
  the `has_description` bit, and BOTH string fields (`name`, `effect_name`) from every row of every snapshot.
  `ground_item_appeared` drops `item_display_id` + the name string.
- `world_enter_response` / `world_warp` replace the 32-byte `map_name` string + `damage_allowed` with a
  single `map_id`.
- `login_response.archetypes` (+ `write/read_archetype_list`) is deleted - the presets now ride the unified
  cache handshake at login instead of a bespoke login-response field. (The login server KEEPS `world.db`
  open: char-select is pre-world, so the login server is the only one that can serve the `archetype_presets`
  + `loc_archetype` resources; that read-only static read stays.)
- `entity_appeared` for a creature carries the creature TEMPLATE id (not just `display_id`), so the client
  resolves art + name from the cached `creatures` projection and the `name` string leaves the creature path.
  (Blocking decision when creatures land - see decisions.md; players keep `entity_appeared.name`.)

## v1 scope
The definition + localization caches above. Build order: **archetype_presets first** (self-contained; swaps
the bespoke `login_response.archetypes` field for the unified hash-validated cache path, proving the whole
mechanism end-to-end: cache file -> FNV-1a handshake -> disk persistence -> raw fallback), then **items +
item_effects** (biggest wire win, shared localization dep), then **maps** (needs the `map_id` wire change),
then **creatures** (blocked on the template-id wire decision).

## DEFERRED - notes of intent (user-agreed 2026-07-02)
Two ATLAS resources are deliberate map FEATURES (the original game showed spawn-pit icons + teleport
destinations), so they are legitimate reveals - but they land LATER, with the minimap/bigmap icon UI, not in
v1. They are thin projections; the exploit-sensitive mechanics stay server-only.
- `spawn_atlas`: `{ map_id, x, y, range_w, range_h, creature_ids[] }` - the spawn-pit icons ("what/where
  spawns here + the roam rectangle"). The MULTI-spawn pool is exactly the `creature_ids[]` list (what CAN
  appear), which is why multi-spawn defers with the atlas. Server-only: `spawn_limit`, `respawn_delay_ms`,
  the per-member WEIGHTS, and the aggro/leash radii.
- `teleport_atlas`: `{ map_id, src_x, src_y, dest_map_id }` - "where is the portal + which map it goes to,"
  for new-player navigation. Server-only: the exact `dest_x/dest_y` landing tile and any gating.
Both are static, so they CACHE (not stream) - a local cache frees the server from streaming them per-interest.

## client `content_cache`: what the code comments carried (filed 2026-09-30, wave 3 batch w3c3)

- **A miss means NOT DELIVERED YET, never "absent", and the caller draws nothing rather than guessing.** The same rule for
  `item_of` (a placeholder), `spell_of` and `status_effect_of` (nothing drawn): the gameplay messages carry only the id,
  the cache is the only thing that can turn it into something drawable or readable, and a guessed row would be read as
  fact. The one thing that looks past this is the by-name existence check and the count behind the status-key audit
  (`status-display.md`), which run the lookup the other way round on purpose.
- **Offerings and choices are re-sorted by their authored `sort_order`** when the NPC-dialogue views rebuild: the blob rows
  arrive sorted by id, and the render order must be the authoring order, not the id order. The server rolls the greeting and
  sends its id, so the client only ever looks a greeting up by id (`decisions/npc-dialogue.md`).
- **The disk write flushes before it reports success**, so a disk-full or quota failure is observed at the write (the
  stream's `good()`) rather than masked in the destructor after the function has already returned true. Cache files are
  OPAQUE GUID-shaped names derived deterministically from the resource id, so the folder never advertises which file holds
  what; the hash handshake already auto-corrects any edited file, so this only makes the file non-obvious to find.
