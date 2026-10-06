# staged effects: a beginning, a middle that holds, and an end (section 10, with 10a-10g)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

_KEPT WHOLE on purpose (~17 KB after the wave-2 pass added 10g). Sections 10a-10g build on each other (10d exists because of the
key collision described in 10c) and this is the file you read start-to-finish when authoring a
staged or patterned effect, not one you consult for a single fact._

## 10. Staged effects - an effect with a beginning, a middle that holds, and an end

When this section was written, §6 (now `schema.md`) was still the ORIGINAL design sketch, never built as
written - there is no `fx.<name>` composition layer, and the `"loop": true` in its example was never
implemented (nothing reads it). §6 has since been rewritten to the schema as built (2026-09-04). What
follows extends it with stages, added for the fire spells.

Most effects play their frames once and end. A fire has a life cycle instead: it catches, it burns for
as long as the spell lasts, then it dies down. That needs a middle section that repeats for a duration
nobody knows at authoring time.

**The effect publishes named stages** (`data/effects.json`). They are INERT - nothing plays them unless a
spell asks for them by name, so adding stages to an effect does not change how it behaves today:

```json
"stages": [
  { "id": "ignite", "frame_start": 0,  "frames": 4 },
  { "id": "burn",   "frame_start": 4,  "frames": 8, "repeat": true },
  { "id": "die",    "frame_start": 12, "frames": 4 }
]
```

`repeat` marks the span a spell may hold. Any number of stages is allowed; `frame_start`/`frames` mean
exactly what they mean everywhere else (absolute into the sheet, and a COUNT - not a range).

**The spell selects stages explicitly** (`data/spells.json`), in the order it wants them, and says how
long to hold the repeating one:

```json
"stages": ["ignite", { "id": "burn", "duration_ms": 30000 }, "die"]
```

A bare string takes a stage as-is; an object carries parameters. `duration_ms` applies ONLY to a
repeating stage (ignored, with a debug note, anywhere else). Selection is opt-in: a spell that names no
stages plays the effect exactly as an unstaged one, and warns if the effect had stages to offer.

**Why the duration lives on the spell, and only covers the loop.** The loop is the damage window - a fire
that burns 30 seconds does 30 seconds of damage, with the ignite and die-down as cosmetic bookends
outside it. Total life is `ignite + duration_ms + die`. Tying the number to the loop rather than the
total means re-timing the art never silently changes how long the spell lasts. The value will eventually
arrive from the server via the content cache; `spells.json` carries the interim default, and because it
is data the client did not author it is clamped, never trusted.

**Lifetime is always bounded.** There is no indefinite loop anywhere: if a release signal is ever lost,
the worst case is a fire that ends early, not one that burns forever. Duration counts from each
INSTANCE's own spawn, so a staggered wall dies in the order it lit.

**Validated once at load** (never per spawn): overlapping stage frames, a stage running outside the
effect's own window, a spell naming a stage that does not exist, a staged effect used without selecting
stages, and an effect that both emits light and casts a shadow. Gaps between stages are deliberately NOT
flagged - skipping a frame can be intentional. Nothing is fatal; a mis-authored effect degrades visibly
and says why.

**One playback description, four consumers.** Retirement, the sprite draw, the shadow draw and the light
pass each used to re-derive "how long does this run" and "which frame is it on" from their own
arithmetic. That only agreed while a window was one linear pass - a looping stage would have made them
disagree, drawing past the end or retiring mid-draw. They now all go through `layer_total_seconds`
and `layer_frame_at` in `spell_player` (a third, `layer_light_fade`, this section used to name no longer
exists - checked 2026-09-28). Do not re-derive playback anywhere else.

Light envelope (corrected 2026-09-28): the old `layer_light_fade` envelope - a staged layer holding full
brightness until its CLOSING stage and fading across that, because fading over the summed life would leave a
30-second fire at half light 15 seconds in while its sprite still draws the burn frames at full strength - is
gone. The light's level now comes from the frame the draw picks (`light_emitter_for` at `layer_frame_at`), so
the envelope falls out of the frames' own derived levels, and a held burn stays as bright as its own frames.

