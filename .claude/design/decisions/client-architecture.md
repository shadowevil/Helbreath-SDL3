# client architecture (settled 2026-06-10)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Three layers, composed in a minimal entry point:

- **application** (`src/client/application.*`) â€” composition root and sole owner of the
  main loop: window, renderer, event routing, the fixed-timestep accumulator (sim steps at a
  fixed rate, render once per frame with interpolation alpha, catch-up capped to avoid the
  spiral of death). The agent-harness command pump now lives here (the `agent_bridge` poll, once
  per frame after render); the per-frame network pump is intended to as well, but today the network
  connection is still pumped from the in-world screen (to be lifted into the loop).
- **window** (`window.*`, `events.h`) â€” deliberately thin RAII wrapper over SDL3 (SDL *is*
  the platform abstraction; we do not abstract it twice). Translates SDL events into
  `hb::client::event` â€” nothing above this layer ever includes an SDL header. This
  translation seam is where the agent harness injects input and where logical-presentation
  coordinate mapping will land.
- **game** (`game.h` interface; `helbreath_game.*`) â€” the Helbreath class behind a base
  interface (`handle_event` / `update(fixed_dt)` / `render(renderer&, alpha)`); will host
  the screen state machine replacing the original's `DEF_GAMEMODE_*` dispatch. Injected into
  application by reference (composition over inheritance).
- **renderer** (`renderer.h` interface; `sdl_renderer.*`) â€” its own component, not part of
  window. The draw vocabulary grows from the rendering analysis (each original draw op gets
  an interface method); game code never touches SDL.

**Screen fade rule (user, 2026-06-10)**: every screen transition fades quickly in and out
(standard: 0.25s black-overlay fade) unless a screen specifies its own timing â€” the splash
screen (fade in 0.45s, hold 0.7s, fade out 1.1s) is the first specified exception.

**main.cpp rule (user, firm)**: main.cpp is the entry point and nothing more â€” always one of
the smallest files (parse config, compose game + application, run, catch fatal). Entry-point
runtime extras may live there when genuinely required; all logic belongs in the layers.

## rationale filed from code (2026-09-29)

_Moved from source comments by the 2026-09-29 rationale pass._

- **CORRECTION to the fade rule above: the standard fade is now 0.10 s out + 0.10 s in = 0.20 s** per transition
  (`standard_screen_fade_seconds = 0.10` in `screen.h`), "tuned down from 0.25 to make map/menu transitions feel
  snappier". The 0.25 s figure in the rule above is the original value. A screen that choreographs its own entrance or
  exit (the splash) overrides both to its own timing.
- **The fixed simulation step is shared**: one source of truth for the loop (`application.cpp`) and the screens that
  sample sub-tick motion; a screen turns the frame interpolation factor into seconds with `interpolation_alpha *
  simulation_step_seconds`. The step is a placeholder cadence until the timing analysis pins the original's update
  rate.
- **Almost nothing loads before the splash, on purpose.** The game builds an ordered list of loading phases in
  `helbreath_game::initialize()`; each phase is a `lang.json` label id shown above the progress bar while a blocking
  asset load runs, one phase per readable beat. Splash/loading essentials load up front; the item catalog and atlases,
  static-map object art (PRELOADED once - `objects.pak` is one global, map-independent file, so entering a map or
  teleporting never decodes it), data JSON, content cache and sound all load here, under the bar rather than against a
  blank window. The effect lightmaps are baked here too: the bake scans every frame of every lit sheet and blurs it,
  which must run under the progress bar and not on map entry (`effects.md` 10c).
- **`screen_context` owns the shared holders** so heavy art loads once per process, not once per screen transition:
  the character compositor (body/hair/underwear paks), the creature/NPC compositor (`creature_renderer`, display_id to
  its pak, lazy cache) and the entity registry (a screen builds a remote creature with `make_entity(registry,
  display_id)` to get the right shared subclass). The application owns the window and the config file path, so a screen
  requests a resolution change or a settings save through callbacks and never touches file IO.
- **A screen pumps its socket at the full frame rate** (`service` is serviced once per rendered frame, decoupled from
  the fixed update step); only the in-world screen needs it.
- **The window's UI fill mode is per screen**: `fills_ui()` true for the in-game screen (HUD and minimap anchored to
  the window edges), false for menus and the front-end (classic centred 640x480); the screen manager drives the
  renderer's `set_ui_fill` from it each frame.


## screen manager, loading screen, direct boot (2026-09-29 pass)

- **`screen_manager`: one transition in flight.** Further `set_screen` requests are rejected (and logged) until the current
  one completes, and a swap already committed (fading out toward a pending successor) rejects too; but a screen may navigate
  away while still brightening (a fast server answers mid-fade), and brightness stays continuous instead of popping to
  full. `set_screen_forced<T>()` overrides a pending transition, reserved for specific scenarios (forced disconnect, fatal
  errors). Screens with zero fade durations transition instantly on their side. Screens are constructed with the shared
  context as their first argument (construction is entry, destruction is exit, RAII members own resources). A button's
  `activate()` may swap the screen and destroy the object, so state is reset BEFORE activating and a button activates only if
  released over the button it was pressed on. Every widget activation goes through one seam that plays the conventional
  `ui_click` (a harmless no-op until that asset is declared in `sounds.json`).
