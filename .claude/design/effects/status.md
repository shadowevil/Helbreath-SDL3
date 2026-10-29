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
- **Q2, Q3 - RETIRED 2026-10-29 (HB-0773).** Q2 (effects with no source `case` labelled by look, `[?]` = "labelled by look, source use unconfirmed") stands as the catalog convention; exact magic bindings live in the spells plan. Q3 (the draft `effects.json` shape: single-sheet vs `layers`/sequence, `blend`, `anchor`, `frame_ms`, `source` provenance) was answered by building it: sect. 6 of `effects.md` is the schema as built.

## 9. Next build phases (RETIRED: all shipped in the two-layer form, 2026-10-06)

The pre-build list was: bake each effect pak, pack `effects.hba` (one logical effect per sheet, `frame_ms` from the original `m_dwFrameTime`), author `effects.json`, the spell-book preview (sect. 7), then the engine (motion primitives, blend modes, the spell-override merge). `stage/client/data/effects.hba` is packed and `effects.json` / `spells.json` are played by `effect_player` / `spell_player`; the `fx` recipe layer was never built. Its "pak_tool" bake step names a retired toolchain (`decisions/hba-archives.md`, pak-toolchain retirement). Kept note: `effect5` (Energy-Ball) is loaded specially in the original (not via `MakeEffectSpr`); the `MagicWand` paks belong to the item-art pipeline, not effects.

---
