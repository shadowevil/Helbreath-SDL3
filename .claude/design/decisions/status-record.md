# the status presentation record (`statuses.json`) and its loader (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Rationale moved out of `status_overlays.h` and
`status_overlays.cpp` comments by the 2026-09-30 wave 3 sweep (batch w3c3, HB-0168). Spec: `plans/partial/spells.md` 4.43, 4.47,
4.50, 4.53, 4.76, 4.79, 4.80. What the record DRAWS (the four 1999 mechanisms, the two layers, the fade and the
ripple's clip bands, the aura sort) is `status-display.md`; this file is what a record IS and how the loader treats
it. Size assessment (documentation_standards sect. 1): KEPT WHOLE, about 9 KB; one reader, one data file._

## the record

- **The record carries what the server has no column for, and lives in `effects.hba` beside the art it describes.** A
  body treatment and an aura anchor are presentation, so the file sits with `effects.json` and `spells.json` and the
  aura sheet a record names, not in `general.hba`. Keyed on `status_effects.internal_name`, the key the localization
  strings already use (the client-side ruling and migration 0065: `plans/partial/spells.md` 4.47).
- **The aura anchor is AUTHORED, not measured.** Two auras' ink ranges can nest with no geometric tell apart - only what
  the status MEANS differs (a ring at the feet against a cloud over the head) - so no rule over the art could derive it.
  A status with no record is `ground`, so nothing that already worked moves. `casts_shadow` is authored the same way
  rather than implied by the model, so a future record can diverge either way from 1999's "invisible = no shadow".
- **`blend` names a DRAW MODEL, not a renderer blit mode.** `tint_blend` is the blit; the model is the recipe the entity
  path builds out of several blits. Five models: `alpha` and `additive` (legacy flat colours), `replace`, `composite`,
  `translucent`. `composite` guards itself: pushed too far, the re-drawn art saturates back into a silhouette.
- **What the colour channels mean depends on the model.** alpha/additive: a flat colour, alpha is strength. composite: a
  per-channel MULTIPLIER on the entity's own texels (255 = x1.0) with alpha as the added pass's intensity, so author the
  triple peaking at 255 and alpha alone means strength. replace: only alpha is read (the strength the offsets are scaled
  by). translucent: nothing, by design. Alpha 0 means "no colour laid on", which the draw path already reads as no
  overlay, so a record may author only an aura anchor.
- **The MODEL decides the layer, never the status name** (`status_body_layer`: `translucent` is the veil, every colour
  model a treatment). A name-keyed table is the exact fault the key audit exists to catch. **`priority` is a field, not
  file order**, so an insertion cannot silently re-rank the catalogue; it picks ONE winner within a layer because N flat
  colours averaged read as none of them, and ties go to server order. The veil never competes (structural, not priority).
- **Fades are authored with the colour** (user, 2026-09-06: tints should fade, not snap), because the right fade is part
  of the LOOK. Both floor at one frame, so "no fade" is not expressible and does not need to be. The defaults ramp OUT
  longer than IN (220 ms in, 380 ms out): a status arriving is an event and wants noticing, one ending is the absence of
  an event and should not draw the eye back to it.
- **The aura sheet has three inputs.** `display_id` from the server stays authoritative; `aura_effect` is an
  `effects.json` id (not a sheet path, so an additive alias on an existing sheet needs no new art) read only when that
  column is empty; `aura_tint` is a per-channel colour-mod, three channels and NO alpha because the sheet's own alpha
  still decides how solid the ring is. It exists so two statuses that correctly share one sheet still read apart
  (Absolute Magic Protection tints Magic Protection's ring, user 2026-09-08, rather than re-baking a second sheet). It is
  not `overlay`, which treats the entity's pixels rather than the ring at its feet.
- **A light rides the body treatment's fade, so it needs one**: a record with no treatment never wins either layer and
  its light would never shine. Berserk's was the only light authored when this was filed; the loader refuses one on a record with no
  treatment, at boot, rather than leaving a light that silently never appears. The pool is ROUND by default
  (`radius_y = radius`): a floor pool is foreshortened because the floor is seen at an angle, but a body stands up out of
  it, and a squashed pool would light the waist and leave the head dark. Why a light at all, and why the veil does not
  dim it: `plans/partial/lighting-rework-design.md` (a treated body that shines).
- **Only the veil ripples.** A ripple moves the rows of the body it is drawn on, so a treatment that rippled beneath a
  veil that also did would need two ripples composed on one body, a decision nobody has taken. The loader refuses it by
  name on any other model. The old alpha-shimmer keys (`shimmer_alpha`, `shimmer_ms`, `shimmer_beat`) are named at boot
  when a record still authors one: an author who writes one expects the body to pulse and would otherwise hunt for a
  draw fault that is not there.
- **`treats_body()` is ONE predicate** for the five ways a record can touch the entity's own pixels (colour, offset,
  translucency, ripple, shadow), because a call site that tested only colour would drop every `replace` and
  `translucent` record.

## the loader's policy (`status_overlays::load`)

- **A missing or malformed manifest is not fatal, but it is logged**: every status then draws no overlay, exactly as
  before the feature existed, and a catalogue that silently empties is a feature that looks unbuilt. Comments in the
  file are accepted (`ignore_comments`, matching `effects.json` and `spells.json`): it is hand-authored and wants
  explaining, and one stray `//` must not take the whole file down.
- **A typo is reported, never defaulted silently.** An unknown `aura_anchor` or `blend` spelling is named and keeps its
  default, because the wrong value still draws something and a status drawn by the wrong model looks like a bug in the
  model rather than a typo in the file.
- **Out of range is REPORTED AND DROPPED, never clamped** (`body_alpha`, the `replace` offsets, the light, static and
  ripple ranges): a number outside the range was not what the author was reaching for, and clamping 1000 to 255 would
  hide the typo behind exactly the value that looks deliberate. The key keeps its default. The bounds are the type's own
  where the type has one; the ripple's are where it means something (the reach floor is where a band first rounds to a
  whole-pixel shift at all, under half a pixel nothing ever leaves zero; the ceiling, 8 px, is about a fifth of a body's
  width, past which the rows tear apart rather than ripple); the static block's lengths are fractions of the body's
  height and its roughness bounds are the ones `spells.json`'s beam takes for the same knob.
