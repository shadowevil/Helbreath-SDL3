# rendering & engine direction

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


- Original client: **800Ã—600Ã—16 display, 640Ã—480 native game view** centered via
  `SCREENX 80` / `SCREENY 60` (GlobalDef.h) â€” offsets baked into scattered coordinate literals.
  **New client: true 640Ã—480 window**, origin (0,0); all ported coordinates normalized
  (offsets stripped). Analysis must catalog view-space vs map-space vs dialog-space coords.
- Upscale-to-any-window (the old SFML render-texture approach): DECIDED 2026-06-15 - a two-pass
  composite (the 640x480 world magnified sharp-bilinear, letterboxed, with crisp native-resolution
  TTF drawn on top) with all tunables in a graphics-settings object; aspect policy resolved to
  letterbox. See `display-scaling.md`.
- **Main loop**: fixed-timestep accumulator; non-blocking network reads (currently pumped by the
  in-world screen, to be lifted into the loop); present is the only blocking point. Rendering
  must never starve simulation/networking.
- **Movement interpolation**: logic stays tile-true; rendering interpolates between sim states.
  Animation frame quantization vs smoothing = A/B once visible.
- **Map drawing**: GPU tile atlas, batched draws, visible-region culling (~25Ã—19 tiles).
- HUD geometry: original bottom interface panel top edge = y 547 (800Ã—600 space); shadows clip
  against it (Sprite.cpp hardcodes 799/547). New client clips shadows at the HUD top edge;
  note original allowed ~7px grace below the 480-view bottom â€” ledger item.

### engine transparency/blend semantics (extracted from original source)

- **Colorkey is per-sheet = the sheet's first pixel** (`Sprite.cpp:80`, `m_wColorKey = *wp`).
  Keys vary: black, teal (0,64,64), green (0,255,0), orange (255,132,66)...
- `PutTransSprite25/50/70[_NoColorKey]` = **saturating additive blend**:
  `dst = clamp(dst + src*strength)` (DXC_ddraw.cpp `_CalcMaxValue` method 1, strength
  0.25/0.5/0.7/1.0). Black self-keys under additive math â†’ soft edges for free.
- Also present: true 50/50 mix (`method 2` / `Trans2` tables) and **subtractive** fade
  (`_CalcMinValue`: `dst - src` floored at 0). These will map to SDL3 blend modes
  (ADD + alpha-mod 64/128/179 reproduces 25/50/70 exactly; custom compose for subtract) â€” the
  renderer currently exposes only alpha blend; additive draws are not yet implemented.

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **Frame pacing uses an absolute deadline grid (`application.cpp`).** Advancing a fixed deadline keeps the
  average frame interval exactly 1/cap. A relative sleep of the remainder re-adds the OS timer's oversleep
  every frame, which dragged the real rate a few FPS under the requested cap.
- **One render-rate setting: `refresh_rate` (`graphics_settings.cpp`).** The FPS cap and the refresh rate
  were the same knob under two names. The retired `fps_cap` key is a one-way load-time fallback, read only
  when `refresh_rate` is absent and never written back. Keeping it as a stored member re-saved a legacy cap
  on every write and re-applied it on every load, so "Unlimited" could never stick.
