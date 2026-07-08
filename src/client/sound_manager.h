#pragma once

#include "sound_settings.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace hb::client
{

class asset_archives;

// Opaque handle to a playing looping voice (stop() releases it). 0 = no voice: play_loop returns it
// when the sound is unknown, the device is silent, or every slot is a protected loop - callers can
// hold and stop() it unconditionally either way.
using voice_handle = std::uint32_t;
constexpr voice_handle invalid_voice_handle = 0;

// The sound engine: OGG playback (miniaudio mixer + stb_vorbis decode) behind four mixer channels
// (ambiance / effect / music / ui) plus a master gain, per-channel mutes, a global voice budget with
// steal-quietest, per-sound cooldowns, and the 1999 positional model (pan by world x, attenuate by
// tile distance from the camera-center listener; design/plans/sound-system.md).
//
// Init is NON-FATAL: when no audio device exists (headless runs, CI) or --no-audio was passed, the
// engine runs silent - every play call is a safe no-op, mirroring how the 1999 client disabled sound
// on init failure. Playing an id absent from sounds.json is likewise a harmless no-op, so trigger
// seams can land before their assets do.
//
// miniaudio state lives behind an impl pointer so only sound_manager.cpp compiles the (very large)
// miniaudio header; screens include this lightweight view.
class sound_manager
{
public:
	// archives: the mounted archive set every ogg is decoded from ("sounds/<f>.ogg" / "music/<f>.ogg").
	// The reference must outlive the sound_manager (owned by helbreath_game, like the manager).
	// disable_device: skip audio device init entirely and run silent (the --no-audio path).
	sound_manager(const asset_archives& archives, bool disable_device);
	~sound_manager();

	sound_manager(const sound_manager&) = delete;
	sound_manager& operator=(const sound_manager&) = delete;

	// Frame pump (render cadence): advances music crossfades and stop fades, refreshes positional
	// pan/attenuation against the listener, re-applies live volume/mute changes, reaps ended voices.
	void update(double frame_seconds);

	// One-shot fire-and-forget. The positional overload takes WORLD PIXELS (camera space); a sound
	// flagged non-positional ignores the position. Unknown ids no-op.
	void play(std::string_view sound_id);
	void play(std::string_view sound_id, double world_x, double world_y);

	// Looping voices (ambiance beds). stop() fades the voice out briefly, then frees it; a stale or
	// invalid handle no-ops.
	[[nodiscard]] voice_handle play_loop(std::string_view sound_id);
	[[nodiscard]] voice_handle play_loop(std::string_view sound_id, double world_x, double world_y);
	void stop(voice_handle handle);

	// The music player: one looping track at a time, crossfading on change (replaying the current
	// track is a no-op). Track ids come from music.json. Which track plays per map is a later slice;
	// this is the playback engine + API only.
	void play_music(std::string_view track_id);
	void stop_music();

	// THE central UI feedback seam: every widget/button activation routes here, playing the
	// conventional "ui_click" id on the ui channel. A harmless no-op until that asset lands.
	void play_ui_click();

	// The positional listener = the camera center (world pixels), set each frame by the in-world
	// screen; cleared when no world is active (positional sounds then play flat/centered).
	void set_listener(double world_x, double world_y);
	void clear_listener();

	// Pushes the live mixer settings (master + channel volumes, channel mutes) into every playing
	// voice and all future ones. The settings Sound tab calls this on any change (live apply).
	void apply_settings(const sound_settings& settings);

	// False when running silent (no device / init failure / --no-audio); play calls no-op.
	[[nodiscard]] bool device_ready() const;

#ifdef DEF_CLAUDE_TESTING
	// Headless self-test (HB_AUDIO_SELFTEST=1): decodes every cataloged sound, reports formats,
	// exercises the volume/mute/positional math, and round-trips the settings persistence to a
	// scratch file - all observable through hb::log, no audio device required.
	void self_test();
#endif

private:
	struct impl;
	std::unique_ptr<impl> m_impl;
};

} // namespace hb::client
