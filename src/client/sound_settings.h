#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>

namespace hb::client
{

	// The four mixer channels every sound declares (.claude/design/decisions/sound-system.md). Master sits above them
	// as a fifth gain stage, not a channel a sound can pick.
	enum class sound_channel : std::uint8_t
	{
		ambiance = 0, // looping world beds (menu ambiance, rain, waterfalls)
		effect = 1,   // one-shot world sounds (combat, footsteps, magic)
		music = 2,    // the music player's tracks
		ui = 3,       // interface feedback (clicks, opens/closes)
	};

	constexpr int sound_channel_count = 4;

	// Volume values are user-facing percentages (0..100), matching the settings sliders; the engine
	// maps them to linear gain. 100 = full volume, the 1999 default.
	constexpr int min_sound_volume = 0;
	constexpr int max_sound_volume = 100;
	constexpr int default_sound_volume = 100;

	// The settings sliders carry volumes as 0..1 fractions of max_sound_volume (their readout shows
	// fraction*100). One mapping shared by every volume slider so they can never drift.
	[[nodiscard]] inline float volume_fraction(int volume_percent)
	{
		return static_cast<float>(std::clamp(volume_percent, min_sound_volume, max_sound_volume)) /
		       static_cast<float>(max_sound_volume);
	}

	[[nodiscard]] inline int volume_percent(float fraction)
	{
		const int value = static_cast<int>(std::lround(fraction * static_cast<float>(max_sound_volume)));
		return std::clamp(value, min_sound_volume, max_sound_volume);
	}

	// Player-facing audio preferences: the master volume + its own mute, plus a volume + mute per
	// channel. The master mute is the GLOBAL gate - when on, the whole mix is silenced regardless of
	// the per-channel volumes and mutes (which are retained, just inaudible until master unmutes).
	// Persisted to the "audio" section of client.json next to the "graphics" and "game" sections;
	// written by the settings Sound tab.
	struct sound_settings
	{
		int master_volume = default_sound_volume;
		bool master_muted = false; // the global mute gate: silences everything while on
		std::array<int, sound_channel_count> channel_volume{default_sound_volume, default_sound_volume,
		                                                    default_sound_volume, default_sound_volume};
		std::array<bool, sound_channel_count> channel_muted{false, false, false, false};

		[[nodiscard]] int volume(sound_channel channel) const
		{
			return channel_volume[static_cast<int>(channel)];
		}

		[[nodiscard]] bool muted(sound_channel channel) const
		{
			return channel_muted[static_cast<int>(channel)];
		}
	};

	// Loads the "audio" section from config_path (client.json). Never throws: a parse failure logs and
	// falls back to defaults. Does not provision the file (graphics owns first-run creation).
	[[nodiscard]] sound_settings load_sound_settings(const std::filesystem::path& config_path);

	// Writes the settings into the "audio" section of config_path, preserving every other section (the
	// "graphics" / "game" blocks) via read-modify-write. Returns false on failure (logged).
	bool save_sound_settings(const sound_settings& settings, const std::filesystem::path& config_path);

} // namespace hb::client
