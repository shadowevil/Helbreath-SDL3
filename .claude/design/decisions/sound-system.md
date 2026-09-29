# sound system (BUILT 2026-07-07, user-approved design)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Full design + the trigger-seam map in `working/reference/historical/docs/plans/sound-system.md`; this records the landed
architecture. The client sound engine is `sound_manager` (owned by `helbreath_game`, exposed as
`screen_context.audio`, pumped once per rendered frame on wall-clock time): miniaudio's `ma_engine`
mixes; **OGG (Vorbis) is the one audio format**, decoded whole to PCM in RAM by stb_vorbis on first
use (fully resident, like the 1999 WAVs; stb_vorbis compiles as its own C TU, miniaudio's
implementation lives alone in `audio_impl.cpp`). **Four channels - ambiance / effect / music / ui -
plus a master**: every sound declares its channel; effective gain = master-mute-gate * master *
channel * channel-mute * per-sound gain * positional * fades, all recomputed live so settings
changes are heard immediately. The **master mute is a GLOBAL gate** - when on it silences the whole
mix regardless of the per-channel volumes/mutes (retained, just inaudible until it unmutes).
Concurrency = a global **32-voice budget** with steal-quietest (loops protected) + per-sound
`cooldown_ms` + a **per-sound cap of 2 concurrent voices** (`max_voices_per_sound`). That cap is the
1999 client's, dropped when this mixer was built and REINSTATED 2026-08-02 (user) once spells exposed
what the global budget cannot catch: a volley fires its shots in one frame, so N bolts stack N copies
of one launch sound instantly. It is a different lever from `cooldown_ms` and both are needed - the
cooldown is a RATE limit that simultaneous shots defeat entirely, the cap bounds how many are audible
together. Loops are exempt (a bed is one voice, and the ambiance crossfade runs two passes of the same
id on purpose); optional round-robin
`variations` + `pitch_jitter` per sound. **Positional audio ports the 1999 model** (PlaySound
~Game.cpp:20881): listener = the camera center, Chebyshev tile distance, -2 dB per tile
(10^(-d/10)), dropped at >= 10 tiles, pan 0.08/tile - `positional` defaults true on effect/ambiance
and false on ui/music, per-sound overridable. **Everything is data**: `sounds.json` + `music.json`
(lean track list) under `stage/client/data/` map symbolic ids -> files (ids assigned at load,
item_catalog-style); undeclared ids and a device-less machine are safe NO-OPS, and `ma_engine` init
failure runs the game silent (non-fatal, the 1999 behavior). **Settings**: `sound_settings` (master volume + global master mute, plus
per-channel volume 0..100 + per-channel mute) persists to client.json's `"audio"` section via the
same read-modify-write as graphics/game, wired through `screen_context` as the
`persist_sound_settings` / `apply_audio_settings` pair; the Settings dialog gained a **Sound tab**
and the front-end settings page a **Sound category** - every row (master included) reads
[mute checkbox] [label] [volume slider], all aligned in one grid. **Music**: the player +
crossfade (1.5 s) + `play_music(track_id)` API are live; per-map track selection is DEFERRED. First
wired sounds: the looping **main-menu ambiance** (RAII on `main_menu_screen`, faded stop) and the
central **ui_click seam** (`play_ui_click()`, asset pending). Deviations recorded in the plan doc:
linear volume sliders (0 = silent) and fades instead of hard cuts. (The plan also recorded "no per-sound cap"; that deviation was REVERSED 2026-08-02 - the per-sound cap of 2 described above is live.)

## Spell sound bindings (`sounds.hba: data/spell_sounds.json`, spells.md 4.82)

Spell sounds are bound PER SPELL, each matching what the 1999 client played for that spell (the audit:
`working/.claude-working/spell_sounds_audit.md`, from `CGame::bAddNewEffect` / `bEffectFrameCounter`).
`spells.json` carries no sound keys; this file does.

