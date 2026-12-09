# the effects/spells schema: base sheets + spell choreography (section 6)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

> **Rewritten 2026-09-04.** This section previously described a three-layer design - `fx.<name>`
> recipes made of `phases`, six named motion primitives (`at_caster` / `at_target` / `travel` /
> `overhead` / `on_ground` / `follow`), a `kind` field per base effect, and per-spell `override`
> blocks. **None of it was ever built.** A grep across `effect_player.cpp` and `spell_player.cpp`
> returns zero matches for `fx.`, `phases`, `motion`, `kind` or `override`. What shipped instead is
> the TWO-layer system below, which is more capable in some ways (procedural beams, layer selection
> modes, per-layer physics) and less in others (nothing can follow a moving entity).
>
> This mattered because `CLAUDE.md` names this file as the only spec for the schema, so every agent
> was being sent to read a design nobody implemented. If you built something against the old text,
> that is why it did not fit.

## 6. The schema, as BUILT - two layers

**Layer 1 - `data/effects.json`**, read by `effect_player` (`src/client/effect_player.h`, parsed in
`effect_player::load`). One record per effect: a baked sheet in `effects.hba` and how it plays.

| key | what it does |
| --- | --- |
| `sheet` | the `effects.hba` entry |
| `frame_start` / `frames` | which slice of a SHARED sheet this effect is - several effects, one sheet, no re-bake |
| `frame_ms` | per-frame delay, authored to match the original's `m_dwFrameTime`. **A single number** - the loader does not accept a per-frame array, whatever the old text claimed |
| `frames_per_direction` | greater than 0 marks a directional sheet (8 facings x N frames) |
| `blend` | `add` (the default) / `blend` (alpha) / `none`. **Spelled `blend`, not `alpha`, in this file**: `effect_player::load` reads any other value - `"alpha"` included - as additive. (A spells.json layer's `blend` accepts `alpha` or `blend`, `add` or `additive`, and `none`; an unknown value there falls back to the effect's own.) |
| `tint` | sprite colour multiply - a green poison recolour of a shared sheet, no re-bake |
| `shadow` | draw a sun-directional drop shadow of the sprite |
| `one_per_tile` | a second cast on the same tile refreshes rather than stacks |
| `stages` | named frame spans (`ignite` / `burn` / `die`), each optionally `repeat` |
| `light` | the emitter: `threshold`, `gain`, `tint`, `height`, `produces_shadows` |

