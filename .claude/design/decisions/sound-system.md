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