- `notes` - documentation only; the loader ignores it.
- `spells[]` - one row per spell, keyed by `spell` (the display id). Every other key is optional (absent
  means silent) and names a sound id declared in `sounds.json`; a list takes its first entry with a
  warning, and an undeclared id warns. All of them are positional.

| Key | Fires |
|---|---|
| `launch` | Once per cast, at the caster, when the cast resolves (first beat only). |
| `shot_launch` | Once per shot as it leaves, at the caster: each shot of an authored volley and each beat of a resolve, delayed by that shot's own stagger or offset. Bound INSTEAD of `launch`; the loader warns if both name the same sound. |
| `burst_launch` | Once per shot of the climax (`end_burst`), at the caster, as each shot leaves. No shipped spell binds it since 2026-09-10: Blizzard moved to `launch`, and a climax's own effect instances are SILENT at their begin edge, so they raise no effect voice either. |
| `impact` | Once per shot, when its first non-beam impact layer begins, at that layer's ground point - so a strike sequence sounds landing by landing. Identical impact sounds from one cast that begin within 50 ms of each other (chained) play ONCE, so strikes landing together do not stack. At the per-sound cap a spell impact RESTARTS its oldest copy instead of being refused. Also once when a ground field is placed, at its first cell. |
| `field_loop` | One looping voice per ground field, from the first cell seen until the last cell goes, re-centred on the live cells. Exempt from the per-sound cap, the cooldown and the range skip. |

- `effects[]` - `{effect, sound}` pairs: the sound plays when any instance of that effect begins
  (projectile or impact) at its ground point, skipped for silent instances (field cells).

