# front-end screens - why the menu, login, account, character and exit pages are built the way they are (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Read before changing a front-end screen's layout, its
backdrop effects, the login -> character-select cache handshake, or the character-creation rules. Filed 2026-09-29 from the
comments the wave-2 short-comments pass removed from `*_screen.cpp/.h` (layout constants and per-line descriptions were
dropped as restating the code). The Settings screen is in `ui-window-system.md`; loading, screen manager and cursor are in
`client-architecture.md`; the bridge's widget reports are in `agent-test-harness.md`._

## the shared look

- **A 16:9 backdrop cover-fits the WHOLE window** (full image at 16:9, central 4:3 region at 4:3, a central band on ultrawide;
  see `cover_fit` in `asset-pipeline.md`), and the scene effects fill the whole window too: lantern glows, drifting dust,
  the bottom darkening and the menu's ground fog draw in OUTPUT space so they follow the widescreen scene rather than being
  pinned to the centred 4:3 region; the buttons return to the 4:3 view after `end_overlay`.
- **Lantern glows are located in SOURCE-IMAGE pixels** (the 1920x1080 art) and mapped through the cover fit each frame, so a
  glow stays on its lantern as the visible crop changes with resolution. The positions were estimated from the art - tweak
  if a glow sits off a flame. The main menu's torches (`backdrop_flame_style`'s own defaults: warm white-yellow, additive, size
  and brightness flickering like flame) are the reference the other screens dim from; login and settings run the glow 25%
  dimmer. Each flame has its own phase so two lanterns never flicker in lockstep, and the flicker is layered sines at
  incommensurate rates so it reads organic, never periodic.
- **Dust and fog scale with the window** (count by area ratio, mote and feature size by window size) so density and feature size
  read the same at any resolution: a 4:3 window matches the original look and wider windows simply show more of it. They rebuild
  when the output size changes (`m_fx_out_w`). Dust drifts right to left with a gentle swirl, kept faint so it is atmospheric
  only; the fog is tileable noise layers drifting along the bottom ~18% of the window, coarse near the ground and finer toward
  the back (depth), drawn after the darkening so the dense fog reads fully. The bottom darkening is stretched over the full
  window width and dropped by half its height (only its top half shows) so it sits low behind the buttons.
- **Panels are `content_box` panels whose title plate stretches to the title it carries**, so a long title is never clipped;
  kit L buttons are 74x17 and blit at NATIVE size (they do not stretch to the rect), so a rect narrower than the art lets it
  overflow into its neighbour and a wider one leaves the centred label off to the side.
- **The main menu's focus is sticky and follows the mouse**; arrow keys cycle it, Enter or a click activates, and a looping
  ambiance bed plays for the screen's lifetime (owned by the sound manager - see `client-architecture.md`).
- **The exit screen is the original's ONQUIT farewell** (`Game.cpp:25524+`) on a remastered backdrop with a darkened panel
  auto-sized around the farewell text (measured once at construction, since the text never changes); it closes the game
  automatically, or immediately on any key or click. The splash choreographs its own fades (fade in quickly, hold, fade out
  slightly slower - user spec; timings in `client-architecture.md`), so the standard screen fade is disabled for it.

## account and character creation

- **Field caps come from the wire format**: the text boxes physically cannot overfill it, and the character-creation steppers
  physically cannot build a character the server would reject - every stat sits in `[base, base + creation_points]` and the
  pool is the creation sum (`progression-and-stats.md`). Names are letters and digits only, rejected at the keyboard so invalid
  characters (unicode included) never travel the wire; the server re-validates everything and the send is optimistic.
- **Character creation starts NEUTRAL** (every stat at base, the full pool unspent): archetypes are optional buttons, not a
  mandatory pick, and clicking one fills the stats with its suggested spread (still editable). The presets are the
  cache-delivered ones (dev-authored in world.db, fetched during login); the built-in fallback set is used only when the login
  response carried none (world.db unavailable / cache miss). Fallback names are raw INTERNAL names shown as-is and mirror the
  `archetype_presets` seed (canonical stat order str, vit, dex, int, mag, spi, agi; each sums to 80). Button labels localize at
  render through the content cache (key `archetype.<internal>.name`), with the raw internal name as the key AND fallback until
  `loc_archetype` is delivered (`plans/partial/cache-system.md`). The buttons form a uniform GRID across the form panel's
  bottom band (as many fixed-width buttons per row as fit, wrapping to more rows, the bottom row aligned with Create/Cancel).