**Bindings (HB-0545)** - a top-level `"bindings"` object beside `"effects"`: `{ "<role>": "<effect id>" }`. A role is a
name code asks for (`effect_player::binding`) when one fixed effect plays for a game event, so the choice is data. Roles:
`spell_charge` (the rune circle under a caster for the whole wind-up, shipped `energy_ball_8`) and `hero_item_flameburst`
(the Hero set's flourish on each attack and cast). A binding naming a missing effect, or a non-string value, warns at load
and is ignored; a role code asks for with no binding logs once and draws nothing.

**Layer 2 - `data/spells.json`**, read by `spell_player` (`src/client/spell_player.h`, parsed in
`spell_player::parse_manifest`, which `spell_player::load` calls). One record per spell, composing layer-1
effects into choreography. It is CLIENT-only: the server never reads `spells.json` - its spells are the
`spells` / `spell_outcomes` tables (`src/server/spell_service.cpp`), and `display_id` is the one key the two share.

Spell level:

- `speed_tiles` - the speed of something CROSSING THE GROUND, and nothing else. It is read three
  different ways depending on what the spell actually puts in the air, and only the first two do
  anything (`spell_player::spawn_shot`):
  - **travels** (a projectile layer anchored to the caster) - the flight, and the impact's wait. A
    server-resolved beat ignores the number entirely and fits the flight to the server's arrival
    (4.44), so this is the authority only for a local, display-only cast.
  - **falls** (a projectile layer with `spawn_point: target` + `fall_ms`) - a FLOOR under the
    authored fall: the impact waits for `max(flight, fall_ms)`. All four falling spells author
    `500.0` so the flight collapses under the 0.05 s `min_flight_seconds` floor and the wait is the
    fall alone at every cast distance. **That 500.0 is load-bearing, not a leftover** - a real speed
    lets a long cast outlast its own drop (at 60 tiles/sec, past ~17 tiles) and the shard then
    lingers on the ground with its shatter firing late.
  - **neither** (no `projectile` group at all) - INERT. The impact waits exactly 0 and lands on its
    beat whatever this says (4.51). The `500.0` on those 51 entries is a RETIRED idiom from when the
    wait was billed from the cast distance regardless of whether anything was in the air; the fix is
    in the client, so an unconverted entry still reading `60.0` is no longer paying anything.
- `count` - volley size.
- `jitter_ms` - an even step, or a random `{min,max}` window.
- `cast_ms` - the post-cast movement lock.
- `spread` - how each shot re-aims: an explicit `tiles` pattern in world or facing space, a `radius`
  disk, a `width` x `height` rectangle, or `path_width` along the caster-to-target line.
- `end_burst` - a cluster fired once at the aim tile when the cast finishes, parsed as a small spell
  of its own: `count`, `jitter_ms` and a `spread`. `path_width` inside it is rejected with a warning,
  because a burst is a cluster at a point and has no path to lie along. No shipped spell authors one
  since HB-0883 (2026-11-05); the code stays.
- `splash` (HB-0883, 2026-11-05) - per SERVER BEAT, `count` (1-8) shots on each of `tiles` (1-8, default 8:
  distinct neighbours of the beat's tile, re-picked at random per beat) of the 8 tiles around the
  beat's tile, each at a random point inside that tile, landing `jitter_ms` after the beat's own shot lands
  (both jitter forms; item k = neighbour * count + shot, so prefer `{min,max}`). Its own `projectile` and
  `impact` groups (same forms as the spell's; optional `speed_tiles`, default the spell's), stored beside the
  spell def. Silent. Only `cast_beat` fires it; a local cast and a one-beat resolve do not. A look: no
  footprint, and the server's splash damage names no tile. Only Blizzard authors one.
- **A falling shot on a server beat lands ON the beat** (HB-0883): it launches at max(0, beat - fall), so a
  beat closer than one fall lands one fall after the resolve. Blizzard's server lead (`spells.impact_lead_ms`
  280) keeps every beat at least one fall out.

**`count` and the `spread` FOOTPRINT are local-only on a server-driven cast** (measured 2026-09-06,
`spell_player.cpp`). There are two entry points and they do not agree:

| | `spell_player::cast` | `spell_player::cast_beat` |
|---|---|---|
| used by | a local/dev-page cast | every cast the server resolves |
| footprint | INVENTED here - `count` shots over `spread.tiles` / `path_width_tiles` | the server's beat schedule, one shot per beat |
| `count` | honoured | ignored |
| `spread.path_width` / `.tiles` | honoured | ignored |
| `spread` at all | full re-aim | survives only as a +/-0.5 tile scatter inside the tile the server named |
| layer `position.along_path` / `.tiles` | honoured | **ignored** (2026-09-08) |
| layer `position.count` ON such a layer | honoured | **ignored** - it is the pattern's length |
| layer `position.count` with no tile pattern | honoured | honoured - it is a cluster size |

**The layer emitter's TILE-SPACE placement is local-only too** (corrected 2026-09-08; this table
previously said only the spell level was suppressed, and the paragraph below still claimed every
per-layer key transferred). A wire beat names ONE TILE the server has already chosen, so a layer that
places instances on tiles of its OWN applies the footprint twice. Earth Shock Wave measured it: its two
impact layers each step ten instances along the whole caster-to-target line, so a ten-beat corridor drew
ten overlapping corridors - 200 sprites for a schedule of 20, fused into a solid smear, while a
local-only cast of the same spell looked right because it has no beats to multiply. `spell_player`'s
`cast_beat` now suppresses `along_path` and `tiles`, exactly as `place_field_cell` already did for a
streamed field cell (section 10).

Everything else - the per-layer art, `offsets`, `scatter`, a cluster `count`, emitter `jitter_ms`,
layering, timing, `end_burst` - goes through the same `spawn_shot` on both paths and therefore
transfers. The dividing line is what the key MEASURES IN: `tiles` and `along_path` are tile-space and
are the server's to decide; pixel `offsets` and a `scatter` given as a fraction of the effect's own
sprite radius position art WITHIN the named tile and stay the art's.

**`cast_volley_beat` is not affected and must not be**: a resolve carrying exactly ONE beat means "the
art is the whole picture", so it composes the authored volley in full, tile patterns included. Bloody
Shock Wave is the live case - `along_path` over 7 steps, resolved as a single beat at the aim.

