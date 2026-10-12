#include "sound_settings.h"

#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace
	{
		// file-local volume clamp; no class in this file to own it

		[[nodiscard]] int clamp_volume(int value)
		{
			return std::clamp(value, min_sound_volume, max_sound_volume);
		}

	} // namespace

	sound_settings load_sound_settings(const std::filesystem::path& config_path)
	{
		sound_settings settings;

		std::ifstream file(config_path);
		if (!file.is_open())
		{
			return settings; // graphics provisions the file on first run; absent "audio" = defaults
		}

		try
		{
			const nlohmann::json document = client_config::parse_with_comments(file);
			if (!document.contains("audio"))
			{
				return settings;
			}
			const nlohmann::json& audio = document.at("audio");
			settings.master_volume = clamp_volume(audio.value("master_volume", settings.master_volume));
			settings.master_muted = audio.value("master_muted", settings.master_muted);
			for (int channel = 0; channel < sound_channel_count; ++channel)
			{
				const std::string stem(channel_key_stem[channel]);
				settings.channel_volume[channel] =
					clamp_volume(audio.value(stem + "_volume", settings.channel_volume[channel]));
				settings.channel_muted[channel] = audio.value(stem + "_muted", settings.channel_muted[channel]);
			}
			settings.angel_summon_sounds = audio.value("angel_summon_sounds", settings.angel_summon_sounds);
		}
		catch (const std::exception& error)
		{
			log::warning("client config parse failed ({}); using audio defaults", error.what());
			return sound_settings{};
		}
		return settings;
	}

	bool save_sound_settings(const sound_settings& settings, const std::filesystem::path& config_path)
	{
		nlohmann::json audio;
		audio["master_volume"] = clamp_volume(settings.master_volume);
		audio["master_muted"] = settings.master_muted;
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			const std::string stem(channel_key_stem[channel]);
			audio[stem + "_volume"] = clamp_volume(settings.channel_volume[channel]);
			audio[stem + "_muted"] = settings.channel_muted[channel];
		}
		audio["angel_summon_sounds"] = settings.angel_summon_sounds;

		// read-modify-write inside save_section, so the "graphics" / "game" sections (and any other) survive
		return client_config::save_section(config_path, "audio", std::move(audio));
	}

} // namespace hb::client