- **The loading screen** holds each phase's category label on screen for a minimum beat so a fast phase never flashes by
  unread; the label for the phase about to run is presented for one frame FIRST (the screen is never blank during the
  blocking load), then held, then the phase runs with its label up for the whole freeze, then the bar advances. The bar draws
  at its ACTUAL pixel size (never scaled - it is the moving progress bar), centred on `ui_width()`, a fixed margin above the
  bottom; the red fill is cropped to its coloured pixels in the recipe (crop origin 35,10), so it is seated at the well's
  offset inside the empty frame (the art is baked at 75%, so 0.75 x (35,10) ~= (26,8)) and width-clipped to progress,
  revealing red from its first pixel with no dead zone. The bottom darkening is stretched across the FULL window width in
  output space so it matches the widescreen backdrop. All text is from `lang.json`.
- **Direct boot.** `--start-screen <name>` bypasses the splash -> loading flow that normally runs the bulk asset load, so every
  phase runs synchronously first (except when heading to the loading screen itself, which runs them).
- **Phase contents.** Data-driven JSON (item display catalog, per-map lighting environments, the creature/npc
  display_id->pak registry, the sound/music manifests, the persisted content cache) is non-fatal except the item catalog.
  `data/light_emitters.json` is no longer read: placed lamps were deleted with the rest of the bespoke emitters
  (`plans/partial/lighting-rework.md` 1a) and will return as field contributors. What PLAYS each sound is kept apart from the
  catalog so a binding edit never touches the registry, and is small enough to load whole here. **The effect-lightmap bake
  belongs on the loading screen and nowhere else (user; `effects.md` 10c, lighting plan 10a):** it walks every frame of every
  lit sheet, thresholds each pixel and blurs the result eight times, so it must run under the progress bar rather than on map
  entry or on the first cast of a fight. Final readiness checks that catalog frames and model paks resolve against the atlas and
  that manifest-declared sound ids exist in the archives. The compositors load their art lazily on first draw; the entity
  registry stays empty until the loading screen fills it.
- **The version stamp is drawn in OUTPUT space**, hugging the WINDOW's bottom-left corner, not the centred 4:3 view's: the menu
  keeps the classic view (`fills_ui()` false), so on a widescreen window the view is pillarboxed and a stamp pinned inside it
  would float in from the true edge. Its margin is in logical units and scaled with everything else (coding standards sect.
  15), and the run draws at `logical_scale()`. The menu footer and the loading screen carry the canonical version
  (`.claude/docs/versioning/version_display.md`) because the window title also carries it but is invisible in fullscreen, and a
  DEV or TEST build must never be mistakable for a production one. Process-constant, so formatted once.
- **The game cursor draws in output space** so it follows the mouse across the WHOLE window: in widescreen the world fills past
  the 4:3 view and the UI mouse position is clamped to that view, so a 4:3 draw would pin the cursor at the edge
  (`cursor_overlay_rect` re-derives the true position from the live mouse, falling back to the clamped logical position only if
  the output cannot be queried). The cursor art is HD-baked and drawn at the user's `cursor_scale` (a sanctioned runtime
  draw-scale); its top-left tracks the mouse, matching the original anchor. The grab hand centre-anchors so it does not jump
  between frames of different size - the fingers close about a fixed point.
- **Audio is pumped once per rendered frame on real elapsed time** (music crossfades, stop fades, positional pan/attenuation
  against the listener, finished-voice reaping): fades and tracking are wall-clock, independent of the fixed sim step and any
  capture-time stepping. Sound-device init is NON-FATAL (a device-less machine runs silent, the 1999 behaviour); the volumes apply
  immediately (catalog-independent) and the manifests + catalog verify load later on the loading screen.
- **The menu's ambiance bed belongs to the sound manager, not the screen**, so the menu music keeps playing seamlessly
  through login and character select and only ends on world entry; starting it is a no-op if the bed is already that track
  (navigating back to the menu never restarts it).


## session, lang and login-request plumbing (2026-09-29 pass)

- **`server_request` owns the connection lifecycle every networked front-end screen shares** (background connect, buffered send,
  per-frame pump and flush, the shared silence timeout in `shared/net/timing.h`), evaluated in one place so ordering and timeout
  semantics cannot drift between screens; screens keep only their typed response handling and overlay strings. **Received messages
  are ALWAYS delivered before liveness is judged**: a response arriving on the same tick as a failure or the timeout still wins. It is
  the one-shot helper with an idle auto-close; `world_connection` is the persistent counterpart that stays open for the whole in-world
  session (connect once, pump every frame; destroying the owning screen closes it). The login server lives on loopback during
  development.
- **`client_session` is what the client knows between screens**: the credentials it re-authenticates requests with (the original login
  server was stateless the same way) and the latest character list. The server clock is stored as its unix time at the last sync plus
  the local steady time then, so the client extrapolates a live ticking value; `server_ping_ms` is the last round trip.
- **`lang.json` is one universal map of string ids**, each holding per-locale variants (`enUS` the default and only locale), read
  with comments ignored because it is hand-authored and groups several hundred ids under `//` section headings (matching the other
  authored data files). Lookup uses transparent hashing so `get()` takes a `string_view` without allocating a key - it runs many times
  per rendered frame. Client graphics settings come from `client.json` in the working directory, self-provisioned on first run, and the
  path is retained so in-game changes persist back.
