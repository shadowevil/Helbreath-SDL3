#include "sound_settings.h"

#include "graphics_settings.h" // config_json_indent

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <string_view>

namespace hb::client
{
	namespace
	{
		// file-local JSON key table and volume clamp; no class in this file to own them

		// the per-channel key stems in client.json's "audio" section, indexed by sound_channel
		constexpr std::array<std::string_view, sound_channel_count> channel_key_stem{"ambiance", "effect", "music", "ui"};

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
			const nlohmann::json document = nlohmann::json::parse(file, nullptr, true, true);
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

		// read-modify-write so the "graphics" / "game" sections (and any other) survive
		nlohmann::json document = nlohmann::json::object();
		{
			std::ifstream existing(config_path);
			if (existing.is_open())
			{
				try
				{
					document = nlohmann::json::parse(existing, nullptr, true, true);
				}
				catch (const std::exception&)
				{
					document = nlohmann::json::object(); // a corrupt file is replaced, not appended to
				}
			}
		}
		document["audio"] = std::move(audio);

		std::ofstream file(config_path);
		if (!file.is_open())
		{
			log::warning("could not write client config to {}", config_path.string());
			return false;
		}
		file << document.dump(config_json_indent) << '\n';
		return true;
	}

} // namespace hb::client
