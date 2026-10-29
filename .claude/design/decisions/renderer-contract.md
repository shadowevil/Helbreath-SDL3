# the renderer contract - blends, layers, presentation and backend rationale (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Read before adding a `renderer` method,
a blend mode, or a light/overlay layer, and before touching `sdl_renderer.cpp`'s backend or vsync code.
Filed 2026-09-29 from the comments the wave-2 short-comments pass removed from `renderer.h` and
`sdl_renderer.cpp`. The lighting design itself is `plans/partial/lighting-rework.md` (state) and
`plans/partial/lighting-rework-design.md` (rationale); this file keeps only the renderer-side contract and
the incidents behind it. The D3D12-vs-Vulkan finding and the validation-layer cost (~600 fps down to ~100,
user report) are filed in `lighting-rework.md`, not repeated here._

_Size assessment (2026-09-29, documentation_standards sect. 1): KEPT WHOLE for now - the light-layer, depth-stamp and backend sections presuppose each other. Natural split if it grows: `renderer-contract/{blends-and-light-layers,depth-stamp,presentation,backend-and-vsync}.md` under this index._

## blend vocabulary (`tint_blend`)

- **`alpha`, `additive`, `subtractive` are the three values every status draw model is built from**
  (`status_overlays.h`): a flat wash is one alpha pass, Berserk's self-composite one additive pass, and a
  `replace` model's signed per-channel offset is one additive pass (channels pushed UP) plus one subtractive
  pass (channels pulled DOWN). Carried as a value so a caller several layers up chooses without every
  intermediate growing another entry point.
- **Subtractive is the only blend that darkens WITHOUT colouring.** 1999's frozen body pulls red down some 50
  steps and adds nothing anywhere. It needs a custom blend composed at run time; a backend that cannot compose
  it draws NOTHING for that pass and warns once. It never falls back to alpha-over: a dark colour laid ON the
  sprite is a different look from light taken OUT of it, not a degraded version of it.
- **`draw_tinted_scaled_max` (lighten) and `..._screen` are DORMANT ON PURPOSE.** No caller today: every live
  light pool draws additively. The Graphics toggle meant to choose between them (`light_screen_blend`) read
  nothing on the draw path and was removed (`plans/partial/spells.md` 4.79). They stay as the accumulation models the
  lighting field may yet merge with - a missing caller is not a licence to delete them. Both ignore blend
  factors and source alpha, so the source arrives fully formed: falloff in the texture RGB, intensity
  pre-scaled into the tint RGB (`tint.a` ignored), i.e. the PREMULTIPLIED glow, never the alpha-falloff one.
  Screen (`a + b - a*b`) is bounded at full by construction and commutative/associative, so overlap result is
  independent of draw order: equal half-intensity sources read 1.5x for two, 1.75x for three, 1.88x for four.
- **The additive quad exists because alpha can never out-run the background**: a lightning channel drawn
  alpha-blended reads washed-out grey at night; adding lets overlapping passes accumulate to a white core.
- **Rectangle hit tests are inclusive on all edges**, matching the original's hit-box tests that the screen
  hit rects were calibrated against.

## the light layers (must nest inside `begin/end_world_layer`)

- **Nothing is lit for free.** The light layer clears BLACK AND OPAQUE and composites MULTIPLICATIVELY (`world *
  light`), so darkness scales the scene's own colours and can never wash the art out. An emitterless frame is
  black and daylight is the sun's fill reaching the top of the range, not the absence of a light pass - that is
  what makes the sun occludable (you cannot occlude a clear colour). The alpha matters as much as the colour:
  `end`'s MUL takes `1 - srcA` as its destination factor and `end_light_merge`'s ADD carries `srcRGB * srcA`, so
  both are a pure multiply/add only while the buffer's alpha stays full; every blend that writes there leaves
  dstA alone for exactly that reason.
- **Order: the player's focus light is added AFTER the cloud pass** and never routed through a celestial fill:
  it is artificial and must not dim under an overcast. Moving it earlier would lose the player behind every
  cloud.
