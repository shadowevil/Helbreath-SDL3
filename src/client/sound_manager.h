#pragma once

#include "sound_settings.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace hb::client
{

class asset_archives;

// Opaque handle to a playing looping voice (stop() releases it). 0 = no voice: play_loop returns it
// when the sound is unknown, the device is silent, or every slot is a protected loop - callers can
// hold and stop() it unconditionally either way.
using voice_handle = std::uint32_t;
constexpr voice_handle invalid_voice_handle = 0;

// WHO raised a one-shot, so the per-sound voice cap (sound_def::max_voices) is counted per emitter
// rather than across the whole world: one player running must not consume every footstep voice and
// leave every other player's footfalls silent. World sounds pass the emitting entity's object id;
// anything that belongs to no entity (UI clicks, world events, a spell volley) leaves it at
// no_sound_source and those share ONE bucket - which is what preserves the volley-blare guard the cap
// was built for.
using sound_source_id = std::uint32_t;
constexpr sound_source_id no_sound_source = 0; // 0 is never a live object id (it is the "none" sentinel)

// The sound engine: OGG playback (miniaudio mixer + stb_vorbis decode) behind four mixer channels
// (ambiance / effect / music / ui) plus a master gain, per-channel mutes, a global voice budget with
// steal-quietest, per-sound cooldowns, a per-sound-per-emitter voice cap, and the 1999 positional
// model (pan by world x, attenuate by tile distance from the camera-center listener;
// design/plans/sound-system.md).
//
// Init is NON-FATAL: when no audio device exists (headless runs, CI) the engine runs silent - every
// play call is a safe no-op, mirroring how the 1999 client disabled sound on init failure. Playing an
// id absent from sounds.json is likewise a harmless no-op, so trigger seams can land before their
// assets do.
//
// miniaudio state lives behind an impl pointer so only sound_manager.cpp compiles the (very large)
// miniaudio header; screens include this lightweight view.
class sound_manager
{
public:
	// archives: the mounted archive set every ogg is decoded from ("sounds/<f>.ogg" / "music/<f>.ogg").
	// The reference must outlive the sound_manager (owned by helbreath_game, like the manager).
	explicit sound_manager(const asset_archives& archives);
	~sound_manager();

	sound_manager(const sound_manager&) = delete;
	sound_manager& operator=(const sound_manager&) = delete;

	// Frame pump (render cadence): advances music crossfades and stop fades, refreshes positional
	// pan/attenuation against the listener, re-applies live volume/mute changes, reaps ended voices.
	void update(double frame_seconds);

	// One-shot fire-and-forget. The positional overload takes WORLD PIXELS (camera space); a sound
	// flagged non-positional ignores the position. Unknown ids no-op.
	//
	// `source` is the emitter this trigger belongs to (see sound_source_id): the per-sound voice cap is
	// counted per source, so callers with an entity behind the sound should pass its id and everything
	// else can leave the default.
	void play(std::string_view sound_id, sound_source_id source = no_sound_source);
	void play(std::string_view sound_id, double world_x, double world_y,
	          sound_source_id source = no_sound_source);

	// One-shot at a playback RATE: 2.0 plays the clip in half its natural time, 0.5 stretches it to
	// double. It is a resample, so the pitch moves with the speed - use it where a clip has to fill a
	// window it was not authored for (a spell wind-up scaled to its cast time), not as a volume-neutral
	// tempo control. Composes with the sound's own pitch_jitter. Unknown ids no-op as always.
	//
	// Returns the voice, so a one-shot raised for a REASON the caller owns can also be cut short when that
	// reason ends - a spell wind-up whose cast is cancelled has to stop mid-clip, not play out over an
	// abandoned charge. invalid_voice_handle when nothing started (unknown id, silent device, no free
	// slot); stop() takes that unconditionally, and the handle carries a generation so a stale one can
	// never reach whatever voice landed in the slot next.
	voice_handle play_at_rate(std::string_view sound_id, double world_x, double world_y, float rate);

	// Looping voices (ambiance beds). stop() fades the voice out briefly, then frees it; a stale or
	// invalid handle no-ops.
	[[nodiscard]] voice_handle play_loop(std::string_view sound_id);
	[[nodiscard]] voice_handle play_loop(std::string_view sound_id, double world_x, double world_y);
	// Start a loop that fades UP from silence over fade_in_seconds (0 = snap to full). The director
	// uses this for crossfades - pair it with fade_out_and_stop on the outgoing bed. Same steal/no-op
	// rules as the plain play_loop.
	[[nodiscard]] voice_handle play_loop(std::string_view sound_id, double fade_in_seconds);
	void stop(voice_handle handle);

	// Ramp a live voice's director fade multiplier toward target over seconds (0 = snap). This is the
	// duck/crossfade control that layers ON TOP of the mix (master x channel x base_gain); a target of
	// 1 restores full volume, a fractional target ducks it. Stale/invalid handles no-op.
	void fade_voice(voice_handle handle, float target, double seconds);
	// Fade a voice out to silence over seconds, then release it (the pump reaps it at zero). A gentler,
	// arbitrary-length sibling of stop() for beds that must dissolve rather than cut. Stale handles no-op.
	void fade_out_and_stop(voice_handle handle, double seconds);

	// The decoded length of a cataloged clip in seconds (decode-on-demand, cached like playback);
	// 0 when the id is unknown or fails to decode. The ambient director uses it to schedule rotation.
	[[nodiscard]] double sound_length_seconds(std::string_view sound_id);
	// True while the slot behind this handle is still playing this handle's generation (not yet reaped);
	// false once a non-looping bed ends or the voice is released. Lets the director detect a finished bed.
	[[nodiscard]] bool voice_active(voice_handle handle) const;

	// The persistent ambiance BED: a single looping voice OWNED by the sound manager (not a screen),
	// so it survives screen transitions. Requesting the id already playing is a no-op (it keeps playing
	// seamlessly across the change); a different id swaps the bed (fade the old out, start the new);
	// "" stops it. The front-end screens use it so the menu ambiance plays continuously from the main
	// menu through login and character select, and the in-world screen requests "" to end it on entry.
	void play_ambiance_bed(std::string_view sound_id);

	// The music player: one looping track at a time, crossfading on change (replaying the current
	// track is a no-op). Track ids come from music.json. Which track plays per map is a later slice;
	// this is the playback engine + API only.
	void play_music(std::string_view track_id);
	void stop_music();

	// THE central UI feedback seam: every widget/button activation routes here, playing the
	// conventional "ui_button_click" id on the ui channel. A harmless no-op until that asset lands.
	void play_ui_click();

	// The positional listener = the camera center (world pixels), set each frame by the in-world
	// screen; cleared when no world is active (positional sounds then play flat/centered).
	//
	// audible_radius_tiles is how far the player can HEAR, and the in-world screen derives it from the
	// CAMERA's own half-extent, so it grows when the player zooms out. Attenuation is normalised
	// across it (a source at the edge is always the same amount down), which is what keeps "if you can
	// see it you can hear it" true at every zoom - the 1999 fixed 10-tile cull silently dropped
	// creatures that were plainly on screen. Pass <= 0 to keep the current radius.
	void set_listener(double world_x, double world_y, double audible_radius_tiles = 0.0);
	void clear_listener();

	// Pushes the live mixer settings (master + channel volumes, channel mutes) into every playing
	// voice and all future ones. The settings Sound tab calls this on any change (live apply).
	void apply_settings(const sound_settings& settings);

	// False when running silent (no device / init failure); play calls no-op.
	[[nodiscard]] bool device_ready() const;

private:
	// The ambiance bed loops with a CROSSFADE, not a hard seam: a crossfade before the current pass
	// runs out, start a fresh pass of the same bed fading in and dissolve the old one out, so the loop
	// point layers the tail over the head. Advanced each frame from update().
	void advance_ambiance_bed(double frame_seconds);

	struct impl;
	// the persistent ambiance bed (see play_ambiance_bed): owned here so it survives screen changes.
	voice_handle m_ambiance_bed = invalid_voice_handle;
	std::string m_ambiance_bed_id;
	double m_ambiance_bed_elapsed = 0.0; // seconds the current bed pass has played (loop-crossfade clock)
	double m_ambiance_bed_length = 0.0;  // decoded length of the current bed (0 = unknown / none)
	std::unique_ptr<impl> m_impl;
};

} // namespace hb::client