### 10a. One instance per tile

`"one_per_tile": true` on an EFFECT (not on a spell) means only one of it may occupy a tile. A cast
landing where one already plays hands that instance to the new layer instead of spawning a second:

- it adopts the NEW spell's duration, tint and light - the tile's fire belongs to whoever placed it
  last, and a 60-second fire landing on a 30-second one leaves the tile burning 60;
- it resumes at the same point in its loop, so re-igniting is invisible (rewinding to zero would
  replay the ignition, making a topped-up fire visibly shrink and re-grow);
- its light stops compounding, which matters as much as the sprite - two flames on a tile were also
  two light sources.

It belongs on the effect because instances are matched BY effect: two spells sharing one effect must
agree, or which spell cast second would decide whether they stack. Off by default - a momentary burst
SHOULD stack, since two explosions on a tile read as two hits.

### 10b. An impact with no projectile still waits

> **SUPERSEDED (spells.md 4.51; checked against the code 2026-10-06).** A spell with no active
> projectile layer no longer waits: `spell_player::spawn_shot` sets the arrival to 0 when nothing is in
> the air, so the impact lands on its beat whatever `speed_tiles` says, and the high-`speed_tiles` advice
> below is a retired idiom. A falling layer (`spawn_point: target` + `fall_ms`) still uses `speed_tiles`
> as a floor under the fall - `schema.md` sect. 6 carries the current rule. The text below is the record
> of the old behaviour.

`speed_tiles` is easy to forget on a spell that has no projectile, and the default (9 tiles/sec) is
not "instant": an impact's start delay is `volley delay + flight time`, and the flight is computed
from the cast distance whether or not anything visibly travels. That is deliberate - an empty
projectile block is how a spell authors a delay - but it means a ground-target spell that should land
NOW sits four tiles out for `128px / 288px per sec` = 0.44s first.

For a spell that does not travel, author a high `speed_tiles` (the fire spells use 500). The flight
then collapses under `min_flight_seconds` (50ms), so distance stops mattering at all.

### 10c. Tile patterns that rotate with the cast

A layer's `position.tiles` is an explicit ordered list of tile steps. It now reads in one of two spaces:

```json
"position": { "space": "facing", "tiles": [[0,-2],[0,-1],[0,0],[0,1],[0,2]], "jitter_ms": 35 }
```

- **`world`** (the default) - absolute steps. Right for a pattern that must NOT rotate: a 3x3 block turned
  45 degrees would become a diamond.
- **`facing`** - each `[a, b]` is `a` steps forward plus `b` steps right of the cast direction, so one
  authored pattern serves all eight facings. "Right" is the facing turned a quarter circle, which in the
  clockwise 8-way enum is simply two steps on - and that reproduces the 1999 wall table exactly.

This governs `tiles` only; the pixel `offsets` beside it stay world-locked, and mixing the two warns.

The facing used is the cardinal-biased `direction_to` - the same rule right-click turning uses, so a wall
lies square to the direction the player's own body snaps to under that cursor. The 1999 server used a
pure sign-octant rule instead (any off-axis target gives a diagonal), which we deliberately do NOT match:
consistency with our own facing beats fidelity here, since 1999 had no right-hold facing to be consistent
with. **The server must mirror `direction_to`, not `cGetNextMoveDir`, when it owns the damage** - the
`tiles` contract is that the drawn pattern and the damaged pattern are the same list.

Because jitter is indexed by instance, the tile ORDER drives the ignition ripple: listing a wall end to
end makes it catch from one end; listing a field centre-first makes it erupt outward from the aim point.

### 10d. Re-aiming whole shots vs patterning one impact

