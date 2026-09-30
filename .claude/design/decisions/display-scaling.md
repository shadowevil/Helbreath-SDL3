# display scaling, upscaling, and the graphics settings object (DECIDED 2026-06-15)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


How the true-640x480 logical view (see `rendering.md`) reaches modern displays.
Resolves the long-open "aspect-ratio policy deferred" item. SDL is 3.4.10 (vendored); every API
below was verified present in `external/sdl3/include/SDL3` - no GPU-backend switch, no custom
shaders. BUILT 2026-06-15 (verified by headless screenshots at the 2x default and a
fractional/letterbox scale; the Windows direct3d11 backend runs the PIXELART path crisply, so the
SDL issue #12836 OpenGL/Vulkan fallback does not bite here).

**Two-pass composite (the architecture).** Game code keeps drawing in the fixed 640x480 logical
space. Per frame: (1) the pixel-art WORLD draws into the existing offscreen target
(`begin/end_world_layer`, already built) at 640x480; (2) that target is magnified ONCE to the
window; (3) UI and TTF text draw AFTER, in a separate NATIVE-resolution pass, so glyphs are never
bitmap-upscaled. The world-vs-UI split this needs already exists in the draw order (`in_game_screen`
composites the world, then draws UI/text straight to the window). SDL keeps logical-presentation
state PER render target: the world target stays 1:1 640x480 (presentation off), the magnify happens
at the composite blit, and the magnify FILTER is the target texture's scale mode - logical
presentation (on the window) only governs the fit. Do NOT stack the existing sub-pixel-scroll LINEAR
composite under the magnify (that double-blurs).

**World upscaling = sharp-bilinear (DEFAULT), integer-perfect offered.** Sharp-bilinear
(integer-prescale with NEAREST, then one LINEAR pass to the exact window size) fills any resolution
with uniform, crisp pixels and only sub-texel-seam softening - no shimmer (plain nearest at
fractional scale) and no global blur (plain bilinear); deterministic across backends, shader-free.
SDL 3.4's one-call `SDL_SCALEMODE_PIXELART` is the same idea but can silently fall back to plain
LINEAR on some D3D11/GL/Vulkan backends (SDL issue #12836), so it is NOT the default - probe
`get_backend_name()` before trusting it. Integer-perfect (`INTEGER_SCALE` + NEAREST, true 1:1
pixels, letterbox bars) ships as a selectable option for purists. Rejected: plain nearest/bilinear
at fractional scale; reconstruction filters (xBRZ/hqx/Super-xBR/ScaleFX - they reinvent pixels,
against fidelity); CRT/scanline (out of scope - would need the GPU-backend shader path).

**Aspect policy = LETTERBOX (default) or STRETCH (toggleable - user directive).** 640x480 is 4:3;
letterbox preserves it (bars on 16:9/16:10, square pixels, UI where designed). A STRETCH option
("widescreen") fills the whole window and distorts pixels - offered because some players prefer
filling the screen over bars (accepted distortion, never the default). OVERSCAN was rejected (crops
edge tiles - unacceptable for a player-centered MMO view). Full-screen UI fills (e.g. the teleport
fade) cover the WHOLE window including any bars via a dedicated output-space fill (`fill_output`),
not the 640x480 logical rect.

**Window = a fixed-size window at the configured resolution (default 1280x960 = 2x native), NOT
freely resizable (user directive); Alt+Enter toggles borderless fullscreen.** The resolution changes
only through the settings, never by dragging the window. Mouse/event coordinates are mapped back into
the 640x480 logical space (`SDL_RenderCoordinatesFromWindow`) so hit-testing keeps working; the
font/text re-bake keys off the OUTPUT pixel size (`SDL_GetRenderOutputSize`), not the window size.

**Text: every face is TTF and stays crisp and 1:1.** The glyph atlas is RE-BAKED at the output pixel
height and `draw_text` multiplies the logical cursor/baseline by the device scale and rounds AFTER the
multiply; `measure_text`/`wrap_text`/centering stay in 640x480 logical units so layout and caret math
are untouched. Same-pixel drop-shadow offsets are scaled deliberately so a 1px shadow stays ~1px.
The fixed glyph atlas must grow with the bake size.

**SUPERSEDED (HB-0021):** this originally read "bitmap/sprite fonts upscale with the world", because
the decorative faces were pre-rendered sprite banks (medieval/outlined) that were fixed-resolution
pixel art and rode the world's nearest-neighbour look. They are gone. Their TrueType originals -
`avqest` (titles) and `black_chancery` (damage numbers) - are ordinary cache faces now, so the same
lettering is held to vector crispness like everything else.

**In-world text = crisp TTF in the native overlay, world-positioned (user choice).** Names, floating
combat numbers, chat, etc. are drawn in the native UI pass at the display's resolution, positioned by
running the entity's world tile through the camera->logical->native transform, so they are
razor-crisp and follow the entity. Consequence: this layer is always ON TOP of the world (it cannot
be occluded by world geometry); for the cases where occlusion IS wanted, a deferred depth/occlusion
"hacky" pass is acknowledged now and handled at implementation. The "draw it in the WORLD layer with
the sprite font to look authentically 1999" alternative is no longer available - see the superseded
note above; every face is a cache-baked TTF drawn in the native overlay.

**The graphics settings object (user directive).** All graphically-tunable settings live in ONE
client-side settings object (a `graphics_settings` plain-data struct), persisted in the client config
JSON (the project's config convention) and the SINGLE SOURCE OF TRUTH the window and renderer read
from and a future options/video menu writes to - like a professional game's graphics settings. It
holds at least: window mode (borderless-fullscreen / windowed / exclusive), output resolution (or
"use desktop"), vsync on/off, an fps cap (used when vsync is off), the upscaling filter
(sharp-bilinear / integer-perfect), and the aspect policy (letterbox); extensible for future options
(ui scale, brightness, effect toggles, ...). The 640x480 LOGICAL render size is a FIXED engine
constant, never a graphics setting - the object governs how that logical view is PRESENTED to the
physical display, never the logical size. The composition root (`application`) owns it, loads it at
boot, applies it to window+renderer, and re-applies on change (resize or a menu edit).

**Known implementation risks (catalogued for the build, from the investigation).** Per-target
logical-presentation ordering each frame; the once-per-frame event poll must see the window in the
logical (letterbox) state at conversion time or mouse mapping breaks; glyph-atlas resize on re-bake;
full-screen UI fills re-expressed in native units; reconciling the DEF_CLAUDE_TESTING
`set_render_scale` debug overview so two scale mechanisms never compound; future additive blends onto
the world target (use premultiplied alpha); and a 4K performance measurement on target hardware.

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **No presentation work while minimized (`application.cpp`, measured 2026-09-10).** A minimized
  window's drawable collapses to 0x0 (`m_window.is_minimized()` from the SDL event, the output-size check
  as backup where that lags a frame). Rebuilding the presentation against 0x0 crashed inside the NVIDIA
  driver (`nvoglv64.dll`, integer divide-by-zero, launched with `-WindowStyle Minimized`), so neither the
  reapply nor render/present runs without real area. `last_output_w/h` keep their last valid values while
  minimized, so restoring to the same size correctly reports no change. The fullscreen flag is watched
  beside the output size because leaving borderless fullscreen onto a windowed size that happens to match
  leaves the output identical while the presentation still needs rebuilding (it kept its letterbox bars);
  it also covers a backend reporting a stale output size for a frame after the swapchain changes.
- **"Windowed implies stretch" is enforced where it is consumed, not at load (`graphics_settings.cpp`).**
  A window is exactly its chosen resolution, so there is nothing to letterbox - but rewriting the stored
  aspect value at load destroyed the player's fullscreen letterbox pick the moment they ran windowed once.
  `sdl_renderer::apply_settings` applies the rule, so the preference survives a windowed session.
- **World text scale is relative to the DEFAULT zoom, not 1.0 (`graphics_settings.h`
  `world_text_scale`).** User, 2026-09-06: "What we had before we moved it to world zoom space was perfect.
  But what I did not like was that it stayed the same scale when I zoomed out." The ratio 1/zoom is 0.8 at
  the locked default of 1.25, so the day world text became world-scaled every label silently lost 20% of
  its size. Dividing the default zoom by the live one puts the 1.0x point on the zoom actually played at:
  the default renders at the pre-world-scaling size, zooming in enlarges, zooming out shrinks.
- **A modal activity/response overlay dims the WHOLE window, including any widescreen letterbox side
  strips, not just the 4:3 world view (2026-09-28 sweep of `overlay.cpp`).** The cover-fit backdrop behind
  the 4:3 view would otherwise show through the bars unveiled while the rest of the screen dims, so the dim
  fill uses output-space (`fill_output`, the same primitive full-window UI fades use) rather than the 640x480
  logical rect.
- **Action-bar scale is capped at 150% (`graphics_settings.h`, user's call 2026-09-08).** The bar is
  authored 640 logical px wide and scales about the window's bottom-centre, so above ~133% it is wider than
  the UI view at 16:9 (853/640 = 1.333) and everything anchored to its outer edges walks off screen -
  measured at 200%, the status-icon row's first slot laid out at logical x=-180, entirely outside the
  window. 150% keeps the overflow to what the edges can absorb. A stored 1.75/2.0 from an older
  `client.json` is clamped on load onto the 150% step. (Bug record: `.claude/design/bugs/0006`.)

## say bubbles and the world text scale (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **`say_bubble_text_scale` is 1.0 and does nothing, deliberately.** It was briefly 1.25 for "The chat
  bubble text needs to also increase by 25%" (user, 2026-09-06), but that 25% was never about the bubble:
  `world_text_scale` returned 1/zoom = 0.8 at the default, so every world label drew 20% under its authored
  size, and 1/0.8 = 1.25 exactly. Moving the reference point to the default zoom handed the 25% back to all
  of them at once.
- **`say_bubble_foot_offset` is the original's 65.** It went 65 -> 81 (x1.25) on 2026-09-06 for "the Y
  offset of the chat bubble needs to decrease by 25% (moving up)"; the bubble sat low for the same 0.8 reason,
  which pulled a 65 px lift down to 52 on screen. Fixed at the boundary, 65 world px draws as 65 at default.
- **`say_bubble_cast_yield_gap` replaced a separate cast foot offset** that was guessed three times in one
  day (95, then 48, then 60) and wrong each time, because the requirement was never a POSITION - it is a
  RELATIONSHIP to the cast name above the head.

## window creation and minimize (2026-09-29 pass, from `window.*` comments)

- **`SDL_WINDOW_HIGH_PIXEL_DENSITY` is set on purpose**: render at the display's true pixel density so a high-DPI or
  scaled desktop draws crisp at native pixels instead of the OS upscaling a low-res frame (blurry text and pixel art in
  windowed mode). The window's POINT size is unchanged; only the output PIXEL count grows, which the presentation, font
  baking and the agent bridge handle via the output size (`sdl_renderer::output_to_logical`). Real mouse input stays in
  window points. No `SDL_WINDOW_RESIZABLE`: the size changes only through the resolution setting (user directive).
- **The game owns the monitor in EXACTLY ONE case: exclusive fullscreen.** Only it sets a display mode (the chosen
  size, plus the chosen rate when the player picked one; 0 = Unlimited means "whatever the monitor already runs at"
  since there is no rate to request); the mode is set BEFORE entering fullscreen so SDL brings the monitor up in it
  rather than the desktop's then switching. Windowed and borderless pass a null mode (SDL's borderless-desktop
  fullscreen, which inherits the desktop) - which is why the OS keeps control of the panel there. Alt+Enter and
  minimize/restore are consumed in `window::poll_events` and never reach the game; auto-repeat is carried through from
  SDL's own held-key flag rather than re-derived with a timing guess.
- **A minimized launch crashed INSIDE `SDL_CreateRenderer`** (nvoglv64.dll, integer divide-by-zero; measured 2026-09-10
  and reproduced 2026-09-11 with the per-frame minimize guards already in place). `Start-Process -WindowStyle
  Minimized` can leave the window flagged minimized straight out of `SDL_CreateWindow`, before any event is pumped, and
  the renderer then claims it for the GPU swapchain against a 0x0 drawable before the app can check a size. So the window
  forces itself out of that state before the renderer exists. A real player never launches minimized; an agent that
  wants it hidden can minimize right after launch, which the per-frame path handles safely. (The per-frame guard is
  filed above under "No presentation work while minimized".)

## the user-facing scales, and how client.json is read and written (filed 2026-09-30, wave 3 batch w3c3)

_From `graphics_settings.*`, `game_settings.h`, `sound_settings.h` comments._

- **A slider's number is the USER value; what draws is that value times a REFERENCE factor**, because the art was baked
  at a size that is not the size that plays best. The action bar is baked a touch large, so "100%" draws at 0.95
  (`action_bar_scale_reference`); the dialog windows are baked larger than fits the 640x480 play area (they overflow
  it), so "100%" draws at 0.75, a clean uniform 25% reduction that keeps a 100% default reading correctly
  (`ui_scale_reference`); the cursor bake was twice as big as wanted, so "100%" draws at 0.5 and the slider runs 70-200%
  (`cursor_scale_reference`). All three are applied at render only, with no re-bake: the sanctioned exception to "resize
  art on the asset", because the USER drives each one live. The chat overlay rides the same `ui_scale` slider but takes its
  OWN reference of 1.0 (`chat_scale_reference`), since it has no baked art and every number is authored directly in logical
  px; say bubbles are outside all of this (they belong to a character in the world, like the HUD and the minimap).
- **The applied value resolves through ONE helper per surface** (`effective_ui_scale`, `effective_action_bar_scale`,
  `effective_chat_scale`, `effective_cursor_scale`), and the stored user value is clamped to the supported range first, so
  the dialog render, the cursor-to-window mapping and the floating drag icon cannot drift out of lockstep. The UI-scale and
  action-bar ceilings are 150%, not 200% (user, 2026-09-04 and 2026-09-08: the chat block with the picker open ran past the
  view; the bar walked its status row off screen - both above), and the action-bar ceiling also bounds the status icon
  sheet's bake (`art-derivations.md`), so moving that number invalidates the bake.
- **`client.json` is read tolerantly and written by read-modify-write.** Each loader (`graphics`, `game`, `audio` sections)
  never throws: a parse failure logs and falls back to defaults; only the graphics loader self-provisions a missing file
  (first-run creation has one owner). Every writer merges into its own section and keeps the others, and writes only the
  PERSISTED preferences: the session-only `DEF_CLAUDE_TESTING` view-state is never saved. A resolution, read or supplied by a
  test override, is clamped into the supported range (never below the 640x480 logical view, never absurdly large), so a
  hand-edited config can never produce a broken window.
- **A retired key is a one-way load fallback and is never written back**: `fps_cap` folds into `refresh_rate`, and
  `damage_numbers_sprite_font` into the decorative-script-face toggle (the toggle outlived the sprite font it was named for),
  so an old file keeps its player's choice; `light_screen_blend` (4.79) is ignored outright. A key nothing reads drops off
  the file on the next save, because the graphics object is written back whole rather than merged.
- **`refresh_rate` 0 means "let the display keep its current rate"**, both the default and the fallback when the adapter
  enumerates nothing for the chosen size; it only means anything in a fullscreen mode (a windowed client always runs at the
  desktop's rate). The Settings window's revert of a bad pick is `settings-window.md`.