**Rulings carried by the bindings (4.82).** A launch sound takes volume AND pan from the caster (1999
attenuated it by distance to the target, which is not copied). The cast wind-up voice plays at natural
speed for every caster (the earlier stretch of the local caster's voice is gone). Loops skip the cooldown
and the out-of-range skip, and an out-of-range loop starts at zero gain. **The per-sound cap has two policies** (`voice_cap_policy`): every sound REFUSES a copy past its cap, except a
spell's `impact`, which restarts its oldest copy - 1999's own rule (`CSoundBuffer::GetIdleBuffer` held two
buffers and stopped and rewound one when both were busy, so every onset was heard). `max_voices` in
`sounds.json` is still the per-sound lever (`effect_craft_complete` authors 6 so Celebrating Light's six
bursts all sound).

## corrections and rationale filed from `sound_manager` / `sound_bindings` (2026-09-29 pass)

- **CORRECTION - positional range is no longer the 1999 fixed 10-tile cull.** The section above says the model was ported at -2 dB
  per tile and dropped at >= 10 tiles; the code now DEVIATES from the original, deliberately. 1999 attenuated a flat -2 dB per
  tile (-200 mB) of Chebyshev distance from the view centre and hard-culled at the -2000 mB cutoff, a constant that was not
  arbitrary: its 640x480 view was 20x15 tiles, so 10 tiles WAS the half-width. Our camera defaults to 1.25x (a 25x19 view,
  half-width 12.5), so the old constant culled creatures the player could plainly see. **The audible radius is now the VIEW's own
  half-extent, supplied per frame by the in-world screen, and the falloff is normalised across it**: a source at the edge of what
  you can see always lands at `edge_attenuation_db = 40` down whatever the zoom ("if you can see it you can hear it" at every
  zoom, growing when the player zooms out). That makes distance buy real quiet (the flat -2 dB/tile only reached -20 dB at the old
  cutoff, still plainly audible). The radius is carried slightly past the view because a source exactly at the edge would sit on the
  zero point and pop in and out as it drifts. Gain is 0 past the radius; a default radius is used until the in-world screen supplies
  one (menus, or a positional sound with no camera). Pan is unchanged: 800 of the +-10000 DirectSound range per tile = 0.08 of full
  pan per tile east/west. Spatialization is computed by the client (the 2D 1999 pan/attenuation model), never by miniaudio's 3D
  spatializer; every voice plays at its clip's NATURAL speed (only `pitch_jitter` resamples, a little either way per trigger - a
  caller-supplied rate that stretched the local caster's wind-up voice to its cast time was reversed by the user, `spells.md` 4.82).
- **The per-sound cap is counted per (sound id, EMITTER), and 2 is a DEFAULT** (`max_voices`, `default_max_voices_per_sound`; the
  reinstatement itself is recorded above, user 2026-08-02). Two incidents shaped it. (1) A flat 2 refused every THIRD step of a
  running character's own footfalls: they land every ~150 ms against a longer clip, so a sound that overlaps itself by design
  raises its own `max_voices` in `sounds.json` and nothing else loses the blare guard. (2) Counting by id alone let one nearby runner
  hold the entire footstep allowance for everybody, so no other player could be heard at all: the cap keeps ONE source from
  blaring, it is not a ration of a sound across the world. World sounds pass the emitting entity's object id; anything with no
  entity behind it (UI clicks, world events, a spell volley) shares ONE bucket (`no_sound_source`), which preserves the volley-blare
  guard the cap was built for. Thinning a crowded town stays the GLOBAL voice budget's job (`acquire_slot` steals the quietest, which
  drops the most distant footsteps first). `sound_refused` names the SOURCE as well as the sound (an id-only line could not tell "my
  own footsteps are being dropped" from "someone else is eating the budget"), and the per-sound refusal reports two reasons because
  it is counted per (id, emitter): with a real emitter it is that source hitting its own allowance, with none it is the sound's own.
- **`restart_oldest` is a RELEASE, not a fade**: the original stopped and rewound its buffer outright (`CSoundBuffer::GetIdleBuffer`
  held two DirectSound buffers and stopped and rewound the other when both were busy), and a fade would leave the cut copy sounding
  under its replacement, one copy past the cap - the stack the cap exists to prevent. The victim's `sound_stop` reason is recorded
  only when nobody asked for the stop. A spell's impacts landing one after another depend on this.
- **A loop skips three guards a one-shot passes**: the cap and the cooldown exist to stop ONE trigger stacking copies of itself, and
  a loop is a single voice held by its starter (the fire crackle's cooldown would otherwise refuse a second ground field lit within
  three seconds of the first); the out-of-range skip suits a one-shot that is over before anyone could walk into earshot, whereas a
  ground field streamed in past the edge of hearing would stay silent for its whole life, so a positional loop starts at ZERO gain
  and comes up as the listener approaches (the original skipped out-of-range sounds entirely). A moving loop (a ground field's voice
  sits at the centre of the cells still burning) is repositioned with `move_voice`. Ambiance crossfades run two passes of the SAME id
  on purpose, which the cap would otherwise refuse.
- **Voice handles carry a generation** (slot index + 1 in the low bits so 0 stays "no voice", generation above): a released or
  stolen slot bumps its generation, so a stale handle harmlessly no-ops and can never reach whatever landed in the slot next. The
  global budget steals the quietest NON-looping voice (oldest wins a tie); loops are protected because their handles belong to
  screens, so an ambiance bed cannot be cut off by an effect burst. Frame steps are capped (a stalled frame - debugger break,
  window drag - must not leap the fades) and a zero-duration ramp is floored to guard the divide. A failed or missing decode is
  negative-cached so it is not retried and re-logged on every trigger.
- **The ambiance bed loops with a CROSSFADE, not ma_sound's hard seam**: before the current pass ends, a fresh pass of the same bed
  fades in and the old one dissolves out, layering the tail over the head, so the long front-end menu bed never clicks at its seam.
  The bed is owned by the sound manager, not a screen, so it survives transitions (requesting the id already playing is a no-op; a
  different id swaps; "" stops it; the in-world screen requests "" on entry). Music: one looping track at a time, crossfading on
  change, replaying the current track a no-op; if both decks are somehow busy the quieter (already-fading) one is cut.
- **Voice handles for a cancelled cast**: a positional one-shot that returns its voice exists so a sound raised for a reason the
  caller owns can be cut when that reason ends (a spell wind-up whose cast is cancelled must stop mid-clip). It replaced
  `play_at_rate`, which resampled a clip to fill a window it was not authored for (the stretch the user reversed, `spells.md` 4.82);
  `stop()` takes the invalid handle unconditionally.
- **Binding manifests.** What PLAYS a sound is kept apart from what a sound IS (`sound_catalog` owns the registry; `sound_bindings`
  names a sound for a game event), so adding a creature's sounds or re-pointing a weapon class swing is a data edit that touches no
  registry entry and no code; the whole set is a few tens of KB, loaded once at boot and answered from memory, and every lookup
  returns an EMPTY view on a miss so an unbound event is silent, not a crash (seams can land before their bindings). A missing or broken
  manifest logs and leaves that table empty (the game runs silent for it). A binding naming an undeclared sound is reported at load,
  because `play()` no-ops on an unknown id and a typo would otherwise be invisible; a list means the original had several call sites
  under that case, so the loader takes the FIRST and logs the rest rather than picking silently. `spell_sounds.json` has TWO tables
  that answer different questions - `spells` (a spell's own sounds) and `effects` (a voice attached to an EFFECT, keyed on the effect
  id because the effect IS the layer's identity: an index would silently re-point when layers are reordered, and the `random`/`order`
  layer modes pick a different layer per cast so no stable index exists). Launch and per-shot launch are bound ONE OR THE OTHER: both
  make the first shot sound twice. The 1999 weapon classes derive from the equipped weapon's appearance number (1-2 / 3-19 / 20-39 /
  40-59); the swing plays on the ATTACKER and the impact on the TARGET, both chosen from the ATTACKER's weapon (the original's rule,
  which is why impact takes a class rather than reading the victim's gear). A REMOTE player's worn entry carries display_id + slot but
  no sub_type, so the model pak name is the interim weapon key, with sub_type primary once it reaches the client. Music per map matches
  the .map INTERNAL NAME by prefix, first match winning (the original's `memcmp` against `m_cCurLocation`), with a `fallback`-flagged
  track so every map has a theme. A non-positive `max_voices` in the manifest is ignored with a warning (it would silence the sound,
  not mean "unlimited").
- **OGG decode and build seams.** Every sound is short/medium OGG decoded WHOLE to PCM in RAM at load (the 1999 client kept every WAV
  resident the same way), so playback never streams or seeks a decoder; the client decodes straight from archive bytes (the path
  wrapper is for tools). stb_vorbis is its own C translation unit reached through an `extern "C"` declaration (not the 5k-line
  header-only view in C++), and miniaudio's very large implementation lives alone in `audio_impl.cpp` behind an impl pointer so only
  `sound_manager.cpp` compiles its header and incremental builds never pay for it; third-party TUs relax warnings per file in
  `client.vcxproj`, never with in-source pragmas.


- **Manifest load state is countable**: the bindings expose how much of each manifest actually loaded, so a file that failed to parse
  is a NUMBER somewhere rather than only silence (the boot log line reports the same two counts from the loaded table; the accessors
  are the read-back for anything that asks later - today nothing does, and they stay because the alternative is a caller reaching
  into the table, which the namespace exists to prevent). The default weapon class fills every class the table left blank, so an
  unresolved weapon still sounds. The manifest set is `monster_sounds.json`, `character_sounds.json`, `event_sounds.json` and
  `spell_sounds.json` in `sounds.hba`; `sounds.json` (all channels) and `music.json` (a lean track list, channel implied music,
  looping implied on) form the catalog; numeric indices are assigned at load in file order (like `item_catalog` / `entity_registry`)
  and gameplay code only ever speaks the symbolic id. Load warns, never fails the boot, for every declared file with no archive entry.