`position.tiles` and `spread.tiles` look alike and do different jobs. The distinction matters because
picking the wrong one silently produces the wrong spell:

| | `position.tiles` (a LAYER's emitter) | `spread.tiles` (the SPELL's volley) |
|---|---|---|
| what it moves | that layer's instances, around ONE aim point | the whole SHOT - projectile, impact and flight |
| the projectile | unaffected: one missile still flies to the aim point | one missile per tile, each flying its own path |
| indexed by | instance `k` within the layer | shot `i` of `count` |
| use it for | a burst that blooms over several tiles | a volley that fans out |

Fire Strike is the first: ONE fireball flies to the aimed tile and its impact blooms over five tiles
(`position.tiles`). Mass Fire-Strike is the second stacked on the first - THREE fireballs fly to three
tiles across the facing (`spread.tiles`), and each one blooms its own five (`position.tiles`).

Both read the same `space` vocabulary. `spread.tiles` defaults `count` to the pattern length, so a
pattern covers itself without restating its own size, and it takes priority over the random `radius` /
`width`+`height` shapes when both are authored.

A `spread.tiles` pattern is deterministic - shot k always lands on entry k, so the footprint is learnable -
and it resolves against the CAST direction, not each shot's own: a fan must stay a fan.

One asymmetry to know: a beam layer takes the emitter offset on its TARGET end only. The caster end
is where the caster stands, which no emitter pattern should move.

### 10e. Re-authoring a stripped pivot

The asset bake strips per-frame pivots to `0,0`, which draws a frame's TOP-LEFT on the anchor - the
sprite lands down and to the right of the tile it belongs to. The fix is not to centre it: the 1999
`.pak` carries its own per-frame `(pivot_x, pivot_y)` and **those pivots ARE the animation**. Earth
spikes hold their base while the top climbs 42px; a poison cloud bobs; a burst drifts. Flattening that
to a constant is what makes an effect look like it is sliding.

So: read the original pivots out of the pak (`working/reference/original/Helbreath/SPRITES`, mapped to our ids
by the retired recipe at `working/reference/historical/projects/assetpack/recipes/effects.json`) and use them as
the base, choosing per effect how they meet our ground anchor:

- **verbatim** when the original already reads right against a feet/tile anchor
- **vertical motion kept, x snapped to `-w/2`** when the horizontal wobble is bake noise rather than art
- **shifted** so the effect's own ground line lands ON the anchor (spikes erupt FROM the tile, not 32px
  below it)
- **bottom-pinned** (`-w/2, -h`) when the effect must stay planted and grow upward
- **re-authored** in the rare case the original used a different convention - `cancellation`'s pak
  pivots place it ~100px left and ~80px above the anchor, so it gets centred on the tile instead

Verify by reloading the archive from disk and re-reading the frame table: a save that reports success
is not proof the bytes changed.

A SHIFT is a constant applied to every frame, never a per-frame recomputation - assert the min-to-max
pivot span is unchanged and the authored motion survives. Some sheets need one because the original
anchored against something other than our ground point: `earth_shock_rock` / `earth_shock_dust` sit a
tile low verbatim (their late frames even run to POSITIVE pivotY) and take a constant -20px, while the
ice sheets needed none. It is per-sheet - apply verbatim, look at it, shift only if it sits off.

Do NOT correct a mis-anchored sheet with a pixel offset in `spells.json`. The pivot is the asset's own
anchor, so fixing it there fixes every spell that uses the sheet - and an emitter offset moves the
effect's LIGHT as well as its art, while a pivot moves only the art. That asymmetry is the tell: if
changing the pivot moves the sprite but leaves the glow behind, the fault was an authored offset.
Inhibition-Casting hit this exactly, from porting the original's `dY + 40` - a draw-call offset against
the 1999 anchor, not a real one.

### 10f. Falling out of the sky, and running down the cast

Four keys place an effect somewhere other than "at the aim point, on the ground". They were added for
the ice spells, the meteor and the two shock-waves.