- **The redesigned page keeps the ORIGINAL form CONTENT positions** (`Game.cpp:23489-23656`); only the panels, steppers, value
  frames, text colours and button placement changed. The three semi-transparent darkened panels (form left, preview top-right,
  hint + actions bottom-right) mirror character select. The derived H/M/S values use the original level-1 formulas
  (`Game.cpp:23557-23565`) and are framed like the name input box. The live preview is a player entity turning to show every
  direction, rendered exactly as it will appear in game.
- **Stat studs**: LEFT is +, RIGHT is -, each inert at its bound. Every rect the widget report gives is the one `handle_event`
  tests (`rect::contains` is inclusive on all edges, so the stepper bands and their rects are the SAME box). A released left
  button must never leave a stepper stuck in its pressed art, even when a modal overlay swallows the event below it. The
  overlay is modal: while visible it consumes everything, and its dismiss callback navigates back to character select.

## login and the character-select handshake

- **Login never stalls on the cache.** After a successful login a second login-server request offers the hashes held for
  `archetype_presets` + `loc_archetype`; the server answers UNCHANGED or the fresh bytes. A cache answer, a failure and a
  timeout ALL funnel through the one `enter_character_select` point (the on-disk copy or the built-in fallback covers a miss).
  The loading overlay stays up while `update()` services the request (`m_fetching_cache` gates it). The remembered username
  lives in the client's base directory (the asset root); with it prefilled, focus starts on the password field so the player can
  type straight into it.

## character select

- **Diablo-2-LoD-style grid**: 3 columns x 2 rows (max 6) in a plain semi-transparent content-box panel (25% transparent so the
  ornate background shows through), with a standalone title plate above it, an account status panel below (empty until the
  server sends notices) and five action buttons along the bottom (the XL kit width fits the long labels). Each entry shows a
  standing paper doll facing south, DRESSED in its worn gear - each worn piece's display_id resolves to its on-character
  model and layers exactly as in-world (at south the cape hides BEHIND the body) - a bold white name and smaller grey level +
  map lines. The selected entry pulses an 8-slice glow and a hovered one shows a faint hint of it. The whole entry-set is inset
  from the panel border so it is not flush, and each entry hugs its doll with a few px of padding so equipped dolls do not
  bleed past the cell; the card dolls never fade (the corpse fade is an in-world thing).
- **The map line is the raw internal map id until a name is cached**, then localizes through `loc_map` (delivered in the login
  phase), mirroring the in-world map label. Two clicks on an entry within the double-click window enter the game; arrow-key
  navigation only lands on a filled slot.
- **A modal dialog dims the WHOLE window**, not just the 4:3 view, so the cover-fit backdrop does not show through the bars
  undimmed (same rule as the activity overlay, `display-scaling.md`). The two modal panels (delete confirm, change password)
  draw over the page and consume every event.

## backdrop and glow textures (`ui_effects.h`)

- **The one radial falloff (`falloff`) is shared** because it is baked into a texture AND evaluated on the CPU by the light
  field (`plans/partial/lighting-rework-design.md`); `plateau` is the fraction held at full strength before the taper (0 = a
  smudge with no edge, ~0.65 = a visible rim) and `power` shapes it (~3.0 long and faint for a field, ~1.6 firm for a beam).
  The cloud puff's radial profile is shared for the same reason: the baker paints it and the weather's coverage sampler
  evaluates it analytically to find a shaft's hole in the clouds (the drift incident that made sharing mandatory is in
  `shadows/sky-and-weather.md`). Puffs are soft nearly all the way through so overlapping puffs vary in density instead of each
  reading as its own disc.
- **A light shaft fades at BOTH ends**: one already at full strength where it enters the picture reads as a beam with a top
  edge, so it ramps in. A channel strip has an axis (alpha falls off across the width, constant along the length, concentrated
  with a narrow core and a steep low tail because lit air has no boundary), unlike the glow's disc; strips are built SMOOTH
  (linear) since they are stretched far past their own size. A projection cone is the radial falloff times an angular mask,
  baked facing +X and rotated by the caller; its `plateau`/`falloff_power` belong to the caller's tier and are never defaulted
  (`shadows/casting.md`). The PREMULTIPLIED glow (falloff in RGB) is for the light-merge blends only (`draw_tinted_scaled_screen`
  or `_max`), never the alpha-blended or additive draws, which expect the alpha-falloff `make_glow` (`renderer-contract.md`).
