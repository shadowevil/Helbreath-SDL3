# the effects.json schema: base sheets + composed choreography (section 6)

_Split out of `design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "design/effects.md 10c" still resolves - here. Index: `design/effects.md`._

## 6. `effects.json` schema - two layers: base sheets + composed choreography

Goal: describe an effect's **motion/mechanics as DATA** so we can build "spawn at the caster, travel to the
target tile, then explode" without coding movement per spell. The movement is a small set of engine
**motion primitives** (coded once); every usable effect is a data **recipe** that references base effects.
Two layers:

**Layer 1 - base effect sheets** (`effect.<name>`): one baked sheet + how it plays. `kind` records its
intrinsic motion role (how the piece naturally wants to move), which the composer uses.

```json
"effect.bolt_impact":   { "sheet": "sprites/effects/bolt_impact",   "frames": 15, "frame_ms": 55, "blend": "add", "kind": "burst" },
"effect.magic_missile": { "sheet": "sprites/effects/magic_missile", "frames": 32, "frame_ms": 40, "blend": "add", "loop": true, "kind": "projectile" }
```

- `kind`: `projectile` (meant to travel) | `burst` (impact / one-shot at a point) | `overhead` (over an
  entity) | `ground` (flat on a tile) | `aura` (loops on/follows an entity).
- `blend`: `add` | `blend`.
- `frame_ms`: the per-frame delay, authored to **match the original's `m_dwFrameTime`** for that effect
  (the 1999 client uses ONE uniform delay per effect, observed ~10-90 ms) - normally a single value; a
  per-frame array is allowed if an effect ever needs non-uniform timing.
- Optional: `loop`, `source` (pak/sprite provenance, for auditing).

**Layer 2 - composed effects** (`fx.<name>`): a **sequence of phases**, each = a base effect + a **motion
primitive** + timing. This is what gameplay triggers; the engine runs the phases, so a new spell effect is
authored, not coded. Your example, verbatim:

```json
"fx.magic_missile": {
  "phases": [
    { "effect": "effect.magic_missile", "motion": "travel",    "from": "caster", "to": "target", "speed_px_ms": 0.6 },
    { "effect": "effect.bolt_impact",   "motion": "at_target" }
  ]
}
```

**Motion primitives** (engine-provided, referenced by data - coded ONCE):
- `at_caster` - play at the caster.
- `at_target` - play at the target tile (impact / burst).
- `travel` - spawn at `from`, move to `to` over `speed`/`duration`, then end (hands off to the next phase).
- `overhead` - play above an entity (gold, confusion).
- `on_ground` - play flat on a tile (aura, footprints).
- `follow` - track an entity for the duration (buff aura).

Phases can also **overlap** (a `layers` form) for composites drawn together, e.g. Mass-Fire-Strike =
`effect.mass_fire_strike` + `effect.mass_fire_strike_nova` at the same point and time.

So: **base sheets = the art**, **composed `fx.<name>` = the choreography**. Gameplay triggers `fx.*`; the
catalog's `kind` per base effect tells the composer how each piece naturally moves. (This is also why the
catalog records each effect's likely motion role - see the `kind`/notes per row.)

**Layer 3 - spell overrides.** An `fx.<name>` recipe is a reusable DEFAULT. A magic spell definition (later,
in the magic system) references an `fx` and may **override / tweak** any parameter without redefining it -
`speed`, `scale`, `tint`/color, `frame_ms`, `blend`, phase timing, or even swap a phase's base effect. So
one `fx.fireball` serves a small Fire Bolt and a giant Great Fireball through per-spell tweaks.

```json
"spell.great_fireball": {
  "fx": "fx.fireball",
  "override": { "speed": 0.8, "scale": 1.6, "phases": { "impact": { "tint": [255, 170, 110] } } }
}
```

Design implication: every effect/phase parameter is data and **overridable at invocation** - the engine
plays an `fx` with a merged parameter set (recipe defaults <- spell overrides). Base effects and `fx`
stay generic and reusable; the spell definition is where the per-spell tweaks live.
