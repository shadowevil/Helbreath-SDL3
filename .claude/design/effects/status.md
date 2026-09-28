# effects: the spell-book preview, open questions, next build phases (sections 7-9)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

## 7. Spell-book dialog (dev preview harness)

A first, dev-facing consumer so we can eyeball effects in-engine AND exercise the composition/motion system:
- Opened from the **action bar, frame 16** (`general.hba > sprites > ui_widgets > 01 > 16`).
- Lists both base `effect.<name>` sheets and composed `fx.<name>` recipes from `effects.json`.
- Click an entry -> **spell-casting cursor** state; the next world click **plays it at the clicked tile**:
  a base effect plays in place; a composed `fx.*` runs its full **choreography** - e.g. spawn at the
  player, travel to the clicked tile, then impact - then returns to normal (~5s cap).
- This is the natural test bed for the motion primitives, not the real spell UI (which arrives with magic).

## 8. Open questions

- **Q1 - RESOLVED.** `effect[6]` (blue ring) = `effect.bolt_impact`, the shared grow-then-fade **impact**
  for Energy Bolt / Lightning Arrow / Magic Missile; `effect[10]` (blue flame) = `effect.magic_missile`,
  the flying **projectile**. Source frame logic confirms the ring grows (f0-5) then RGB-fades (f6-14).
- **Q2 (naming of `[?]` rows).** Effects with no source `case` (orbs, fire columns, lightning, particles,
  arcane burst, tornado) are named by appearance for now. That's fine per the catalog's focus - identity +
  likely use + blend - and the exact magic binding is deferred. Kept as `[?]` = "labelled by look, source
  use unconfirmed."
- **Q3 (`effects.json` shape).** Does the draft schema (single-sheet vs `layers`/sequence for composites,
  `blend`, `anchor`, `frame_ms`, `source` provenance) look right before I commit to it across all effects?

## 9. Next build phases (catalog done)

The identification catalog (§5 / §5b / §5c) is complete. Remaining work, in order:

1. **Bake** each effect pak with the pak_tool (`--colorkey auto` only for effect4 + the Effect7 GM tag; the
   rest are clean black-bg).
2. **Pack `effects.hba`** with semantic `effect.<name>` labels, ONE logical effect per sheet - applying the
   splits flagged above (effect9's `case 6` set, EFFECT2's multi-sheet, CruEffect1 `meteor_strike`, ...) and
   pulling `frame_ms` per effect from the original `m_dwFrameTime`.
3. **Author `effects.json`** - base blocks (§6 layer 1) + `fx` recipes (layer 2) for the composites.
4. **Spell-book preview dialog** (§7) to eyeball each block / `fx` in-engine.
5. **Engine**: motion primitives + blend modes + the spell-override merge (§6 layer 3).

Note: `effect5` (Energy-Ball) is loaded specially in the original (not via `MakeEffectSpr`) - bake/catalog it
at the pack step. The `MagicWand` paks belong to the item-art pipeline, not effects.

---