- **Some keys are REQUIRED because a default would author something nobody asked for**: the overlay's alpha (a silent 255
  would flatten the entity to a solid cutout), the light's `tint` and `radius`, the ripple's `pixels`. A half-written
  colour is a typo rather than a choice and is called out; an absent optional key just leaves the default. A `replace`
  offset authored under another model is not an error either: the numbers are inert there and deleting them would lose a
  tuning someone wrote down.
- **`aura_effect` is taken as authored and NOT validated here.** The loader runs at boot with no renderer and no effect
  catalogue to ask, and the draw path already warns by name, once, for an effect id it cannot find
  (`in_game_screen::aura_art_of`); two checks for one fault would report a typo twice and fix it once.
- **A record that authors NOTHING is the one shape that is always a mistake**, and it is reported by status name rather
  than dropped quietly (a status with no visible treatment is otherwise indistinguishable from one whose entry was never
  read). The test is `treats_body()`, not `overlay.a`: a record that only makes the entity translucent still changes
  every pixel. An aura tint, an aura sheet, a non-ground anchor and a static block each COUNT as authoring something:
  without that a record that tints only a shared ring, names only its sheet, or crackles and nothing else would be
  reported empty and dropped, leaving the status with no aura and a warning blaming the author for correct data.
- **The load line prints the WHOLE record**, aura tint included; it is the only way to confirm from a running client that
  an authored value arrived (a record whose only content was an aura tint read as empty until the tint was printed). The
  ripple, the client-authored sheet, the light and the static print only when authored, so the line stays readable for
  the rest, and a record that was MEANT to carry one and lost it to a range warning or a typo in the KEY is visibly
  missing it at boot - the one fault neither the loader nor the draw path can otherwise see.
