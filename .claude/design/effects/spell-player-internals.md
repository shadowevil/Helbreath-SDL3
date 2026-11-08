# effect_player / spell_player internals - the rules the code comments used to carry (section 12)

_Added by the wave-2 filing pass (2026-09-28). Section 12 is NEW: it did not exist in the pre-split
`.claude/design/effects.md`, so no old citation points here. Index: `.claude/design/effects.md`. Read
before changing how `effect_player` / `spell_player` resolve a frame, a shadow flag, a duration or a
lookup, or before adding an authored number that ends up in a draw loop. The per-effect design is in
`effect-light.md` (light) and `staged.md` (stages); the "why this once broke" stories are in
`.claude/design/plans/partial/spell_rendering.md` sect. H (H13-H18 for this pass)._

_ASSESSED, NOT SPLIT (documentation_standards sect. 1; ~46 KB against the ~10 KB prompt, 2026-09-28). The
sections stand alone and are looked up one at a time (someone fixing a field cell has no use for the wire
path), and this is a reference consulted per topic, not read start-to-finish - which argues FOR a split. Not
done here because the filing pass was told to propose, not split. **Proposed split**, keeping this path as
the index and the numbers 12a-12i (sect. 5): this file keeps 12a-12d + 12i (~17 KB, the resolver rules,
handles, loader guards, ceilings, gotchas); `spell-player-wire-path.md` takes 12e (~15 KB); and
`spell-player-fields-and-sound.md` takes 12f-12h (~13 KB). Cross-references to repair on the split: 12e and
12g cite 12a, 12g cites 12f, and `spell_rendering.md` H14 / H18 and `staged.md` 10g cite 12a by section._

## Contents

- 12a one function owns one fact (frame, delay, shadow flag, playback, position, extents)
- 12b instance handles and one-shot options
- 12c loader guards and per-frame lookup avoidance
- 12d authored-value ceilings (table)
- 12e the wire path: beat timing, end burst, server footprint, cast lock, volley, spawn_shot
- 12f sound plumbing
- 12g client ground-field cells
- 12h bridge readouts
- 12i gotchas (shared RNG, eager `value_or`, the `wander` key)

## 12a. One function owns one fact

The recurring failure in this code: a fact that three draws all need was re-derived in each, the copies
drifted, and the symptom appeared far from the cause. The rule is one resolver per fact, resolved once.

- **The current frame is `effect_player::current_frame`, and nothing else.** It clamps `frame_start`
  into `[0, total-1]` and the count into `[1, total-start]` against the SHEET's frame count, and holds a
  one-shot's last frame. The sprite blit, its shadow and its light are three draws of ONE frame and must
  never disagree about which (the two hand-rolled copies that drifted are `spell_rendering.md` H14).
  Callers must check `live.art` and a non-empty frame table first, because the clamp reads the sheet
  through `live.art`.
- **The per-instance frame delay has one resolver** - the place that applies the instance's `frame_ms`
  override. Two consumers read it (the retire test and the current-frame index) and must not disagree
  about how fast an instance runs.
- **The shadow flag is `effect_def::casts_shadow`, already folded with the light rule at `load()`**
  (a lit effect reads false). `effect_player::world_sprite_casts_shadow` and its spell-side twin answer
  it BEFORE the draw, because the shadow pass holds instance indices, not ids, and must know in advance:
  a shadow source assigned to an instance that draws nothing spends a light claim and a mask scratch on
  an empty draw, and makes `in_game_screen::has_shadow_casters` say true for whichever lamp claimed it,
  so that lamp pays `begin_light_merge`, `begin_shadow_mask` and the whole masked-pool round trip every
  frame for a mask that can only come out empty. The layer-side answer is about the LAYER, not this
  instant: `draw_world_shadow`'s timing tests are deliberately not repeated, so the answer holds for the
  instance's whole life. It is conservative in one direction only - it may say true on a frame whose
  draw skips (an impact still waiting on its cause) and can never say false for a frame that draws,
  which would silently drop a real shadow. Ask, never re-derive (the lie this replaced: H18). `effect_player` exposes both shapes of the ask - by
  instance index (`world_sprite_casts_shadow`) and by effect id (the id-shaped half, for `spell_player`
  layers, which name effects by id); both read the one flag.
- **The layer-side shadow predicate is the draw's own first two tests, verbatim and in order**, and its
  return is the flag both `draw_effect_shadow` calls end in - the whole reason the two cannot drift: no rule
  is stated in the predicate that the draw does not also apply, and `effect_player`'s flag is the same
  resolved one (the light rule already folded in at `load()`). A beam layer falls out on the empty-effect
  test, exactly where the draw ignores it too (a bolt is geometry, so a beam layer normally names no effect;
  `layer_spawns` exists so such a layer still spawns). There is deliberately NO `beam.enabled` test of its
  own: the draw has none, so a layer with a beam AND a shadow-casting effect still gets that silhouette drawn,
  and a beam test would be the predicate answering false about a draw that happens - the one direction it
  must never be wrong in. The single thing it cannot see is a sheet that failed to load (the draw returns on
  that too and `effect_player` exposes no accessor): a wasted empty pass at worst, never a dropped shadow.