**`spawn_point: "target"`** (PROJECTILE layer) - the projectile spawns over its OWN landing point
instead of at the caster, so it never crosses the ground from the caster's feet. Paired with
`spawn_height` that is ice appearing overhead; add an emitter offset and it slides in from that offset
as it descends, which is how the meteor comes down at a slant. Where it starts is all this changes -
the spread still decides where it lands.

**`fall_ms`** - the layer descends from `spawn_height` to the ground under CONSTANT ACCELERATION on
its own clock, rather than a projectile's default linear taper across the flight. Half the time
elapsed covers a quarter of the drop, so it hangs and then plummets. Timing the fall separately from
the flight means ice falls at the same rate whether it lands two tiles away or twelve, and a falling
projectile's ARRIVAL becomes the later of its flight and its fall - so the impact waits for it to
actually land. It belongs on the PROJECTILE and not the impact: falling is travel, the shatter is the
impact, and the server will bind damage to the impact.

**`spread.path_width`** (the SPELL's volley) - each shot aims at a random point anywhere on the
caster->target line, within a band this many tiles wide. Every other spread shape clusters around the
aim point; this one covers the whole way there. It stands off two tiles from the caster - waived if
the cast was aimed closer than three, which is the player choosing to stand in it - and always spans
at least its own width, so a point-blank cast still lays a patch.

**`position.along_path` + `position.start_tiles`** (a LAYER's emitter) - the layer lays its instances
in an EVEN, ORDERED run from caster to target, spanning whatever distance the cast actually covers.
`start_tiles` holds the first one clear of the caster, waived when the aim is inside it. Being ordered
and even (rather than random) is what lets two layers share one run and stay welded - an earth wave's
rock and its dust are one eruption, and only a matching even `jitter_ms` keeps them together.

Note the two path keys are NOT one key, for the reason 10d exists: `spread.path_width` is a WIDTH in
tiles on the volley, `position.along_path` is a bool on a layer's emitter. They compose - a spell may
scatter its shots down the line and have each shot lay its own run.

### 10g. How a layer's life is composed: the window, the tail and the drop

Filed from `spell_player` implementation comments (wave-2 sweep, 2026-09-28).

- **Only the FIRST repeating stage is held.** A second would be a competing sequencer, and the layer list
  already exists for composing several things.
- **A hold is rounded UP to whole cycles**, at load for an authored hold and on arrival for a wire-supplied
  one, so the closing stage always takes over from the top of a loop rather than part-way through a frame
  and the time-based total can never disagree with the frame-based walk (`effects/spell-player-internals.md`
  12a).
- **A layer's total life = the window (or the stage plan) + the authored tail (`hold_last_ms`), floored at
  the fall.** The tail happens AFTER the window has played out, so it extends the life rather than competing
  with it, and it is added BEFORE the fall floor so a layer that both falls and holds gets its hold on top of
  the drop instead of the drop swallowing it. A falling impact lives at least as long as its drop: an
  instance whose window ends in mid-air would otherwise be retired before it reached the ground.
- **Past the window (or the plan) the last pose may still be owed, for two reasons.** A shard whose tumble
  runs out before it lands holds its last frame for the rest of the drop; an authored tail holds it for its
  own `hold_last_seconds`, measured from the END of the window rather than from the spawn (which is why the
  window's length is added back). Clamped to the final frame rather than cycled, so a hold can never read as
  a stutter. On the staged path the walk has already subtracted every stage's length, so the leftover is
  already "how far past the end we are" and compares against the hold directly.
- **The drop is constant acceleration on its own clock**, as 10f says, and this is the 1999 behaviour it
  reproduces: the 1999 ice shard held still for its first seven frames and then fell with a velocity that
  gained 4 every tick - a brief hang that turns into a plummet. Timing the drop on its own clock (not across
  the flight) means ice falls at the same rate whether it lands two tiles away or twelve.
