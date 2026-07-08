# sound system

Landed 2026-07-07. The client's data-driven, channel-based audio engine: OGG playback through
miniaudio, four mixer channels plus a master, positional world audio on the 1999 model, and a
Sound settings surface (in-game tab + front-end page). This doc is the working reference for
adding sounds and for the engine's design; the decision summary lives in `docs/decisions.md`.

## architecture (four layers)

| layer | files | role |
|---|---|---|
| engine | `projects/client/sound_manager.{h,cpp}`, `ogg_decode.{h,cpp}`, `audio_impl.cpp` | miniaudio `ma_engine` mixer behind a pimpl; stb_vorbis decodes each OGG fully to PCM in RAM on first use (clips cached; the 1999 client was fully resident the same way). Voices are `ma_audio_buffer` + `ma_sound` pairs with our own pan/volume math (miniaudio's 3D spatializer disabled). |
| manifest | `projects/client/sound_catalog.{h,cpp}` + `assets/client/data/sounds.json` / `music.json` | every playable sound is a declared entry behind a symbolic id; gameplay code never touches file paths. Loaded non-fatally at boot; `verify()` warns on missing files. |
| settings | `projects/client/sound_settings.{h,cpp}` + the Sound tab (`settings_dialog`) / Sound category (`settings_screen`) | master volume + a global master mute, plus 4 channel volumes (0..100) each with its own mute, persisted to client.json's `"audio"` section (read-modify-write, like graphics/game). Changes live-apply to playing voices and persist immediately. |
| triggers | screens / systems calling `ctx.audio` | `play(id)` / `play(id, world_x, world_y)` one-shots, `play_loop(id) -> voice_handle` + `stop(handle)` loops, `play_music(track_id)` / `stop_music()`, `play_ui_click()`. Unknown ids and a device-less machine are safe no-ops. |

Ownership + pump: `helbreath_game` owns the `sound_manager` (emplaced in `initialize()` once
`asset_root` is known, like the content cache) and exposes it as `screen_context.audio`;
`render()` pumps `update(real_dt)` once per frame (fades, positional refresh, voice reaping run
on wall-clock time, independent of the fixed sim step). The settings pair
(`persist_sound_settings` / `apply_audio_settings`) rides `screen_context` exactly like the
graphics/game pairs; `application` owns the config path, the game owns the engine.

## channels and mixing

- Channels: **ambiance, effect, music, ui** (`sound_channel`), plus a **master** gain above them.
  Every row - master included - has a volume slider AND a mute checkbox.
- **Master mute is the GLOBAL gate**: when on, the whole mix is silenced regardless of the
  per-channel volumes and mutes (which are retained, just inaudible until master unmutes). It is a
  top-level override, independent of the channel mutes.
- Effective voice gain = `(master_muted ? 0) * master_vol * channel_vol * (channel_muted ? 0) *
  sound.gain * positional * fades`, all linear (volume percent / 100). Recomputed for every live
  voice each frame, so settings changes are heard immediately.
- **Voice budget**: 32 concurrent voices (`voice_budget`), the ONLY hard limit (the 1999
  per-sound cap of 2 is deliberately not re-imposed). When full, the quietest non-looping voice
  is stolen (oldest breaks ties); loops are protected (their handles are owned by screens).
- **Cooldown**: per-sound `cooldown_ms` gates retriggers (the anti-spam guard).
- **Variations / pitch_jitter**: optional round-robin over `[path, variations...]` and a random
  pitch spread per trigger; both off unless the manifest opts in.
- `stop(handle)` fades the loop out over 0.25 s (matches the screen-fade feel), then frees it.

## positional model (ported from 1999)

Reference: `original/Client/Game.cpp` `CGame::PlaySound` (~20881) and its call sites (~5649):
distance = Chebyshev tile distance from the view center, `iVol = (vol-100)*20 - 200*dist`
millibels clamped to [-10000, 0] and SKIPPED below -2000; pan = 800 DirectSound units per tile.
Reproduced in modern units, same feel:

- listener = the camera center (world pixels), set each frame by `in_game_screen::update` and
  cleared in its destructor.
- attenuation = -2 dB per tile of Chebyshev distance (`10^(-dist/10)` linear): 1.0 at 0 tiles,
  0.316 at 5, 0.126 at 9, **dropped entirely at >= 10 tiles** (out-of-range one-shots are
  skipped at trigger, like the original; playing loops just go silent and keep tracking).
- pan = 0.08 of full pan per tile east/west of the listener, clamped to [-1, 1].
- `positional` defaults from the channel (effect/ambiance = true, ui/music = false); a per-sound
  key overrides (the menu ambiance is a flat ambiance bed). With no listener (menus), positional
  sounds play flat.

## manifest schema (snake_case keys; `//` comments allowed)

`assets/client/data/sounds.json` (`"sounds": [...]`): `id` + `channel` + `path` required;
optional `loop`, `gain`, `cooldown_ms`, `positional`, `variations`, `pitch_jitter` (all
documented in the file header). Paths are relative to `assets/client/sounds/`.
`assets/client/data/music.json` (`"tracks": [...]`): lean entries (`id` + `path`, channel music
and looping implied); paths relative to `assets/client/music/`. Both deploy to `run/client`
with the normal asset deploy.

Music playback: one looping track at a time through `play_music(track_id)`, 1.5 s crossfade on
change, `stop_music()` fades out. **Track selection (which track plays per map) is deferred** -
the player + manifest are live, the association comes in a later slice.

## adding a future sound = 3 steps

1. Drop the `.ogg` under `assets/client/sounds/` (or `music/` for a track).
2. Declare it in `sounds.json` (id, channel, path + any options) / `music.json`.
3. Call `ctx.audio.play("<id>")` (or `play_loop` / `play_music`) at the trigger seam - one line.
   The call is already safe to land BEFORE the asset: an undeclared id no-ops.

## trigger seams (wired now / mapped for later)

- **WIRED: main menu ambiance** - `main_menu_screen` ctor `play_loop("main_menu_ambiance")`,
  dtor `stop()` (RAII: entry/exit == construction/destruction; the stop fades out).
- **WIRED: the UI-click seam** - `sound_manager::play_ui_click()` plays the conventional
  `"ui_click"` id on the ui channel; `main_menu_screen::activate()` already calls it (harmless
  no-op until the asset is declared). Future widgets call the same helper.
- Attack swings -> `entity::start_action` (shared action state machine; client-side hook).
- Melee hits / damage -> the impact-resolve loop in `in_game_screen.cpp`.
- Death -> `start_action(dying)`.
- Rain / weather beds -> `weather_system` (looping ambiance voices via `play_loop`).
- Footsteps -> a frame-crossing detector in `entity::advance` (later; needs per-frame contact
  points).
- Music per map -> map metadata (the deferred track-selection slice) driving `play_music`.

## non-fatal + headless guarantees

Audio can never fail the boot: `ma_engine_init` failure logs a warning and the engine runs
SILENT (every play call no-ops) - the 1999 client disabled sound on init failure the same way.
`--no-audio` (DEF_CLAUDE_TESTING) skips device init outright for headless/CI runs; manifests
load via `static_cast<void>(...)` like the other optional data files. `HB_AUDIO_SELFTEST=1`
(DEF_CLAUDE_TESTING) logs a boot-time probe: decode of every cataloged sound, mixer/positional
math checks, a settings persistence round-trip against a scratch file, and a live
loop-start/stop pass when a device exists.

## deliberate deviations from 1999 (quirk-ledger style notes)

- Volume sliders map LINEARLY to gain (0 = silent); the original's `(vol-100)*20` millibel taper
  (where volume 0 still left 10% gain and relied on the cutoff to silence it) is not reproduced -
  the dB curve is kept only for DISTANCE, where the feel lives.
- No per-sound concurrency cap of 2; the global 32-voice budget + per-sound cooldowns replace it.
- Stop/track changes fade instead of hard-cutting.