- **One builder for a lit frame's emitter** (`light_emitter_for`: the derived level, tint and radius of
  that frame, placed at a ground point and elevation). Shared so a spell layer and a preview instance
  cannot drift on how an effect's light is shaped; only WHERE it is differs. False when the effect emits
  nothing, is not loaded, or that frame is dark.
- **A frame window has a fallback**: a layer that authors neither `frames` nor a usable stage list takes
  the effect's own window, so a stage-resolution failure plays the whole effect once rather than the
  single frame a bare `frames` default of 1 would give.
- **Extents are unions, in anchor space.** `frame_extent_y` / `_x` return the union of the window's
  frames' ink boxes (pivot-relative, screen-Y down, so "above the anchor" is negative; `out_bottom` and
  `out_right` are one past the last row / column). A union and not per frame, because per-frame pivots
  ARE an effect's animation path: a caller placing a sheet moves the whole animation as one object or
  flattens the motion out of it. Two calls, not one, because the axes answer different placement
  questions and every caller wants exactly one. False when the effect is not loaded or the window is
  empty; the caller then applies no placement.
- **A draw's colour-mod alpha is the CALLER's fade, never the tint's.** A tint authors a hue; an alpha
  carried in through it would fade every draw of that effect everywhere. Opaque unless a caller asks
  (`draw_frame`).

