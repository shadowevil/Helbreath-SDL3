#include "game_settings.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <string>

namespace hb::client
{
namespace
{

stat_display parse_stat_display(const std::string& text, stat_display fallback)
{
	if (text == "numeric") return stat_display::numeric;
	if (text == "percentage") return stat_display::percentage;
	if (text == "both") return stat_display::both;
	log::warning("client.json: unknown stat_display '{}', using default", text);
	return fallback;
}

std::string stat_display_name(stat_display value)
{
	switch (value)
	{
	case stat_display::numeric: return "numeric";
	case stat_display::percentage: return "percentage";
	case stat_display::both: return "both";
	default: return "numeric";
	}
}

} // namespace

game_settings load_game_settings(const std::filesystem::path& config_path)
{
	game_settings settings;

	std::ifstream file(config_path);
	if (!file.is_open())
	{
		return settings; // graphics provisions the file on first run; absent "game" = defaults
	}

	try
	{
		const nlohmann::json document = nlohmann::json::parse(file, nullptr, true, true);
		if (!document.contains("game"))
		{
			return settings;
		}
		const nlohmann::json& game = document.at("game");
		settings.stat_bars =
			parse_stat_display(game.value("stat_bars", stat_display_name(settings.stat_bars)), settings.stat_bars);
		settings.show_fps = game.value("show_fps", settings.show_fps);
		settings.fps_show_current = game.value("fps_show_current", settings.fps_show_current);
		settings.fps_show_average = game.value("fps_show_average", settings.fps_show_average);
		settings.fps_show_one_percent = game.value("fps_show_one_percent", settings.fps_show_one_percent);
	}
	catch (const std::exception& error)
	{
		log::warning("client config parse failed ({}); using game defaults", error.what());
		return game_settings{};
	}
	return settings;
}

bool save_game_settings(const game_settings& settings, const std::filesystem::path& config_path)
{
	// read-modify-write so the "graphics" section (and any other) survives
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

	nlohmann::json game;
	game["stat_bars"] = stat_display_name(settings.stat_bars);
	game["show_fps"] = settings.show_fps;
	game["fps_show_current"] = settings.fps_show_current;
	game["fps_show_average"] = settings.fps_show_average;
	game["fps_show_one_percent"] = settings.fps_show_one_percent;
	document["game"] = std::move(game);

	std::ofstream file(config_path);
	if (!file.is_open())
	{
		log::warning("could not write client config to {}", config_path.string());
		return false;
	}
	file << document.dump(2) << '\n';
	return true;
}

} // namespace hb::client