**So the shape of a real spell's footprint is the SERVER'S, from `spell_outcomes`; the authored entry
owns what a shot looks like where it lands.** Tuning a corridor's width by editing `path_width` looks
right on a dev-page cast and changes nothing in the game - it has already cost one tuning pass. Judge
any footprint change from a cast made through the spell book against a running server.

Two layer GROUPS, `projectile` and `impact`. Each is a single object, a bare array, or
`{ "mode": ..., "layers": [...] }` with mode `all` / `single` / `order` / `random` / `random_cast`.

Per layer: `effect`, `frame_start` / `frames`, `frame_ms`, `blend`, `tint`, a `light` override,
`repeat`, `spawn_height`, `fall_ms` (constant-acceleration drop on its own clock), `spawn_point`
(`caster` or `target` - the ice-falls-from-the-sky case), a `stages` selection with `duration_ms` on
the repeating one, and a `position` emitter: `offsets`, `count`, `tiles` (+ `space: facing`),
`along_path` + `start_tiles`, `scatter` (elliptical, as a fraction of the effect's own sprite radius),
and its own `jitter_ms`.

Where those keys apply, as the loader reads them (`spell_player::parse_manifest`, checked 2026-10-06):

- `frame_start` / `frames` default to 0 and 1 - they are NOT inherited from the effect, so a layer
  that omits them plays frame 0 only (a stage selection that resolves nothing falls back to the
  effect's whole window). `frame_ms` defaults to the effect's own.
- `repeat` is read on PROJECTILE layers only (true/false or 1/0, default true); an impact layer
  ignores it.
- `stages` is IMPACT-only; on a projectile or beam layer it is warned and ignored.
- `spawn_point`: only `"target"` changes anything, and only on a projectile layer; on an impact layer
  it is warned and ignored.
- `scatter` is an object `{ "enabled": true, "min": ..., "max": ... }` - **`enabled` defaults to
  false**, so a `scatter` without it does nothing.
- the `light` override also accepts `false` / `null` (off) or a bare number (on, with that threshold).
- legacy keys still read: a layer's `spawn_offset: [x, y]` (one offset), and `projectile.speed_tiles` /
  `projectile.count` as fallbacks for the spell-level keys. A `spread` or `end_burst` block is on unless
  it says `"enabled": false`.

Any layer may carry a full procedural lightning `beam`: endpoints `from` / `to`, each
`{ "anchor": "caster" | "target", "offset": [x, y] }` (anchor default `target`), `splits` / `wander` /
`roughness` / `forks`, `core_width` / `glow_width`, three colours (`core`, `glow`, `hot`, with `hot_mix`
and `hot_width_gain`), `path_light` (effect-light.md), and a four-phase strike: the LEADER is
`flicker_ms` x `flashes` (drawn at `leader_alpha`; there is no `leader_ms` key), then `surge_ms`,
`hold_ms` and `fade_ms`.

So: **layer 1 is the art and how one piece plays; layer 2 is the choreography.** There is no
intermediate `fx.*` recipe layer and no override mechanism - a spell composes effects directly.

### What this actually achieves

66 spells compose ~150 baked sheets with **zero per-spell C++**:

- **Blizzard** - 24 shots on a 3-tile-wide path spread, each a randomly chosen ice shard spawning
  220 px above its own landing point and falling for 269 ms, with a three-layer impact.
- **Earth Shock Wave** - two layers of ten instances stepped along the cast line from one tile out.
  That is the LOCAL cast; on a server-resolved one the beat schedule steps the line instead and each
  beat draws one instance per layer (see the table above).
- **Fire Wall** - one staged effect on five facing-space tiles, holding its `burn` stage for 30 s.

None of that is code.

### What still needs CODE (verified by grep - zero matches)

1. **Attaching an effect to a moving entity.** No `follow`, no aura motion. Every instance spawns at
   a fixed world point and stays there; `spell_player::cast()` takes pixels, not entities. A buff that
   should ride a walking player cannot be expressed at all.
2. **Modifying an ENTITY sprite.** `entity_renderer` offers `draw_with_alpha` and nothing else, so a
   blue-shifted frozen body has no path.
3. **Anchoring a SPRITE to a silhouette.** The nameplate and floating damage numbers do this for text;
   nothing does it for art.
4. **A per-entity effect registry.** Instances are a flat vector with no owner, so nothing can answer
   "is this entity already burning".
5. **An externally driven clock.** `cast()` runs to completion on its own - no way to add a beat
   later, truncate a cast in flight, or place one at a time the server chose.
6. **Camera shake.** None in the codebase; 1999 shook it for Earth Shock Wave.

Items 1-4 are the status work; item 5 is the multi-hit work; item 6 is polish.

**Where these stand (checked against the code 2026-10-06; the list above is the 2026-09-04 reading).**
Items 1, 3 and most of 2 were met by the status presentation layer, OUTSIDE this schema: status auras are
drawn at the entity's current position every frame, so they follow and die with it, anchored on the ground,
over the body or overhead (`in_game_screen_status_visuals.cpp`, `push_status_auras`, from `statuses.json`),
and status body tints and alpha go through `resolve_status_body`; `entity_renderer` now also has
`draw_ghost` and `draw_silhouette`. Item 4: `spell_player` instances still have no owner - "is this entity
burning" is answered by the entity's status list, which drives the auras. Item 5 is met by
`spell_player::cast_beat` and `cast_volley_beat`, which place a beat where and when the server says. Item 6 is
still open: no camera shake anywhere in `src/`. A `spells.json` layer itself still cannot attach to an entity -
`spell_player::cast` still takes pixels.

### Where the authoritative spec lives

**This document.** The header comment inside `data/spells.json` was the de-facto spec while this file
described something else; it is now a pointer back here. When the schema changes, this file changes
with it in the same change set - a schema documented only in the data it describes is a schema nobody
outside the file can find.

Related: `.claude/design/plans/partial/spell_rendering.md` (what the renderer must be TOLD, and the multi-hit render
contract), `.claude/design/plans/partial/spells.md` sect. 3 (the settled vocabulary: **effect** = visual,
**outcome** = what a cast does, **status** = a timed state on an entity; this pointer used to name a
`spell_decisions.md` that is not in the repo).

### 6r. `ray` - a stretched beam from the caster to the aim (God's Hand, 2026-12-08)

A spell entry in `data/spells.json` may carry a `ray` object (read in `src/client/spell_player.cpp`, `cast_ray` / `has_ray`):

- `start_tiles` - the tile the ray's front leaves from (1 = the first tile out); `ms_per_tile` - front speed, matching the
  server's `beat_step_ms`; `linger_ms` - how long the beam holds after the front arrives.
- Groups, each an effect record name plus offsets: `crown` (caster-anchored overhead layer after the uniform wind-up, held until
  the beam ends), `beam` (stretched from the crown to the moving front; `length_px` is the sheet's own length, the stretch base),
  `contact` (the front's head, 8 headings N..NW at a fixed frames-per-heading), `impact` (played when the beat on the aim tile
  arrives; with no aim beat it lands after the last beat).
- The beam is the ONLY render-time stretch in the effect system: along its length only, the sheet's own nearest filter, marked
  `// scale-ok` at `draw_frame_stretched` in `effect_player.cpp` (user-approved exception, 2026-12-08). Server side: outcome
  targets 7 `ray_band` / 8 `ray_impact` (`src/shared/game/spell.h`).

### 6x. `puff_trail` - a status's visual aura (HB-0409, 2026-10-08)

An effect record with a `puff_trail` block is drawn as a trail of puffs for any entity carrying a status whose
`status_effects.display_id` names the record. That entity can be a creature, another player or the local player. A
new aura is therefore an `effects.json` record plus a status row, with no code (user, 2026-10-08: "we might have a
lot of those"). Each puff stays at the world position where it spawned, plays the record's frame window over its life and
fades out. The emitter stops when its host loses the status, leaves view or dies.

| key | value |
|---|---|
| `size` | `"host"` (default: the host's silhouette bounds) or `"art"` (the art's native size) |
| `size_scale` | a multiplier, 0..8 |
| `spawn_ms` | `[min, max]` jittered gap between puffs, or one number for a fixed gap; the first puff starts at a random share of one gap |
| `fade_in_ms`, `hold_ms`, `fade_out_ms` | the life of one puff |
| `alpha` | the peak alpha, 0..255 |
| `tint` | optional `[r,g,b]`, overriding the record's tint |
| `layer` | `"air"` (default: depth-sorted with bodies by its tile), `"ground"` (a decal under them) or `"over"` (drawn after the sorted world, so it overlaps every body, its host included) |
| `anchor` | `"centre"` (default) or `"feet"`: the puff's bottom edge sits at the host's foot point and it grows upward |
| `anchor_to` | `"position"` (default: the host's interpolated world position at spawn, so a walking host lays a trail) or `"tile"` (the tile centre) |
| `rise_px` / `rise_host_share` | upward drift over the puff's life, in px (0..512) and/or as a share of the host height (0..2); added together |
| `scale_start` / `scale_end` | size multipliers at birth and end of life (0..8, default 1 / 1); rise and growth ease out `1-(1-t)^2` |

Scaling is nearest-neighbour. Live puffs are capped at 512 and cleared on a map change. `poison_puffs` (in
effects.hba) uses `poison_cloud_small`, anchor feet, scale 0.4 to 1.2, rise a quarter of the host height, a spawn gap of
350-550 ms, 900/700/1400 ms for fade in, hold and fade out (3 s), layer over, alpha 130 and tint [90,170,70]. The
blend is the record's own `blend` key; poison_puffs is `"add"` (HB-0454), so the tint and alpha are kept low to read
as a cloud rather than a glare.

### 6y. `flash` - a sheetless overexposed burst (HB-0438, 2026-10-10)

An optional `flash` block on any effect record: a burst drawn with no sheet that rises linearly to full, then fades
linearly to nothing. A flash-only record may omit `sheet`. It is read by whatever names the effect; today that is the
pet summon (`pet_summon_flash`). Every key is optional and takes its default when missing; negatives clamp to 0, and
the parser warns (naming the effect) when `rise_ms` and `fade_ms` are both 0.

| key | default | meaning |
|---|---|---|
| `rise_ms` / `fade_ms` | 250 / 1350 | time from nothing to full / full back to nothing |
| `core.tint` | [255,252,240] | colour of the burst over the subject (hides it at the peak), drawn after the darkness pass so it blazes at night |
| `core.radius` / `core.growth` | 20 px / 15 px/s | starting radius and how fast it widens |
| `core.passes` | 2 | additive passes, 0..4; 2+ takes the centre past white |
| `bloom.tint` | subject | area bloom over the lit scene (over-expose pass); omitted or `"subject"` = the subject's own colour (a pet's `pets_registry.json` `color`), else [r,g,b]; [255,240,214] when the subject has none |
| `bloom.night` / `bloom.day_cap` | 0.45 / 0.18 | bloom peak alpha share at full night / full day; dusk blends |
| `bloom.radius` | 72 px | wide-axis radius, foreshortened like a ground pool |
| `light` | on | light-layer emitter; `false` turns it off |
| `light.tint` / `light.radius` | subject / 112 px | colour (as `bloom.tint`) and wide-axis radius (foreshortened), anchored at the subject's ground point |
| `light.intensity` / `light.height` | 1.0 / 24 px | strength at full (scaled by the flash level) and source height |

The pet adds 5 px of core growth per tier in code. A sheetless record also lists in the spell-book effect list, where
its preview draws nothing.

`pet_sparkle` (effects.hba): blend add, 7 frames, 91x13 sheet, pivots centred; the client plays one twinkle over each
pet spark's life, so `frame_ms` is unused. Hand-baked (the script is gone); the PNG in the archive is the source.

### 6z. Particle emitters - `data/particle_emitters.json` (HB-0449, 2026-10-14)

A general particle system. Definitions live in `effects.hba: data/particle_emitters.json`, `{"emitters": {"<int>": {...}}}`
(`//` comments allowed), keyed by an INTEGER id that `particle_emitter_id` (`particle_emitter.h`) names in code. The host picks
the id, spawn point, spawn rate and subject colour; the data owns the look and motion. A wrong-typed field or a non-integer
key logs and skips that emitter. Today's users: 1 `pet_body_spark` and 2 `pet_orb_spark` (pets, HB-0437). Every key is optional.

| key | value |
|---|---|
| `name` | for authors and logs only; never read for lookup |
| `effect` | art effect id; omitted = the host names it (pets use their own `sparkle_effect`) |
| `blend` | `"add"` (default), `"blend"` or `"none"` |
| `offset_x`, `offset_y` | `[min, max]` (or one number) world px from the spawn point |
| `velocity_x`, `velocity_y` | `[min, max]` world px per second (negative y rises) |
| `life_ms` | life of one particle; the sheet's frames play once over it (a twinkle) |
| `brightness` | peak alpha share, 0..1 |
| `tint` | `[r,g,b]`; omitted = the host's subject colour |
| `whiten` | 0..1, how far the tint moves toward white |

A new particle is an enum value, a JSON entry and a host call to `particle_field::spawn` and `draw`; draw it after the
darkness pass when it adds light.
