#include "item_glows.h"

#include "client_config.h"

#include "shared/game/item.h" // item_glow_id_max
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <exception>
#include <system_error>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hb::client::item_glows
{
	namespace
	{
		constexpr int channel_max = 255;
		constexpr int max_level = 1000;         // a pulse step count past this is a typo
		constexpr int max_step_ms = 5000;
		constexpr double max_radius = 512.0;    // world px: a light wider than this is a typo, not a design
		constexpr double max_intensity = 4.0;   // lights are spent as whole additive passes; bounds the cost
		constexpr double max_height = 256.0;    // world px
		constexpr double max_weapon_intensity = 4.0; // a weapon boost past this is a typo
		constexpr int max_spill_spread = 64;   // px the spill bleeds past the piece: wider is a typo

		std::unordered_map<std::uint8_t, item_glow>& store()
		{
			static std::unordered_map<std::uint8_t, item_glow> data;
			return data;
		}

		std::uint8_t read_channel(const nlohmann::json& tint, const char* key)
		{
			const auto found = tint.find(key);
			if (found == tint.end() || !found->is_number_integer())
			{
				return 0;
			}
			return static_cast<std::uint8_t>(std::clamp(found->get<int>(), 0, channel_max));
		}

		bool read_color(const nlohmann::json& node, const char* key, color& out)
		{
			const auto found = node.find(key);
			if (found == node.end() || !found->is_object())
			{
				return false;
			}
			out = color{read_channel(*found, "r"), read_channel(*found, "g"), read_channel(*found, "b"),
			            static_cast<std::uint8_t>(channel_max)};
			return true;
		}

		int read_int(const nlohmann::json& node, const char* key, int low, int high, int fallback)
		{
			const auto found = node.find(key);
			return found != node.end() && found->is_number_integer() ? std::clamp(found->get<int>(), low, high) : fallback;
		}

		double read_number(const nlohmann::json& node, const char* key, double low, double high, double fallback)
		{
			const auto found = node.find(key);
			return found != node.end() && found->is_number() ? std::clamp(found->get<double>(), low, high) : fallback;
		}

		// a misspelt key silently falls back to its default, so name it once at load
		void warn_unknown_keys(const nlohmann::json& node, std::string_view where,
		                       std::initializer_list<std::string_view> known)
		{
			for (const auto& [key, value] : node.items())
			{
				if (std::find(known.begin(), known.end(), std::string_view{key}) == known.end())
				{
					log::warning("item glows: {} has an unknown key '{}', ignored", where, key);
				}
			}
		}

		// nullptr when the entry is usable, else why it is not
		const char* read_entry(const nlohmann::json& node, item_glow& out)
		{
			if (!node.is_object())
			{
				return "the entry is not an object";
			}
			warn_unknown_keys(node, "an entry", {"tint", "pulse", "light"});
			if (!read_color(node, "tint", out.tint))
			{
				return "no 'tint' colour object";
			}
			if (!node.contains("pulse") || !node["pulse"].is_object())
			{
				return "no 'pulse' object";
			}
			const nlohmann::json& pulse = node["pulse"];
			warn_unknown_keys(pulse, "'pulse'", {"peak_level", "step_ms", "full_level"});
			out.pulse.peak_level = read_int(pulse, "peak_level", 1, max_level, 0);
			out.pulse.step_ms = read_int(pulse, "step_ms", 1, max_step_ms, 0);
			out.pulse.full_level = read_int(pulse, "full_level", 1, max_level, 0);
			if (out.pulse.peak_level <= 0 || out.pulse.step_ms <= 0 || out.pulse.full_level <= 0)
			{
				return "'pulse' needs integer peak_level, step_ms and full_level above 0";
			}
			if (node.contains("light") && node["light"].is_object())
			{
				const nlohmann::json& light = node["light"];
				warn_unknown_keys(light, "'light'", {"tint", "radius", "intensity", "height", "follows_pulse", "spill", "weapon_intensity"});
				glow_light parsed;
				if (read_color(light, "tint", parsed.tint))
				{
					parsed.radius = read_number(light, "radius", 0.0, max_radius, 0.0);
					parsed.intensity = static_cast<float>(read_number(light, "intensity", 0.0, max_intensity, 0.0));
					parsed.height = read_number(light, "height", 0.0, max_height, 0.0);
					const auto follows = light.find("follows_pulse");
					parsed.follows_pulse = follows != light.end() && follows->is_boolean() && follows->get<bool>();
					parsed.weapon_intensity = static_cast<float>(read_number(light, "weapon_intensity", 1.0, max_weapon_intensity, 1.0));
					// HB-0870: the optional spill, the silhouette bled outward; absent = none
					if (const auto spill = light.find("spill"); spill != light.end() && spill->is_object())
					{
						warn_unknown_keys(*spill, "'spill'", {"spread", "intensity"});
						parsed.spill_spread = read_int(*spill, "spread", 0, max_spill_spread, 0);
						parsed.spill_intensity = static_cast<float>(read_number(*spill, "intensity", 0.0, 1.0, 0.0));
					}
					// HB-0870: the light is the piece's own shape, so radius and height no longer gate it
					parsed.present = parsed.intensity > 0.0f;
				}
				out.light = parsed;
			}
			return nullptr;
		}
	}

	bool load(std::span<const std::uint8_t> bytes)
	{
		if (bytes.empty())
		{
			log::error("item glows: no {} data in the archive set", glows_path);
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			std::unordered_map<std::uint8_t, item_glow> loaded;
			for (const auto& [key, node] : document.items())
			{
				int glow_id = 0;
				const auto parsed = std::from_chars(key.data(), key.data() + key.size(), glow_id);
				if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size())
				{
					log::warning("item glows: key '{}' is not a whole glow id, skipped", key);
					continue;
				}
				if (glow_id <= 0 || glow_id > hb::shared::game::item_glow_id_max)
				{
					log::warning("item glows: glow {} is outside 1..{}, skipped", key,
					             hb::shared::game::item_glow_id_max);
					continue;
				}
				item_glow glow;
				if (const char* why = read_entry(node, glow); why != nullptr)
				{
					log::warning("item glows: glow {} rejected: {}", key, why);
					continue;
				}
				loaded.emplace(static_cast<std::uint8_t>(glow_id), glow);
			}
			store() = std::move(loaded);
			return true;
		}
		catch (const std::exception& error)
		{
			log::error("item glows parse failed: {}", error.what());
			return false;
		}
	}

	const item_glow* find(std::uint8_t glow_id)
	{
		if (glow_id == 0)
		{
			return nullptr;
		}
		const auto found = store().find(glow_id);
		if (found != store().end())
		{
			return &found->second;
		}
		static std::unordered_set<std::uint8_t> warned;
		if (warned.insert(glow_id).second)
		{
			log::warning("item glows: glow id {} has no entry in {}, it draws no glow and no light", glow_id,
			             glows_path);
		}
		return nullptr;
	}

	int pulse_level_now(const glow_pulse& pulse)
	{
		const std::int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
		const int period_steps = pulse.peak_level * 2;
		const int step = static_cast<int>((now_ms / pulse.step_ms) % period_steps);
		return step <= pulse.peak_level ? step : period_steps - step;
	}

	double pulse_fraction_now(const glow_pulse& pulse)
	{
		return static_cast<double>(pulse_level_now(pulse)) / pulse.peak_level;
	}

	color sprite_tint_now(const item_glow& glow)
	{
		const int level = pulse_level_now(glow.pulse);
		const auto scaled = [&](std::uint8_t channel)
		{
			return static_cast<std::uint8_t>(std::min(channel_max, channel * level / glow.pulse.full_level));
		};
		return color{scaled(glow.tint.r), scaled(glow.tint.g), scaled(glow.tint.b), glow.tint.a};
	}

} // namespace hb::client::item_glows