- **Playback has ONE description: `layer_total_seconds` and `layer_frame_at`** (the staged-effect
  statement is `staged.md` sect. 10; the light's fade is no longer a third function - its level now comes
  from the frame `layer_frame_at` picks, via `light_emitter_for`). Retirement, sprite, shadow and light each re-derived
  "how long does this run" and "which frame is it on", which agreed only while a window was one linear
  pass; anything else, a looping stage, made them disagree - an instance retired mid-draw or drawn past its
  end. `hold_override` (the wire's length for the repeating stage; negative keeps the authored plan) is an
  EXPLICIT argument at every call site, never a default: a consumer silently taking the authored 30 s while
  its neighbours take the wire's 6 s would draw past the end or retire mid-draw, the exact failure the trio
  exists to prevent. `layer_stage_at` (DEF_CLAUDE_TESTING only; which stage `life` sits in, and whether it is the repeating
  one; -1 when unstaged or run out) is a READOUT, not another consumer: the draw asks `layer_frame_at`, which walks
  the same plan by the same rule. The repeating-stage span (`repeating_cycle`: where the repeat starts in the plan, how long
  one loop lasts; false when nothing repeats or the cycle is degenerate) has one helper, shared by reading
  an instance's loop phase and restoring that phase on a refresh, so the two cannot disagree about where
  the loop starts. **A hold is rounded UP to a whole number of cycles** - the authored hold at load
  (`resolve_plan`) and a wire-supplied one alike - so the closing stage takes over from the TOP of a loop
  rather than part-way through a frame, and the time-based total can never disagree with the frame-based
  walk; a streamed-in fire that skipped the rule would die mid-flicker.
- **Where an instance is, and how high, each has one function.** Flight progress (`flight_fraction`: 0 at launch, 1 on
  arrival, 1 for anything that does not travel) is decided in one place so ground position and height
  cannot disagree about where in its travel the instance is. `instance_ground` is the GROUND point `life`
  seconds in (a projectile crosses from launch to landing, its emitter offset tapering out as it closes),
  and the depth sort, sprite, shadow and light all read it. `instance_elevation` is its pair: a layer with
  a fall descends under constant acceleration on its OWN clock and stays down once landed; otherwise a
  projectile's lift tapers away across its flight and an impact holds it. Everything either needs is on the
  instance, so sprite, shadow and light cannot disagree about where or how high the effect is.
- **"Already burning on this tile" is matched on the EFFECT, not the layer**, so a Fire Wall landing across
  a Fire Pillar finds it - what shares a tile is the fire itself, whichever spell laid it. One lookup,
  shared by the local `one_per_tile` refresh and a ground-field cell's placement, so the two cannot
  disagree about what "already burning here" means.
- **Two small parse/geometry helpers exist because their copies drifted.** The ground ring
  (`ground_ring_offset`): an area-uniform random point in an ELLIPTICAL ring on the ground, 2:1, so a spread
  lands ACROSS the isometric floor rather than reading as a circle; radii in pixels, inner 0 fills a disk;
  three places wanted it (an emitter's scatter, a volley's disk spread, a path spread with nowhere to run) and
  each was free to apply the floor squash differently. The authored `[r, g, b]` reader leaves `out`
  unchanged when the key is absent or malformed, so every caller seeds `out` with its own default first; the
  copies that grew across the spell and effect loaders had already drifted on how they narrow an
  out-of-range channel.
- **A layer "produces something" if it has an effect OR a beam.** An empty `effect` is usually a pure
  timing layer, but a beam draws geometry rather than a sprite, so it spawns on an empty effect too.

## 12b. Instance handles and one-shot options

- **`spawn_once` returns an opaque handle** so a caller that owns a REASON for the effect can end it
  when the reason ends first: a cancelled wind-up, a caster who dies, warps or leaves view mid-charge.
  `0` (`invalid_effect_handle`) means no instance - an unknown id or a failed load - so a caller can
  hold and `stop()` unconditionally either way. Ignore the handle for a fire-and-forget burst; hold it
  for anything whose cause can stop.
- **Handles are minted from a monotonic counter (`m_next_handle`) and never reused.** A handle held past
  its instance's own retirement then matches nothing and `stop()` is a harmless no-op; a recycled id would
  make a late `stop()` kill whatever landed in the slot next. An instance nobody can stop (every looping
  preview, and a one-shot whose caller dropped the handle) carries 0.
- **`total_seconds > 0` paces the whole animation to fill exactly that long** instead of the authored
  `frame_ms`: the caller owns a duration (a spell's cast time) and the art has to match it, so one sheet
  reads as a 2 s wind-up or a fast one without a second copy of the art. 0 keeps the authored speed.
- **`ground_level` is per INSTANCE, not per effect.** It draws under the entities on its tile instead of
  in the air over them. An effect at a caster's own feet covers the very character it belongs to in the
  air, and its glow reads as in front of them rather than around them; but the same sheet thrown at a
  target is legitimately in the air. A one-shot uses the effect's own default blend; the spell-book's
  Additive / Alpha buttons override that per cast.

## 12c. Loader guards, and lookups that must not run per frame

- **Read stage spans, `one_per_tile` and the frame window ONCE at spell load and cache them on the
  layer.** Every lookup on `effect_player` allocates a string (`std::string(id)` into the map), so none
  belongs in a per-frame or per-spawn path.
- **`effects.json` is parsed with `ignore_comments`, matching `spells.json`.** The catalogue is
  hand-authored and wants explaining; without it a single `//` fails the WHOLE parse and every effect goes
  missing.
- **Optional keys (stages and the like) are read type-guarded, never with `value()`.** The manifest will
  eventually be refreshed from the server's content cache, and nlohmann throws on a type mismatch, which
  would escape `load()` and take the client down instead of skipping one bad record.
- **`frame_ms`, the light block and the playback plan are resolved ONCE at spell load and cached on the
  layer** (`frame_ms_resolved`, `light_resolved`, the plan from `resolve_plan`), for the same reason as
  above: four consumers read the per-frame delay every frame, and the catalogue lookup behind it builds a
  `std::string` to hash. The plan additionally must not be resolved live because a live lookup would
  allocate four times per instance per frame AND let those consumers disagree if any one resolved
  differently. An empty plan means unstaged: the layer plays `frame_start` / `frames` straight through,
  which is what every spell did before stages existed.
- **Keys a layer kind ignores are warned, not silently dropped.** A projectile's frames come from its own
  directional / looped model and its life is the flight time, so `stages` there would parse and then quietly
  do nothing; a beam runs its own phases. Say so at load rather than leaving the author wondering.
- **The light default is the effect's own block; a spell overrides only the keys it names** (user,
  2026-07-29) - the same relationship `blend`, `tint` and `frame_ms` already have, so a shared effect can
  light differently per spell without a second copy of the art.

## 12d. Authored-value ceilings

Every authored number that reaches a draw loop is bounded where it is parsed, and warned as well as
clamped (a value silently ignored is a value that gets typed again, larger).

| value | ceiling | why it is a COST bound first |
|---|---|---|
| light `gain` | `effect_player::effect_light::max_gain` = 8.0 | every consumer spends gain as repeated additive passes of a whole quad (`spend`), so a mistyped `"gain": 400` is hundreds of full-quad draws per lit instance per frame, not a 400x brighter light; a bolt's channel ribbon redraws every pass along the whole spine, so 400 there is tens of thousands of quads in one frame |
| emitter instances per layer | `max_emitter_instances` = 64 | each instance costs a live entry, a draw, a shadow and a light source every frame, so a mistyped `count` is a frame-rate cliff, not a visual oddity |
| repeating-stage hold | `max_stage_duration_ms` = 60000 | the value will arrive from the server's content cache, so it is data the client did not write and cannot trust; a minute is well past any plausible spell (the 1999 fire spells ran 30 s) |
| jitter | `max_jitter_ms` = 30000 | a typo cannot strand instances far past the end of the cast, sitting invisible for most of a minute |
| cast time | `max_cast_ms` = 10000 | drives the movement LOCK, so an over-long value would root the player with no way out; tighter than the jitter ceiling on purpose |
| impact fall | `max_fall_ms` = 5000 | a fall is a lead-in to the effect actually playing, so an over-long one reads as a hang rather than a drop |
| `hold_last_ms` tail | `max_hold_last_ms` = 3000 | a tail is a BEAT at the end of an animation (a few hundred ms), so anything near the ceiling is a typo, and a layer held far longer is indistinguishable from one that never retires; a genuinely persistent effect is a STAGED one (repeating middle), a different mechanism |
| bolt phases | leader flicker >= 1 ms (`min_beam_flicker_ms`), `min_phase_seconds` = 0.001 | a flicker divides the leader phase and a phase length is a divisor, so zero would divide by zero |
| bolt channel light | `max_beam_light_intensity` = 8.0 on the PRODUCT `fade * path_light * gain` | see `effect-light.md` 10c-i (procedural lightning): the bound sits on the product, not on `path_light` alone |

**Every authored time is milliseconds and says so in its key name (`_ms`).** Frame timing was already in ms, so
the old mix of seconds and ms meant remembering which was which per key; the suffix removes the guess.
Internally the values become seconds at parse, because the simulation runs in seconds. **A parse guarded
like `parse_jitter` is the pattern** for any numeric key that could root the caster: a non-numeric value
would throw out of `load()` (only the parse itself is caught) and an unclamped one would root the caster for
minutes (the cast-time key is the case that named it).

A spell's own light `gain` ceiling is deliberately far past anything authored (at the time `effects.json`
topped out at 2.5 and no spell overrode gain at all): it bounds a typo and nothing an author meant.

