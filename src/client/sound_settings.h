#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace hb::client
{

	// The four mixer channels every sound declares; master is a gain stage above them, not a channel
	// (see decisions/sound-system.md).
	enum class sound_channel : std::uint8_t
	{
		ambiance = 0, // looping world beds (menu ambiance, rain, waterfalls)
		effect = 1,   // one-shot world sounds (combat, footsteps, magic)
		music = 2,    // the music player's tracks
		ui = 3,       // interface feedback (clicks, opens/closes)
	};

	constexpr int sound_channel_count = 4;

	// the per-channel key stems in client.json's "audio" section, indexed by sound_channel
	inline constexpr std::array<std::string_view, sound_channel_count> channel_key_stem{"ambiance", "effect", "music", "ui"};

	// user-facing percentages, as the settings sliders show them; 100 is the 1999 default
	constexpr int min_sound_volume = 0;
	constexpr int max_sound_volume = 100;
	constexpr int default_sound_volume = 100;

	// the sliders carry 0..1 fractions; one mapping shared by every volume slider so they cannot drift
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

	// The "audio" section of client.json: master volume and mute, plus a volume and mute per channel.
	struct sound_settings
	{
		int master_volume = default_sound_volume;
		bool master_muted = false; // the global mute gate: silences everything while on
		std::array<int, sound_channel_count> channel_volume{default_sound_volume, default_sound_volume,
		                                                    default_sound_volume, default_sound_volume};
		std::array<bool, sound_channel_count> channel_muted{false, false, false, false};
		// specific sounds (HB-0448): one toggle per sound family, on by default
		bool angel_summon_sounds = true; // the owner's pet summon / unsummon sounds

		[[nodiscard]] int volume(sound_channel channel) const
		{
			return channel_volume[static_cast<int>(channel)];
		}

		[[nodiscard]] bool muted(sound_channel channel) const
		{
			return channel_muted[static_cast<int>(channel)];
		}
	};

	// Never throws: a parse failure logs and returns defaults. Graphics owns first-run file creation.
	[[nodiscard]] sound_settings load_sound_settings(const std::filesystem::path& config_path);

	// Read-modify-write of the "audio" section only; false on failure (logged).
	bool save_sound_settings(const sound_settings& settings, const std::filesystem::path& config_path);

} // namespace hb::client
