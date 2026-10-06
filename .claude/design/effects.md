# Game effects - catalog & pipeline (design)

Status: **Catalog COMPLETE** - every effect pak identified + labelled (section 5 core line, 5b batch 1, 5c
batch 2). ~135 effect sprites across 17 paks; the two `MagicWand` paks are weapon item art (excluded).
Next phases: bake -> pack `effects.hba` (semantic labels, one-effect-per-sheet, splits applied) -> author
`effects.json` (base blocks + `fx` recipes) -> spell-book preview dialog -> engine. This is a living doc.
**(2026-10-06: those phases have shipped in the TWO-layer form - `stage/client/data/effects.hba` is packed and
`effects.json` + `spells.json` are played by `effect_player` / `spell_player`; the `fx` recipe layer was never
built. Section 6 is the schema as built; sections 7 and 9 still read as the pre-build plan.)**

**Focus of this catalog:** *identify and label the effects* - for each, capture (1) **what it is**
(visual identity), (2) **what the original used it for** (a hint from the source, not an exact binding),
and (3) **how it blended into the world** (blend mode + any grow/fade behavior). We are NOT wiring
magic spells here; the point is that when we later build a magic effect we reach for a correctly-labelled
asset instead of guessing. Exact magic-number -> effect bindings are deferred to the magic system.

**This file is the INDEX.** The document was split into `.claude/design/effects/` so one lookup costs one
section instead of all of them. **Section numbers are unchanged** - a citation like
`.claude/design/effects.md 10c` or `section 10d` resolves to the file below that carries that number.

**Editing `effects.json` or `spells.json`?** Read [`effects/schema.md`](effects/schema.md) first,
then [`effects/staged.md`](effects/staged.md) if the effect has stages, a tile pattern or authored
pivots, and [`effects/effect-light.md`](effects/effect-light.md) if it emits light. This is still
the only spec for that schema. Sprite pivots as an ASSET concern are
[`.claude/docs/assets.md`](../docs/assets.md) section 3.

- **sections 1-4: goal, pipeline, naming, blend modes** - how an original `.pak` becomes an
  `effects.hba` sheet, the one-effect-per-sheet rule, and the 1999 draw call -> our blend intent
  mapping. Read before baking or renaming a sheet.
  -> [`effects/pipeline.md`](effects/pipeline.md)
- **section 5: catalog, phase 1** - `EFFECT` / `EFFECT2` / `EFFECT3`, effect ids 0-18: what each
  sprite is, what the original used it for, how it blended. Read when picking an asset.
  -> [`effects/catalog-phase1.md`](effects/catalog-phase1.md)
- **section 5b: catalog, phase 2 batch 1** - `effect4`, `effect6`, `Effect7`, `Effect8` (ids 19-23,
  40-44, 45-56, 57-65): the worm-bite attack, the buff/spell-effect pak, buff circles and shields.
  -> [`effects/catalog-phase2-batch1.md`](effects/catalog-phase2-batch1.md)
- **section 5c: catalog, phase 2 batch 2** - the remaining paks (`CruEffect1`, `effect9`,
  `effect10`, `Effect11`, `effect11s`, `Effect12`, `Effect13`, `yseffect2/3/4`) plus the batch-2
  composites, splits and special cases.
  -> [`effects/catalog-phase2-batch2.md`](effects/catalog-phase2-batch2.md)
- **section 6: the `effects.json` schema** - the two layers (base sheets + composed choreography),
  every key, and how a spell layer references an effect. **Read before editing the data.**
  -> [`effects/schema.md`](effects/schema.md)
- **sections 7-9: the spell-book preview, open questions, next build phases** - the dev preview
  dialog that plays a baked effect, and what is still undecided.
  -> [`effects/status.md`](effects/status.md)
- **section 10 (with 10a-10g): staged effects** - an effect with a beginning, a middle that holds
  and an end: one instance per tile, impacts that wait with no projectile, **tile patterns that
  rotate with the cast (10c)**, re-aiming whole shots vs patterning one impact (10d), re-authoring a
  stripped pivot (10e), falling out of the sky (10f), and how a layer's life is composed from window,
  tail and drop (10g). Read before authoring a multi-stage or patterned effect.
  -> [`effects/staged.md`](effects/staged.md)
- **section 10c: EFFECT LIGHT, the agreed design** - one knob and a boolean (user, 2026-07-29): what
  an effect's `light` block means today and how the bake derives level, colour and reach; 10c-i is
  what shipped (bake vs draw-time glow, procedural lightning) and 10c-ii the wiring rules (derived
  height, tiers, where a lit sprite draws). Read before touching effect lighting. **Note the numbering collision: section 10 also has a `10c` (tile
  patterns, above). Source comments citing ".claude/design/effects.md 10c" mean THIS one.**
  -> [`effects/effect-light.md`](effects/effect-light.md)
- **sections 11 + 11a: RETIRED effect lights, and the findings that outlived them** - the
  implementation is gone (2026-07-28); the MEASUREMENTS on the shipped art are kept on purpose as
  the starting point for the next attempt. Read only when re-implementing effect lights.
  -> [`effects/retired-lights.md`](effects/retired-lights.md)
- **section 11b: RETIRED per-effect light settings** - the eleven effects that had been converted,
  as a re-authoring starting point, not a specification.
  -> [`effects/retired-light-settings.md`](effects/retired-light-settings.md)
- **section 12 (12a-12i): `effect_player` / `spell_player` internals** - the rules the code comments
  used to carry: one function owns one fact (current frame, shadow flag, playback), instance handles,
  loader guards, the authored-value ceilings table, the wire path (beat timing, end burst, server
  footprint), sound plumbing, client ground-field cells, bridge readouts and gotchas. Read before
  changing how either player resolves a frame, a duration, a lookup or an authored number. NEW: the
  pre-split doc had no section 12, so no old citation points here.
  -> [`effects/spell-player-internals.md`](effects/spell-player-internals.md)