**A ceiling must sit on every door in.** Gain reaches the draw by TWO doors: `effects.json` (clamped in
`effect_player::load()`) and a spell layer's own `light.gain` override (clamped in `spell_player`). Clamping
only the override was the half-fix - a spell that overrides nothing copies the effect's whole light struct
across, so an unbounded value authored on the effect reached the identical draw having passed no bound.
Both doors now clamp against the one `max_gain` declared beside the field (a spell-side constant that
briefly duplicated the 8.0 by hand, `max_layer_light_gain`, is gone), so the two cannot drift.

## 12e. The wire path: a server resolve becoming a picture

- **A wire offset is an ARRIVAL, and the server computes the damage from it** (`spells.md` 4.44), so
  beat timing (`spell_player`'s schedule fitter) has two regimes. A spell that CAN hit the deadline - a shot
  launched from the caster has a flight to stretch or shorten - is given it untouched: honouring the number
  exactly keeps the picture and the damage on the same instant, and nothing is scaled or dithered. A spell
  whose shots appear AT their own tile has no flight to spend, so its only shaping is the authored volley:
  the server owns the footprint and the ORDER the storm sweeps in; the authored entry owns how long the
  whole thing takes and how ragged it is. For those the wire schedule is SCALED - one factor over every
  offset, never a shift - until its span fits the volley's own jitter span, and each beat takes an
  independent dither of up to one authored jitter step, so tiles the server timed to one instant stop
  landing as a hard rank. **COMPRESSION ONLY**: a wire schedule already inside the authored window passes
  through untouched, as does a spell that authors no volley rhythm at all.
- **`jitter` has two authored forms**, used at two levels: on a spell it staggers the volley's `count`
  shots, on an emitter it staggers that layer's instances (a firework's fountains go off one after
  another). `0.25` is an EVEN step (item k fires at k * step: rhythmic, deterministic); `{"min": a, "max":
  b}` is RANDOM (each item draws its own delay in [a, b]: organic). Either way the FIRST item fires at the
  window's start (0, or an authored min), so a cast begins the instant it is cast rather than waiting out a
  random draw. Timing is deliberately separate from the caster's movement lock (`spell_def::cast_seconds`).
- **The end burst (`end_burst`) is the climax a resolved cast cannot state.** Every beat is one tile,
  timed by its distance, and a shot lands on each identically - so a corridor spell has no arrival, the
  storm simply stops. `cast_end_burst` is called once per resolve, after the beats, and lands around the AIM
  point, which the caller supplies and which is NOT the last beat: the schedule's farthest tile is the
  corner of the area outcome, several tiles past what the player aimed at. No-op for an unknown id or a
  spell with no burst. It is a VOLLEY, not a new kind of thing - `count` shots over `jitter`, scattered by
  `spread`, fired through the spell's OWN projectile and impact groups - so Blizzard's climax is made of the
  same falling ice as the rest of the cast and needs no second layer set. It adds no FOOTPRINT (the beats
  say where the cast landed; the burst lands inside them, on no tile the resolver never touched), and its
  size is a LOOK, independent of the damage area: Blizzard's is the 1999 client's own +-60 px on both axes
  (`working/reference/original/Client/Game.cpp`, line 15292 as of 2026-09-28) = 3.75 tiles across at 32 px
  per tile.
- **`block_width_tiles` / `block_height_tiles` are the SERVER's footprint for the spell, in whole tiles, and
  override the authored block outright.** Pass 0 for either when the server states none (a display-only
  cast with no `world.db` row) and the authored default stands. Handed in rather than authored because every
  other extent of a resolved cast is already the database's - the beats carry it - and the climax is the one
  part with no beat behind it (`spells.md` 4.33). A local cast passes 0 and keeps the authored numbers
  outright, which is what makes the dev Magic page the oracle a wire cast is checked against (4.33a).
- **The server owns the footprint, so a footprint layer collapses to its anchors.** The instance count of a
  layer's emitter is one per authored anchor, or one per TILE when a pattern is given, unless `count`
  overrides - capped at `max_emitter_instances`. `server_owns_footprint` drops the pattern AND takes the
  `count` with it: on a layer that states `along_path` or `tiles`, `count` IS the pattern's length ("ten
  instances stepped along the cast line"), so honouring it with the placement rule suppressed would stack
  ten identical sprites on one point. A layer that states no footprint keeps its `count`, because there it
  is a cluster size (blizzard's two sparkles, ice_strike's three ground marks) - a look, not a footprint.
- **The instance count is one shared function**, used by the spawn path and the derived cast lock. When they
  each carried a copy the two drifted: the lock's copy missed the cap and counted a beam-only layer as
  spawning nothing, so a mistyped count over-rooted the caster and a bolt's jitter never reached the lock at
  all. The LOCK asks for the AUTHORED number (the default): it is the movement lock the player pays for
  casting, decided from `spells.json` before any resolve exists to narrow it.
- **The caster's lock (rooted seconds)**: absent = derived from the longest jitter chain, so a streamed
  volley holds the caster through it by default; a set value overrides outright - 0 frees the caster entirely
  (a celebratory spell you can cast on the move), a larger value is the seam a channelled spell will use to
  hold the caster past its own visuals.