- **`add_light_fill` is a UNIFORM contribution across the whole buffer** - the sun's and moon's entire draw, and
  what the layer's old `ambient` clear parameter became (the one contributor that used to arrive as a clear,
  which is why it could never be occluded, masked or ordered). fill.a is IGNORED and the draw is made opaque
  (an exact 8-bit add needs srcA full); intensity is pre-scaled into RGB. The "ignored outside an active light
  layer" guard is mandatory, not defensive: after a failed begin an unguarded fill would land on the WORLD target
  and additively wash the entire scene. It is ignored inside a merge scope too, where the single ADD would smear
  it over every pixel merged. It covers the buffer rather than taking a rect because the buffer is view size PLUS
  the smooth-scroll margin the caller does not know - a rect would leave an unlit fringe that only shows once the
  composite shifts it into frame. (It is bounded by the viewport and scissored by any clip; it covers everything
  only because a render target's own view carries no logical presentation. Keep it that way.)
- **The merge scope's black start is load-bearing, twice over.** Today (additive pools) it is what one lamp's
  shadows need: the lamp's pool draws into the scratch ALONE, the shadow mask multiplies that scratch, and `end`
  ADDs it back - so a lamp's shadow removes that lamp's light and nothing else, where the same mask drawn straight
  into the layer would darken the sky term and every other pool. (Until 2026-09-10 the comment claimed pools
  screen/max-merge on a live path; they do not.) If a merge blend comes back the trap is: screening n pools onto
  a COLOURED destination D gives `L_c = D_c + (1 - D_c) * (1 - prod_i(1 - p_ic))`, a per-channel gain of
  `(1 - D_c)`. Against the moon fill `{56, 68, 100}` those gains are 0.780 / 0.733 / 0.608, so every pool comes
  out dimmer AND warm-biased; per-channel max hue-shifts the falloff ring the same way. The layer's own black
  start does not rescue it (celestial fills and cloud shadows are already in the layer). Removing the scratch is a
  behaviour change, not a cleanup.
- **The shadow mask is a WHITE-cleared scratch multiplied over the light at end** (white is an exact no-op).
  It exists because a shadow drawn straight into the light layer darkens whatever a pixel contains, including
  the CASTER, whose own band is anchored at its contact row and so overlaps its feet (user report: "an entity or
  object's own shadow overlays itself"). Bands collected here first let the sprites be stamped back to white
  (`shadow_caster::draw_silhouette`) before the mask lands - the only way to say "not here" without a depth
  buffer. It composites onto whatever was the target when it opened: inside the layer it removes SKY light,
  inside a merge scope only the pool being merged.
- **The second (over-exposure) layer removes the multiply ceiling.** `world * light` with light in [0,1] can
  only bring a pixel UP TO its painted colour; accumulating harder does not help (the buffer clamps at white and
  white is the identity). That ceiling is why a lightning strike could not flash, a fireball could not blow out,
  and a glowing effect had to be blitted into the light buffer just to stop the night dimming it. The second
  buffer is cleared black, accumulated additively and ADDed onto the finished lit frame. **The split is derived,
  never authored**: a contributor computes one scalar `amount`; the part at or below 1.0 belongs to the multiply
  layer and only the EXCESS comes here, so nothing gains a bloom knob. **Fills never come here** (an over-exposed
  full-view fill is a white frame). It draws inside the world layer so the UI is untouched, and is deliberately
  NOT shadow-masked: a bright burst fills the shadows it crosses instead of showing dark bands inside its glow.
- **The depth stamp gives "in front of / behind" without a depth buffer.** The light layer composites once over a
  finished frame, so it cannot know whether a pixel is in front of or behind a light - a character between camera
  and lamp was lit as though from the front. The stamp is DERIVED: the world pass already sorts by (tile_y,
  tile_x), so each sprite stamps its own footprint carrying its own sort row and a light compares against it.
  Ground is not stamped (its row is a pure function of pixel and camera origin), so the buffer clears to ALPHA
  ZERO = "no sprite, use the ground". It is SAMPLED by the compare shader, never composited.
- **Walk-behind (HB-0341, 2026-10-04): large objects stamp a row per tile column, and a second stamp holds only them.**
  A large type's silhouette is stamped whole through a column shader that picks the row by the pixel's x (a 64-entry
  per-draw array), so the art is never cut. A separate OCCLUDER stamp, written only by large objects before anything
  reads it, exists because the depth stamp is painter-ordered: a character sorted after a building overwrites the
  building's value at its own pixels, so a test against it always passes. Characters draw, and stamp, through a test
  shader that discards where the occluder holds a nearer row. Both stamps share one `begin_stamp`/`end_stamp` path
  (`stamp_target m_depth` / `m_occluder`, same failure rules as below), and a recreate drops the state that reads the
  stamp first. Buildings still SORT on their anchor row; the set-back-column case is HB-0344.
- **See-through bubble (HB-0342, 2026-10-04): occluders fade per pixel inside a rounded box; the trigger is CPU alpha,
  not the stamp.** The box is the union of the local player's textured draws (`begin_draw_bounds`), and the fade is an ellipse
  centred on it whose core passes through the box corners (half-extents x sqrt 2), faded whole to core + 32 art px and
  eased out by smoothstep over a further 48 px feather (tunable; peak alpha change 0.019 per art px), so nothing
  steps at either end (user tuning: oval,
  the fade starts at 32 px); one fixed strength, no setting (user ruling). Only objects
  that can hide the player go through `bubble_fade` (drawn after the player, or large with a nearer column); fills never
  do, since the shader samples t0. The trigger samples resident object alpha over the body mask: a stamp readback stalls
  the GPU every frame and holds only large objects. The walk-behind shader's two trailing float4 lines carry the same
  bubble: a hidden pixel inside it shows faint, or whole when the art over it is itself faded, so nothing fades twice;
  the depth stamp keeps the plain discard. Uniforms upload once per `set_bubble`, before the state's first use in the
  frame, so later binds cost no flush. Off, drawing exactly as before, when `bubble_available()` is false (latched).
- **`begin_depth_stamp` returns bool and is `[[nodiscard]]` because a caller stamped anyway and corrupted the
  frame.** Every failure exit (no world layer, target cannot be created, bind fails) leaves the PREVIOUS target
  live, so stamping regardless paints the encoded row silhouettes onto the VISIBLE FRAME - row-coded colour
  bleeding through the scene's sprites - instead of light that merely stops being occluded. `end_depth_stamp` is
  safe to call unconditionally (no-op unless a scope is open).
- **`depth_lit_available` answers "can this backend deliver the compare at all", not "did begin succeed".** On
  SDL_GPU's D3D12 `begin_depth_lit` SUCCEEDS AND DELIVERS NOTHING: shader, sampler and render state create
  cleanly and SDL fails only at pipeline creation, per draw, dropping the draw and returning success from
  everything a caller can check. The symptom is a night with no lamp pools, no effect glow and no fireflies and
  nothing in the log. So the capability is reported from what is knowable up front (a GPU device exists, and
  which driver) - a NAME MATCH on the one driver measured to behave so. True therefore means "nothing KNOWN to
  swallow the draws is in the way", never a guarantee; a second bad driver answers true until someone is bitten.
  A readback test draw at startup would promise more but pays a stall to pre-empt one driver's bug - a worse
  trade than a name. It is a backend question, not per-frame: skipping stamps on a false per-frame answer would
  mean a stamp never got produced and the path could never come back. False -> the pre-shader path, which is the
  right degradation for a feature that only ever REMOVES light (the frame is over-lit, not unlit).
- **The debug viewer (`debug_blit_depth`, now; once `draw_depth_debug`) exists because a buffer whose whole job is to
  hold a number nobody sees can be wrong for a week.** Its legend "red = row, green = column" (here once, and still
  in the `renderer.h` comment) is stale: the stamp is red = whole tile row (biased against the view origin), green =
  the FRACTION of a row, alpha = coverage, transparent = ground (`lighting-rework-design.md` 1c, "as built").
- **The probe shader (`set_shader_probe`) answers "does the custom-shader chain work end to end" by LOOKING** (it
  tints hard green), so per-pixel lighting starts from a proven pipeline rather than a hopeful one. Its blob is
  DXIL-only, so on the default Vulkan backend it reports "no embedded blob matches", and nothing calls it today
  (`lighting-rework.md`, gotcha 3): it is a bring-up tool, not a live check.

## presentation and input mapping

- **Screenshot clicks map from OUTPUT pixels, not window points.** A screenshot is captured at the render output
  resolution, so a pixel read off it is an output pixel; `window_to_logical` takes window points and is wrong
  whenever the two differ (high-DPI, display scaling, some fullscreen paths). `output_to_logical` maps through the
  output size + logical presentation rect, correct under letterboxing too; the agent bridge routes
  screenshot-derived clicks through it. `window_size()` (points) is exposed for the bridge's coordinate
  diagnostic so the output-vs-window relationship is observable.
- **A stretched world needs its own mouse mapping.** UI-logical to world-logical is an identity unless the aspect
  is stretch - then the world fills the whole output while the UI stays letterboxed, so a world click must be
  re-projected to land on the right tile. The world coordinate system itself is unchanged.
- **The mouse cursor draws inside a `begin_overlay` scope in OUTPUT pixels** so it can track the mouse across the
  widescreen world-fill side strips outside the 4:3 letterbox. Its rect is the unclamped mouse position with the
  sprite scaled by user scale and the UI's logical-to-output scale, so it keeps the on-screen size it has over the
  4:3 view.
- **The UI logical view is 480 tall always** - the presentation scales to fit and widens, never heightens
  (`ui_height()` exists so callers do not restate 480). The screen manager sets fill vs centred-640 from the
  active screen each frame.
- **The filter changes only how the world is SAMPLED, never the presentation geometry.** Previously the integer
  filter forced the UI into an integer-scaled, centred, letterboxed box while the stretched world filled the
  window, so the action bar, minimap and FPS sat inset from the window edges they anchor to. (Windowed-implies-
  stretch is enforced at the consumer, filed in `display-scaling.md`.)
- **Refresh rates are rounded and deduped**: the driver reports fractional rates (59.951 for a nominal 60), and
  two modes differing only past the decimal point are one choice to a player. Empty means "leave it to the
  driver".
- **The world layer is oversized by a 2 px margin** so the sub-pixel composite shift (always < 1 px) never
  exposes an unfilled edge - it covers the [0,1) shift plus the linear sampler's 1 px reach. UI must draw after
  `end_world_layer`, straight to the window, never inside the layer or it softens.
- **Textures are NEAREST by default (pixel art); `smooth=true` is for full-screen UI backgrounds** drawn
  scale-to-fill, so a higher-res source up/downscales smoothly instead of aliasing. `snap=true` on the scaled tinted
  blit edge-snaps to whole WINDOW pixels (the seam-free rounding the 1:1 blitters use) for HD-baked sliced chrome
  whose dense atlas pieces sample into design-sized dests; the default keeps the sub-pixel placement text and
  stretched fills want.
- **The circular clip exists because SDL has only a rectangular scissor**: it captures the draws between
  push/pop to an off-screen target, multiplies the alpha by a circle mask inscribed in `bounds`, and composites
  back (HUD portrait ring, future party frames). If the target cannot be created it falls back to a plain
  rectangular clip - the corners show, nothing is lost. Not nestable.

## backend selection and vsync (`sdl_renderer.cpp`)

- **We ASK for the GPU-backed renderer, for capability not speed**: it is the only backend that publishes an
  `SDL_GPUDevice`, without which there is no `SDL_GPURenderState`, no fragment shader, no per-pixel lighting.
  Nothing is traded: probed here, `gpu` and the D3D11 default both support render targets and all three custom
  blend modes; only `gpu` reports shader support (`log_backend_capabilities` prints both, so it is checkable).
  The Vulkan preference is set as a DEFAULT, not a command (an existing `SDL_GPU_DRIVER` still overrides, so
  `direct3d12` works as a trial). If Vulkan is missing (old driver, some VMs, remote desktop) the gpu renderer
  fails to create and the fallback picks a working backend: identical scene, only the shader is lost.
  `HB_RENDER_DRIVER=direct3d11` puts the old pick back; an empty value hands the choice to SDL.
- **Every backend claims to be a renderer; they do not all support the same things.** The client's needs are
  exactly what varies, so they are probed at startup and logged - the alternative is noticing three maps in that
  the lighting looks wrong. The OFFSCREEN video driver selects the SOFTWARE renderer, so a headless capture tests
  a different backend from the one a player runs. Blend support is only reported when a mode is applied to
  something, hence a scratch texture. The shader blob is chosen from what the device accepts
  (`sdl_renderer::choose_shader_blob`); a device with no matching row renders without custom shaders, which is a
  capability report, not an error, and supporting another format is a row in the table, not a branch (next
  bullet). A shader's sampler count must match its declarations exactly or creation fails.
- **Compiled shaders live in code** (`light_shaders.h`; user rule 2026-07-29). SDL takes precompiled bytecode, not
  source, so each shader is a table of `(format, bytes)` rows with its HLSL source and build commands beside it as
  strings: nothing to ship or load, and no second file to drift from the binary. Bytecode is per API (D3D12 DXIL,
  Vulkan SPIR-V, Metal MSL) but ONE HLSL source compiles to all three, so there is no preprocessor branch and no
  per-OS build. **As built (2026-09-30):** `light_depth_blobs` lists SPIR-V FIRST (the preferred Vulkan backend's
  format; only one row can ever match a device) and keeps a DXIL row for the day SDL_GPU's D3D12 can build the
  pipeline (`lighting-rework.md`, "THE BACKEND MOVED TO VULKAN"); only `light_probe_blobs` is DXIL-only. No MSL row
  yet. The earlier "only DXIL is compiled in" (here, and in the header) was the toolchain gap before SPIR-V landed.
- **Shader build commands** (`dxil_build_command`, `spirv_build_command` in `light_shaders.h`). DXIL comes from the
  Windows SDK's `dxc` (`dxc -T ps_6_0 -E main -Fo out.dxil in.hlsl`). That build has NO SPIR-V codegen ("SPIR-V
  CodeGen not available"); SPIR-V needs the VULKAN SDK's `dxc`, with SDL_shadercross's flags:
  `-spirv -fspv-flatten-resource-arrays -fspv-preserve-bindings -fspv-preserve-interface`. **Those flags are the
  right ones**: without them the bindings SDL_GPU expects are not what comes out. Verify any regenerated blob with
  `spirv-dis`: fragment textures land in DESCRIPTOR SET 2, each sampler sharing its texture's binding (the
  combined-image-sampler form SDL binds), and uniform buffers in SET 3. The embedded `light_depth_spirv` was decoded
  on 2026-09-30 and matches: light texture + sampler set 2 binding 0, depth texture + sampler set 2 binding 1,
  `light_params` set 3 binding 1. The other SPIR-V line the header once carried (`-spirv -fvk-use-dx-layout`,
  written with the probe) was never used for a shipped blob - the probe has no SPIR-V row - and is not the
  recipe; the code keeps one SPIR-V command.
- **SDL_GPU's fragment-shader binding convention** (what the HLSL declares; the SPIR-V above is its set form):
  textures `t[n]` and samplers `s[n]` in `space2`, uniforms `b[n]` in `space3`. SDL's own renderer holds texture 0
  for the sprite being drawn, so anything bound through `SDL_GPURenderStateCreateInfo::sampler_bindings` follows
  from `t1`. **Fragment uniform slot 0 is SDL's** (its colour scale and texture type, pushed on every draw), so a
  custom state must use slot 1: a shader that also used 0 read SDL's constants as its own parameters, which
  silently produced garbage texel coordinates and killed every light it touched (`lighting-rework.md` gotcha 1).
  The vertex stage is SDL's too, so the interpolants are whatever its renderer emits: clip position, a per-vertex
  colour (where colour-mod and alpha arrive) and one texture coordinate - the fragment input struct mirrors that.
- **SDL's own log stays routed into ours** - a message printed to a log nobody collects is no message.
- **Vsync on a GPU backend is a swapchain PRESENT MODE, not a flag.** Measured on the D3D12 device:
  `SDL_SetRenderVSync` returns true and reads back the value it was given while the swapchain keeps presenting on
  vblank, so the frame rate stayed pinned to the refresh rate with vsync off and the cap uncapped, and nothing
  reported a problem (SDL "cheerfully reports the value you asked for"). The swapchain supported IMMEDIATE and
  MAILBOX; it was never told to use one. So the renderer reads the value BACK (logging only a mismatch), sets the
  present mode itself, and reports what the swapchain can do. **IMMEDIATE, not MAILBOX, for off**: uncapped means
  uncapped, MAILBOX still paces to the display. VSYNC is the one mode a swapchain must always support, so a
  fallback only ever happens for the uncapped case - and then the cap is real rather than silent. On D3D12
  IMMEDIATE additionally needs a tearing-capable swapchain, so support is not guaranteed.

## sdl_renderer internals worth remembering

- **Fonts bake at the LARGER of the two axis scale ratios** (from the on-window content rect), so neither axis is
  under-sampled: for letterbox/integer the ratios are equal; for STRETCH on a non-4:3 output the larger axis is
  1:1 crisp and the smaller is downsampled (still crisp, not soft).
- **World magnify filter**: anti-aliasing on -> LINEAR (the softened look); otherwise PIXELART (SDL sharp-bilinear),
  sharp at any scale. Both honour the sub-pixel offset, so the scroll never needs snapping. The backend line logs
  the API under the backend ("gpu (direct3d12)") because it matters as much as the backend.
- **The resolution list is CURATED, not the adapter enumeration.** A raw enumeration is too long, full of oddities
  nobody wants (1176x664, 1280x600), and collapses to one entry on a remote session. It offers the standard sizes
  in the three shapes the game is laid out for - 4:3 (authentic), 16:9, ultrawide (21:9, 32:9) - plus 16:10 (the one
  other shape common on laptops), capped at the DESKTOP size (a window larger than the desktop cannot be seen; not
  the largest fullscreen mode, since windowed is the common case). The native 640x480 and the desktop's exact size
  are always reachable.
- **The render-rate list is curated too** (film cadence up to the fastest panels) and UNIONED with what the display
  reports, so an unusual panel is covered. It is the GAME's render rate, not a display mode: rendering at 240 on a
  60 Hz panel is a legitimate ask and the OS owns the panel's own rate, so the monitor does not bound it. 0
  (uncapped) is added by the caller as the first option.
- **Mouse mapping.** Clamp to the last valid pixel index (0..dim-1), never the dimension, so a far-edge click cannot
  yield an out-of-range logical coordinate; the UI view is `ui_width()` wide, so it spans the whole window when the UI
  fills. A failed coordinate call (effectively unreachable) is logged and falls back to the clamped raw window
  position - never masked as a valid coordinate. UI and world now share the same fit (both fill under stretch, both
  letterbox otherwise), so the world mouse mapping is a pure WIDTH RATIO (`ui_width / 640`), an identity on a 4:3
  window; the vertical is 1:1 and the camera zoom is applied downstream of it.
- **Flush before every presentation change** (incident). Queued draws were recorded against the CURRENT
  presentation. D3D11 applied a change immediately and forgave the omission; the GPU backend BATCHES and records
  draws against whatever presentation is live when they are SUBMITTED, not issued. Without the flush a full-window
  overlay came out letterboxed and centred instead of covering the output - which is how it surfaced (screen
  transitions, right after the backend switch). The world composite is bracketed by flushes for the same reason (the
  world texture could take the UI mapping and land at the wrong size); output-space draws are submitted while output
  space still applies, and the presentation is restored immediately after.
- **The cursor is sized by the UI letterbox scale** (content height / logical height), not the raw output scale, so it
  stays the size it would be over the 4:3 interface; the live mouse goes window points -> output pixels (high-DPI).
- **Teardown order.** The depth shader's GPU objects are destroyed before the renderer that owns their device: the
  render state is renderer-scoped, the shader and sampler belong to the device. The probe's shader + state were once
  MISSED when that block was extended for the depth trio, so a Debug session that enabled the probe leaked both for
  the renderer's whole life and they outlived the device.
- **A depth-compare state must not cross a frame boundary.** Nothing leaks one today, but only because no early
  return, `continue` or exception sits between the two calls in the emitter loop - a property of code others
  maintain, not a guarantee. A state left bound applies its fragment shader to EVERY later draw (next frame's world,
  pools and the entire UI). The guard is on the flag rather than an unconditional clear, because
  `SDL_SetGPURenderState` is unsupported on every backend but `gpu` and would set an SDL error string every frame.
- **World layer composite.** Remember the requested view size so `end_world_layer` knows the world is zoomed out and
  composites at its own presentation size. The target is drawn on the floored integer grid; one blit both scales it
  (via the target's scale mode) and applies the smooth-scroll shift up-left by the sub-pixel remainder. The world
  presents at its OWN view size in the WORLD aspect - this is how the aspect setting reaches ONLY the world and
  avoids a lossy downscale through the 640x480 bottleneck at far zoom - then the UI presentation (always
  aspect-correct) is restored so the HUD and next frame's mouse mapping are undistorted, even at near zoom where a
  stretched world fills the output behind the 4:3 HUD.
- **Light-layer guards.** Composite only a buffer this frame's begin actually redirected into and cleared (a failed
  begin would otherwise MUL a stale or never-cleared buffer over the world); the same for the over-exposure buffer
  (stale highlights would be ADDed). The full-fill guard buys PARITY with the existing degradation (a failed begin
  already sends cloud shadows, pools and halos onto the world target - local glows over a scene), not a new safety
  net: an unguarded full-view ADD of the sun would wash the whole frame white. ADD is (SRC_ALPHA, ONE) on colour and
  (ZERO, ONE) on alpha, so a fully opaque draw adds the exact 8-bit level and leaves dstA alone. A clear ignores the
  viewport and clip while a fill honours both, so the fill reaches every pixel only because a render target carries
  its own view with no logical presentation and nothing in the layer sets a viewport or pushes a clip - a future
  clipped world pass would letterbox the sun without a word. A scope hands the blend mode back as NONE even though
  nothing would break today (the two unguarded draw-colour sites are `SDL_RenderClear`, which ignores it): a leaked
  blend mode only becomes a bug once someone adds an unrelated draw.
- **The over-exposure scope refuses illegal nesting**, like every sibling scope (it once did not). Its only legal
  position is directly inside the world layer AFTER `end_light_layer` put the multiply down. Opened inside the light
  layer, a merge or a mask, it used to move drawing off that scope's buffer without a word and hand it back to the
  world target, dropping the interrupted scope onto the wrong surface mid-pass. It records what to restore (like the
  depth stamp) rather than assuming the world target, so the restore is a fact rather than a hard-code.
- **The depth stamp's failure handling, in order of what bit.** (1) Every FAILURE exit leaves the caller's target as it
  found it, while the stamp that follows would draw a screenful of encoded silhouettes into whatever is bound - hence
  the bool. The lights always degraded correctly (`m_depth.valid` goes false on those paths and `begin_depth_lit`
  refuses on it); the frame did not. (2) The one failure exit that left `m_depth.valid` alone is now invalidated too:
  otherwise a frame that stamps, then a frame whose world target is gone, leaves the flag TRUE over a buffer
  describing the previous view and every light compares against stale depth. (3) The render state binds the depth
  texture, so a recreate leaves it pointing at a destroyed handle. The state is dropped FIRST, before the destroy,
  and HERE where the texture changes rather than re-derived per light (`begin_depth_lit` did two string-keyed SDL
  property lookups on every emitter). It used to be dropped LAST, below the create-failure early return, so a failed
  create took the texture and left the state holding a freed `SDL_GPUTexture` into the destructor - only the clause
  order of one null test stood between that and a use-after-free. A state can be rebuilt; a freed handle cannot be
  un-freed. (4) A bind that fails right after a recreate leaves a NON-NULL texture of undefined VRAM, which a null
  test passes; the compare would then read occlusion out of uninitialised memory (a fixed noise pattern shredding
  every occludable light) and never recover, since `m_depth.width/height` already match and the recreate branch never re-runs.
  `m_depth.valid` therefore means "may the compare trust the contents"; `m_depth.active` means "does this owe a
  restore". The scope is open from the BIND, not the clear, so a failed clear still reports success (the buffer is
  the live target and `end_depth_stamp` MUST run); it used to issue the clear unchecked with valid set true beneath it.
  (5) NEAREST is mandatory for this buffer: it holds an ENCODED NUMBER per pixel and a linear sample between two sort
  rows invents a row nothing was drawn at. It clears TRANSPARENT (= "no sprite, use the ground's row computed from the
  pixel position"); clearing to a colour would claim every pixel is a sprite.
- **Depth-stamp flush, and cost.** No flush after the stamp: one was added on the theory that SDL could not know the
  light pass was about to sample the texture it had just rendered to. That theory was wrong - the draws were being
  dropped by the D3D12 pipeline failure, not a resource state - and a forced per-frame flush is expensive enough to
  be felt (part of the ~600 fps to ~100 fps regression). SDL handles the transition; do not put it back without a
  measurement. `begin_depth_lit` runs once per emitter per frame and a night scene declares many (every lamp, every
  lit effect, up to six per tree for the fireflies), so everything below the state is built ONCE (device, shader,
  sampler, binding) and a warm call is a uniform upload plus a bind. The driver refusal sits below that warm return
  and is latched (`m_depth_shader_failed`), so it costs nothing per emitter; a resize drops the state and re-runs it,
  which is correct (the check is idempotent). "The buffer exists" is not "the buffer is usable": `m_depth.valid` is
  deliberately NOT latched into the failure flag because, unlike a backend limitation, it can clear itself - the next
  successful stamp sets it again. The capability line is ONE info log (a machine's capability, not a fault) because
  the alternative symptom is a night with no lamps and a silent log.
- **`end_depth_stamp` after a begin that returned false** leaves without touching the target: `m_depth.active` is set
  only where the bind succeeded, and `m_depth.return_to` is null on exactly those paths, which would have "restored"
  drawing to the window. The state is live from `begin_depth_lit` until `end_depth_lit`; `present()` sweeps it if that
  never comes, and the end clears unconditionally (SDL reads a null state as "use your own shaders").
- **Do not document a safety net that is not one.** `m_depth_state_texture` (the texture the state was built against,
  with a per-emitter mismatch test as the rebuild trigger) survived as a write with no reader, its header comment
  still advertising it as the live mechanism, after the trigger moved into `begin_depth_stamp`. Both were removed:
  a stale net documented as real is worse than none. The depth members sit OUTSIDE the testing guard, unlike the
  probe beside them: light blocked by what stands in front of it is a feature, and `begin/end_depth_lit` are
  unconditional virtuals, so guarding the members compiled Debug and broke Release outright. The GPU types are
  forward-declared in `sdl_renderer.h` (not `SDL_gpu.h`) so a header included everywhere does not drag SDL's GPU API
  in front of every translation unit that merely wants to draw.
- **Debug draw of the stamp uses straight alpha** so stamped footprints show over the world and unstamped ground stays
  visible - "did every sprite stamp?" is answerable at a glance.
- **A lamp's shadow that fell out of its merge scope is degraded, not corrupt**: the pool draws straight onto the
  light layer and the mask multiplies there too, so the shadow darkens the sky term and every other pool - shadows too
  broad, everything still present and readable.
- **Subtractive is `REV_SUBTRACT`, not `SUBTRACT`** (incident) - the names are the opposite way round from what they
  suggest: SDL defines `SUBTRACT` as `src - dst` and `REV_SUBTRACT` as `dst - src`. The wrong one INVERTS the sprite
  (a cold offset came out orange, a green one magenta) and, since a transparent source pixel contributes zero, wipes
  the whole blit rectangle to black around the art; both were on screen before the note existed. The SOURCE factor
  carries coverage and the DESTINATION factor is ONE, so a transparent source leaves `dst - 0`. When the backend cannot
  compose it, drawing NOTHING is deliberate: the texture would keep BLEND and stamp the tint OPAQUELY, a solid colour
  where the art was. A status that loses half its treatment still reads as that status; one that gains a flat
  silhouette reads as a rendering fault.
- **Max/screen fallbacks degrade to ADDITIVE.** A backend without MIN/MAX (or any) custom blends (the software
  renderer) fails the set and the texture keeps BLEND, which would stamp each pool opaquely over its neighbours; the
  fallback over-brightens instead of merging but nothing corrupts, and with a premultiplied source srcA is 1 so ADD
  carries the falloff through unchanged. The screen blend's ALPHA half is `SDL_BLENDMODE_ADD`'s (ZERO, ONE, ADD),
  leaving dstA untouched - not a detail, since the buffers are cleared opaque and both composites that read them back
  are only correct while alpha stays 255. `ONE_MINUS_DST_COLOR` must NOT be reused as the alpha factor: SDL takes its
  FOURTH component there, `1 - dstA`, so the blend would silently depend on the very clear alpha it must preserve.
- **Clip rects.** The stored clip is already transformed by the active UI-scale scope so `pop_clip` restores it
  exactly and it lines up with the scaled draws in a scaled dialog's scroll view. The clip is snapped OUTWARD, with
  the size derived from the two edges (incident): SDL's clip is an INTEGER in logical space, a grid coarser by
  `m_logical_scale` than the snapped window-pixel draw edges, so rounding to the NEAREST logical pixel moved the clip
  off the snapped edge and cut the outermost column of a tiled fill - the one column no neighbour covers, a visible
  seam (rounding size and position separately compounded it). A clip a pixel too generous is harmless (the tiling loop
  stops on its own band edge); a pixel too tight is a gap. Nested clips INTERSECT: a child can only restrict, so a
  tiled fill inside a scroll view (a slider's 9-slice rail) stays inside the viewport instead of bleeding over the
  footer drawn on top.
- **Sliced chrome snaps both edges to whole WINDOW pixels; text and panel fills scale smoothly.** At non-integer
  scales (2.5x for 1600x1200) a logical-integer edge lands on a fractional window pixel and seams; rounding
  `logical * scale` the same way for a piece's far edge and the next piece's near edge (the same source coordinate)
  makes pieces meet on a physical pixel at any scale. Snapping each glyph quad independently would round each glyph's
  bearing/advance differently and wobble the baseline per character, so text keeps one consistent baseline and even
  spacing (slightly soft but stable).
- **Circular clip cost (incident).** The capture target is the LOGICAL view (SDL applies logical presentation only to
  the window, so a texture target takes draws 1:1) and is composited LINEAR so the upscale keeps the rim smooth. The
  scope zeroes ONLY its own region with a BLENDMODE_NONE fill, not the whole target: `SDL_RenderClear` ignores viewport
  and clip, so it cleared the entire logical view to prepare a disc under a hundred pixels across. Unnoticed on D3D11;
  on the GPU backend it showed as a sharp frame-rate drop the moment any dialog with a portrait opened (cost is per
  scope, so barely worse with more dialogs). Anything left outside the region from an earlier frame is harmless: only
  the region is masked and composited back. The mask has a 1 px feather so the rim is clean, and an alpha-multiply blend
  (`result.a = dst.a * src.a`, rgb kept) so the mask trims alpha, never the captured colour.
- **Magnify filter selection**: NEAREST at exact integer scales (perfect, backend-independent) and for integer-perfect
  mode, PIXELART (sharp-bilinear) at fractional scales, applied to the world target on (re)create.

## scratch buffers stay separate

- **The shadow-mask scratch and the light-merge scratch are different buffers on purpose.** They clear to OPPOSITE ends (white vs
  black) and composite by OPPOSITE operations (MULTIPLY vs ADD); sharing one would make every future edit to either a hazard for the
  other. The world layer, light buffer, merge scratch, mask scratch, over-exposure buffer and depth stamp are each lazily created at
  the world target's size and re-created when the view size changes.