- **One volley implementation** behind both `cast()` and `cast_volley_beat()`: `count` shots re-aimed over
  the authored `spread`, each handed to `spawn_shot`. A wire-driven volley cannot drift from the locally
  composed one - which is exactly the oracle a one-beat resolve is supposed to match. `base_delay` is added
  to every shot's authored jitter and `delay_is_arrival` says which end of the flight all of that describes;
  `journal_id` is the def's own key, used only by the testing journal (the caller already holds it).
- **The `variant` sentinel means "NOBODY NAMED A LOOK - compose the picks here".** A local cast passes it,
  and so does a beat whose variant is the default 0, because pinning every layer group to index 0 is a
  choice and a beat that named nothing has not made one. It is negative so it can never collide with a real
  layer index the wire might carry.
- **`spawn_shot` lays ONE shot, and is the only place a shot's timing and layering are decided.** It is
  shared by `cast()` (once per volley shot, at a point it scattered itself) and `cast_beat()` (once, at a
  point the SERVER chose), which is what keeps a wire-driven cast identical to a locally composed one below
  the aim. Its `delay` means whatever the CALLER says: `cast()` passes a LAUNCH STAGGER (the volley's own
  rhythm, `delay_is_arrival` false); `cast_beat()` passes an ARRIVAL the server committed to and sets the
  flag - the shot then launches immediately and its flight is stretched to fill the window, so impact and
  the server's damage land on the same instant instead of a whole flight apart (`spells.md` 4.44). Inverting
  that unconditionally would silently re-time every local cast, which is why it is a flag and not a rule.
  `reaim` faces the missile along its OWN path rather than the cast direction (a scattered shot would
  otherwise fly sideways). `launch_sound` is THIS SHOT's own launch (`shot_launch` / `burst_launch`), heard
  from the caster as the shot leaves - `delay` on a staggered local volley, zero on a wire beat whose flight
  is fitted to its arrival; empty for a spell that launches once per cast.
- **`server_owns_footprint` is a SEPARATE flag from `delay_is_arrival`, on purpose.** `cast_volley_beat`
  also sets `delay_is_arrival` but composes a whole authored volley and must keep every emitter pattern it
  authored; only `cast_beat` passes `server_owns_footprint` (see `spawn_layer_instances`). The tile-space
  placement it switches off is resolved ONCE into two locals rather than checked at each of the two
  branches, so the emitter can never end up half-suppressed (an `along_path` ignored while `tiles` still
  fired would be a shape nobody authored). What the count does on a footprint layer: it belongs to the
  pattern - keeping it once the pattern is gone would stack the whole run on one point, ten earth rocks on a
  single tile staggered 25 ms apart, which is a strobe rather than a wave. The pixel anchors survive (a
  layer that authored several nudged copies keeps them).
- **A stated footprint REPLACES the authored spread shape; it is never a scale of it.** `block_width_tiles`
  x `block_height_tiles` whole tiles, world axes, centred on the aim; both places a stated size reaches (the
  authored volley and the climax) hand their spread through the one substitution, so they cannot drift on
  what a size means. The disk case is ELLIPTICAL (`ground_ring_offset` squashes y by `ground_ellipse_squash`
  so a scatter lies on the floor) and no ellipse of that fixed 2:1 ratio covers a square box without spilling
  far outside it: a 5x5 would need a 5.6-tile radius, drawing 11 tiles wide. The squash belongs to a scatter
  AROUND A POINT, which is a look; a stated footprint is a MEASUREMENT IN TILES, which is the server's -
  squashing a measurement is what made the drawn cloud half as deep as the damaged box. `cluster_offset`'s
  rectangle is already un-squashed and world-axis, so a stated size becomes that. The shot COUNT is
  untouched (the art's; only where the shots land moves); a size of 0 on either axis hands the authored
  spread straight back.
- **Jitter rules that keep the lock honest.** The FIRST item always fires at the window's start (an authored
  `min` > 0 is a deliberate lead-in and is honoured). In random mode item 0 is pinned to `min`, so a lone
  item never reaches `max` - reporting `max` there would over-lock the caster. The lock's widest emitter
  jitter counts only layers a cast can REACH: `single` always plays `layers[0]` alone, every other mode can
  reach any layer (so the widest is the right bound), and an empty-effect layer spawns nothing. An emitter's
  jitter staggers ITS OWN instances only; it does NOT reach across groups - the projectile and impact groups
  are spawned by separate calls that each read their own layer - so an impact meant to trail its missile must
  author a matching jitter itself, in EVEN mode (random would re-draw and desync the pair).

- **Why a non-travelling storm's wire schedule is compressed and the client states no opinion on a
  travelling one.** A travelling shot can hit the server's deadline exactly (`spawn_shot` fits the flight to
  the window), so the client applies no scale (which would pull the picture in front of the damage) and no
  dither (which would push it behind): choosing how a beat LOOKS is the renderer's, choosing WHEN it lands is
  not. Only the non-travelling case (shots appearing over their own tiles) is shaped, because the authored
  volley is the only thing that can. HOW LONG THE STORM TAKES is the authored volley's own span - the spell
  was composed as `count` shots at `jitter`, the window the art was authored to read in - while the wire span
  is the server's controller cadence over however many tiles this footprint covered, which grows with the
  footprint and has no relation to how long a shard is on screen; left alone, a footprint deeper than a
  shot's own life can never light all at once, and a shape the player is meant to READ (a column, a ring)
  degrades into a front sweeping across the ground. It is COMPRESS ONLY and SCALE ONLY, never a shift: one
  factor over the whole schedule keeps a beat's offset from the resolve meaningful (a corridor starting two
  tiles out still opens a beat late, proportionally sooner) and every relative spacing the server stated;
  stretching a schedule that already fits would slow a cast the server timed tightly, and a spell with no
  volley rhythm (span 0) states no opinion. The dither is one authored jitter STEP - one beat's worth of the
  spell's own rhythm - so it can never reorder the sweep by more than the gap it fills.
- **The footprint is the server's, but a spell that authors NO `spread` is left alone - a rule, not an
  omission.** The authored `spread` says the volley SCATTERS; the world.db row says how far, because the row
  is what the damage is computed from, so retuning a spell's area in world.db moves the shots with it in one
  edit and the drawn burst can no longer sit inside the damaged box (`spells.md` 4.33). `meteor_strike` and
  `chill_wind` are `single_at_aim` because they depict ONE event over a wide footprint - one meteor, one gust
  - and scattering their single shot into the box would move the meteor off the tile the player aimed at.
  The art says whether a spell scatters; the server says how far.
- **`width` x `height` has ONE reading everywhere**: a rectangle in whole tiles, rotated with the cast when
  the block asks for facing space, WORLD-axis otherwise, and never floor-squashed. The volley branch used to
  squash its depth by the floor ellipse while the burst's cluster did not, so the same authored pair was two
  different blocks depending on the key it sat under; unifying them is also what lets a stated footprint
  arrive (`with_stated_footprint` turns the server's box into exactly this pair, so volley and climax place
  shots by one piece of code). The reason not to squash: a volley spread scatters missiles around a point and
  reads as a shape lying on the ground, so halving its depth makes it lie down; a burst states a FOOTPRINT IN
  TILES, and squashing that would quietly make a "5 wide, 4 deep" block 5 by 2 while the authored number said
  4. World axes because the area outcome the block stands in for is a world-axis rectangle around the aim
  (`world_runtime::collect_outcome_tiles`), so measuring it along the cast would lay it across its own damage
  on every diagonal.
- **A beat's `variant` overrides the layer pick, only when the server actually named one.** A resolved beat
  carries the look the server chose, which is precisely what an `order` / `random_cast` group's cast pick
  means, so a named variant is used for both groups; `volley_variant_compose` (a local cast, and a beat that
  named nothing) falls through to composing the pick locally, which is what makes a one-beat wire cast draw
  the same volley the dev Magic page does rather than pinning every group to layer 0. A `random` group
  re-rolls per shot regardless, which is how blizzard's three ice sheets stay mixed across a resolve. The
  last two arguments of the beat's `spawn_shot` call are the WHOLE difference from `cast()`: the delay is
  the beat's ARRIVAL (the shot is fitted to it, not started by it) and the footprint is the server's (no
  emitter under the shot lays a tile pattern of its own).
- **Two silent branches are silent on purpose.** An EMPTY display id is not a fault (`world.db` seeds
  `display_id ''` deliberately for statuses and spells whose cast has no art - see H16), and a resolved
  spell with no `end_burst` is the common correct state (no spell carries one since HB-0883), so warning there would
  bury the fault the unknown-id branch exists to report.

## 12f. Sound plumbing

- **The spell layer decides WHEN a sound belongs; the screen owns the mixer.** Sounds leave `spell_player`
  through hooks, not a `sound_manager` reference (the cast, a shot leaving, a layer beginning, a field
  burning), which leaves `spell_player` playable with no audio at all. An empty id is a no-op and an unset
  hook is silence, so an unbound spell simply stays quiet.
- **A LOOP is the one sound with a lifetime.** A ground field crackles from the first of its cells this
  client sees until the last one goes (`spells.md` 4.82), so starting one hands back a token the spell
  layer keeps, moves and finally stops. The token is the mixer's own voice handle passed through opaquely;
  `no_sound_loop` means nothing started.
- **The impact sound rides on the INSTANCE**, not looked up when it fires: by then only the layer is in
  hand and a layer does not know which spell spawned it. Empty on a projectile (only the impact phase
  sounds) and when the spell binds no impact.
- **A cast key folds identical impact sounds that begin together into one** (`emit_impact_sound`): a wire
  resolve's `cast_id`, a local cast's own key, or 0 for an instance no cast groups (a field cell, a climax
  shot), which is never folded. Local keys start at `local_cast_key_base`, one past the largest 32-bit wire
  `cast_id`, so a dev Magic-page cast can never be grouped with a server resolve that happens to share its
  number. `cast_key` is passed to the volley so every shot's impact sound groups under the one cast.
- **One impact sound per SHOT, on ONE layer.** An emitter can lay a dozen instances (a scattered burst, a
  tile pattern) and they are one event, not a dozen - sounding each would be a blare the concurrency cap would
  then have to paper over. So the spell's impact voice goes to ONE impact layer of the shot
  (`impact_voice_layer`): a burst built from rock plus dust plus a flash is one landing, not three. A layer
  wanting its own voice binds it per effect instead (`sound_bindings::effect_voice`).
- **The voice layer is the first that WAITS for its cause, not a beam.** A beam starts at once because it IS
  the cause, and a voice riding it put a strike's landing at the moment the leader left the sky (unheard only
  while nothing that began at once could sound - `spells.md` 4.82). A group of nothing but beams still voices
  its first. The pick is made from the SAME list the spawn loop walks: a `random` group re-rolls on every
  `active_layers` call, so a second call could name a layer this shot never lays.

## 12g. Client ground-field cells

A persistent ground field (`.claude/design/plans/completed/ground_fields.md` 8) is the first thing in `spell_player`
that is NOT fire-and-forget. Everything else is caused by a cast, lives its authored window and is never
spoken of again; a field cell is a world object the SERVER owns - streamed in long after the cast that made
it, outliving it, retired by a message rather than by running out. It therefore needed what nothing else did:
a KEY the server can name it by, an entry point into the middle of a repeating stage, and a way to retire ONE
instance with or without its closing stage.

- **One message is one tile.** A cell spawns exactly one instance per authored impact LAYER, on the tile it
  names. The layer's emitter PATTERN (`tiles`, `count`, `scatter`, `along_path`) is the LOCAL cast's
  footprint and is deliberately not replayed: a five-cell Fire Wall would otherwise draw twenty-five flames,
  and the authored pattern and the server's cell list would be free to disagree about which tiles burn
  (`spells.md` 4.33). The pixel `offsets` anchor still applies - it nudges the art on its tile and states no
  footprint.
- **The join point: `age_ms` picks the stage.** 0 means placed NOW and plays the opening stage; anything
  else joins the repeating stage MID-LOOP, which is what makes walking back into view of a burning wall
  correct instead of replaying its ignition. `remaining_ms` is a DISPLAY HINT and is clamped, never trusted
  (data the client did not author; `staged.md` sect. 10).
- **A cell landing where the same effect already burns adopts that instance** rather than laying a second,
  exactly as a local cast does (`staged.md` 10a). **A duplicate of a cell already live is ignored outright -
  a re-send must never restart the fire.** The server's periodic reconcile can legitimately name a cell this
  client already holds; a second instance would double the light on the tile and re-playing the first would
  replay its ignition, the exact fault `age_ms` exists to prevent. An adopted instance keeps its OWN loop
  phase (re-igniting must stay invisible), so its hold is sized from THAT phase, not the wire's.
- **Every authored impact layer composes the cell, whatever selection mode the group carries.** `order`,
  `random` and `random_cast` all mean "which look does THIS SHOT take"; a field cell is not a shot, it is a
  persistent object the server placed and it must look the same to everyone who streams it in. Picking per
  cell would make one wall's five tiles five different fires, and two observers see different walls. A BEAM
  layer is never a field cell: it is a strike, not a hazard that sits on a tile, runs its own four phases and
  has no stage to hold, so a field made of one would flash once and be gone.
- **A cell has no facing.** The server named one tile, and the authored facing-space pattern that would have
  needed a direction is the footprint this path does not replay - so `dir` stays the enum's own first value
  rather than a borrowed one that would read as meaningful.
- **The hold for a cell is the phase it joined at plus what the server says is left, rounded up to whole
  cycles**, so the closing stage takes over from the TOP of a loop exactly as an authored hold does. A layer
  with nothing to hold keeps its authored plan (-1) and simply plays out - a mis-authored field then looks
  wrong rather than burning forever.
- **A placed cell and a streamed-in cell set DIFFERENT fields.** A PLACED cell waits out its share of the
  authored ripple - a `start_delay` counted down from elapsed 0 - while a streamed-in one is already burning
  and enters at the loop phase `age_ms` implies, which is `elapsed` itself. The ripple index is HOW MANY
  CELLS OF THIS FIELD ARE ALREADY DOWN: cells arrive in the server's placement order, which is the authored
  tile order (`staged.md` 10c binds the server to the same list), so counting them reproduces exactly the
  stagger a local cast lays and gives a freshly placed wall its ignition ripple back. A streamed-in cell
  takes none of it.
- **The key lives ON THE INSTANCE**, with the field it belongs to: the server's key for this tile of the
  hazard is what makes a field instance addressable at all (every other instance is spawned and forgotten),
  and it is carried on the instance rather than in a side map so there is no second container for
  `update()`'s erase to invalidate - the same reason `refresh_tile_instance` scans rather than indexes.
- **The wire's hold length is per INSTANCE (`live_fx::hold_override`), never per layer.** A layer is shared
  configuration - one `effect_layer` serves every cell of every cast of the spell - and two cells of one wall
  legitimately hold for different lengths, since the server jitters each cell's expiry so a wall dies
  raggedly. Written onto the layer, the last cell placed would re-time all the others. Negative means "the
  authored plan stands", which is every instance that is not a field cell.
- **A field cell NEVER sounds on the begin edge (`live_fx::silent`); the placement sounds instead.** The edge
  is per INSTANCE, wrong twice over here: a field is ONE event however many tiles it covers, and a cell
  streamed in was already burning before we could see it - replaying its ignition sound on arrival is the
  audible half of replaying its ignition frames. The edge also cannot fire for an instance whose delay is 0,
  which the first cell of a wall always has, so the placement could not rely on it either way. ONE sound
  covers the whole placement, raised at placement, and it is the ONLY audio a field gets: the cast that
  places one resolves with an EMPTY beat schedule (the cells are the picture, not the beats), so
  `play_volley` never runs and its launch sound never fires.
- **The field's LOOP is ONE per field, not per cell** (`spells.md` 4.82). It starts with whichever of the
  field's cells this client sees FIRST, which is not necessarily the placement - a field placed out of sight
  joins its crackle mid-flame when it streams in, exactly as its art joins the loop mid-cycle - and every
  cell that arrives after re-centres the voice. On any removal the vanish reads WHICH FIELD the cell
  belonged to before the cell stops answering to its key, and that field's voice is re-asked afterwards
  whichever way the cell went: a field that just lost its last cell stops crackling, including one walking
  OUT of view, whose loop starts again when its cells stream back in. A cell can also burn out on its own
  clock (its hold was sized from the wire's `remaining_ms`) before any vanish names it, so whether a field
  still burns is re-asked whenever a cell goes that way too.
- **Retiring one cell: the caller's choice is the VANISH REASON and nothing else.** `play_outro` runs the
  layer's closing stage from the top of the loop it is in; false drops the instance on the spot. An expiry
  (or an early removal) is the hazard ENDING and plays the outro; leaving the interest area is the OBSERVER
  moving, and an outro then would show a wall dying while it is still burning. That is why the vanish
  carries a reason where a ground item's does not - an icon has no outro to suppress. Three details keep it
  honest: the cell is gone AS FAR AS THE SERVER IS CONCERNED the moment it is retired, so what is left is a
  dying sprite on its own clock that stops answering to the key (a second vanish must not cut it again, and
  `has_field_cell` must not claim the hazard is still there); the hold is cut at the top of the loop it is
  CURRENTLY in, never mid-cycle - the rule the authored hold obeys - so a fire always dies down from a
  complete burn rather than mid-flicker, at the cost of at most one cycle of extra burn (0.56 s on the
  flame, 1.2 s on the cloud) when nothing is damaging (the server has already stopped ticking the cell); and
  a cell already PAST its repeating stage is left exactly as it is - it is dying already, and re-timing it
  would restart the death it is half way through.
- **A field's voice follows its cells through ONE function**: re-derive the field's loop from the cells alive
  NOW - stop it when none remain, else move it to their centre - so a vanish, an adoption and a cell
  burning out on its own clock cannot disagree about whether a field is still alight.
- **The wire's hold replaces the authored one in BOTH places** - the total-time function and
  `layer_frame_at`'s walk - and the two must substitute it identically or the instance is retired on one
  clock while it is drawn on another.
- **A local cast that adopts a field cell hands back the AUTHORED plan.** If the instance it just adopted was
  a server field cell, its wire hold and cell key belong to a hazard that no longer owns the tile; keeping
  either would leave a fire the server can still name but the caster now owns, and a later vanish would cut
  short a flame the vanish has nothing to do with.
- **Leaving the world or changing map drops every live instance, every launch queued behind a stagger, and
  STOPS every field's loop**: a map change leaves those fields behind (the destination's cells stream in and
  start their own), and leaving the world must not leave a crackle playing under the menu.

## 12h. Bridge readouts

- **A field cell's correctness is invisible to a screenshot**, so `spell_player` reports what a live field
  cell IS right now for the agent bridge: "joined mid-loop rather than replaying the intro" and "still in
  its repeating stage" are statements about WHICH FRAME of WHICH STAGE is showing, and a capture of a fire
  cannot answer either. The readout reports the same numbers the draw reads, so a test asserts on them
  directly. (Playbook: `.claude/docs/agent_bridge_playbook.md`.) The readout picks the SAME frame the draw
  picks, from the same walk: a readout that re-derived it could agree with the code and disagree with the
  screen.
- **Where each shot ACTUALLY LANDS is journalled, in tiles from the beat's own tile**, because it is the only
  way to measure the drawn footprint against the damaged one: a `spawn_point: target` shot spawns some 220
  world px ABOVE its impact and falls into it, so a screenshot shows the art nowhere near the tiles it is
  about to cover, and capture latency means the frame caught is rarely the frame wanted.

## 12i. Gotchas

- **The cast RNG is shared, so a new random draw shifts every later draw.** One seeded generator serves every
  random draw a cast makes: emitter scatter, volley target spread, `random` / `random_cast` layer picks, and
  both jitter levels. All cosmetic. The fixed seed makes a SESSION reproducible, but consumption is
  data-dependent - authoring a new random draw into one spell moves the scatter and layer picks of OTHER
  spells too. Do not chase a "regression" in a spell you did not touch before checking this.
- **`std::optional::value_or` is eager.** Its argument is evaluated whether or not the optional holds a
  value, so `value_or(m_effects.frame_ms(id))` pays the string-allocating catalogue lookup even when the layer
  authored its own override, and `value_or(walk_all_layers())` runs the whole layer walk when an authored cast
  time makes it dead. Use a branch (`has_value() ? *v : lookup()`), as the layer-property caching and the
  cast lock do.
- **The bolt roughness key is named `wander`, not `jitter`.** It is the px the FIRST midpoint may wander
  sideways, scaled by roughness at each finer level - a DISTANCE - while the `jitter` elsewhere in this schema
  is a time (`jitter_ms`). A schema-wide edit once conflated the two and silently flattened a bolt.
