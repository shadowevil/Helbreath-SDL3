#include "game_settings.h"

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <string>

namespace hb::client
{
	namespace
	{
		// file-local JSON <-> enum name mappings; no class in this file to own them as methods

		stat_value_format parse_stat_format(const std::string& text, stat_value_format fallback)
		{
			if (text == "numeric")
				return stat_value_format::numeric;
			if (text == "current_max")
				return stat_value_format::current_max;
			if (text == "percentage")
				return stat_value_format::percentage;
			log::warning("client.json: unknown stat_format '{}', using default", text);
			return fallback;
		}

		std::string stat_format_name(stat_value_format value)
		{
			switch (value)
			{
			case stat_value_format::numeric: return "numeric";
			case stat_value_format::current_max: return "current_max";
			case stat_value_format::percentage: return "percentage";
			default: return "numeric";
			}
		}

		exp_value_format parse_exp_format(const std::string& text, exp_value_format fallback)
		{
			if (text == "percentage")
				return exp_value_format::percentage;
			if (text == "next_level")
				return exp_value_format::next_level;
			if (text == "current_next")
				return exp_value_format::current_next;
			log::warning("client.json: unknown exp_format '{}', using default", text);
			return fallback;
		}

		std::string exp_format_name(exp_value_format value)
		{
			switch (value)
			{
			case exp_value_format::percentage: return "percentage";
			case exp_value_format::next_level: return "next_level";
			case exp_value_format::current_next: return "current_next";
			default: return "percentage";
			}
		}

		fps_display parse_fps_display(const std::string& text, fps_display fallback)
		{
			if (text == "none")
				return fps_display::none;
			if (text == "fps")
				return fps_display::fps;
			if (text == "fps_average")
				return fps_display::fps_average;
			if (text == "fps_average_low")
				return fps_display::fps_average_low;
			if (text == "fps_low")
				return fps_display::fps_low;
			if (text == "average_low")
				return fps_display::average_low;
			if (text == "average")
				return fps_display::average;
			if (text == "low")
				return fps_display::low;
			log::warning("client.json: unknown fps display '{}', using default", text);
			return fallback;
		}

		std::string fps_display_name(fps_display value)
		{
			switch (value)
			{
			case fps_display::none: return "none";
			case fps_display::fps: return "fps";
			case fps_display::fps_average: return "fps_average";
			case fps_display::fps_average_low: return "fps_average_low";
			case fps_display::fps_low: return "fps_low";
			case fps_display::average_low: return "average_low";
			case fps_display::average: return "average";
			case fps_display::low: return "low";
			default: return "none";
			}
		}

		ground_names_mode parse_ground_names_mode(const std::string& text, ground_names_mode fallback)
		{
			if (text == "hold")
				return ground_names_mode::hold;
			if (text == "toggle")
				return ground_names_mode::toggle;
			log::warning("client.json: unknown ground_names mode '{}', using default", text);
			return fallback;
		}

		std::string ground_names_mode_name(ground_names_mode value)
		{
			switch (value)
			{
			case ground_names_mode::hold: return "hold";
			case ground_names_mode::toggle: return "toggle";
			default: return "hold";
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
			settings.show_stat_values = game.value("show_stat_values", settings.show_stat_values);
			settings.stat_format =
				parse_stat_format(game.value("stat_format", stat_format_name(settings.stat_format)), settings.stat_format);
			settings.show_exp_value = game.value("show_exp_value", settings.show_exp_value);
			settings.exp_format =
				parse_exp_format(game.value("exp_format", exp_format_name(settings.exp_format)), settings.exp_format);
			settings.fps = parse_fps_display(game.value("fps", fps_display_name(settings.fps)), settings.fps);
			settings.show_minimap = game.value("show_minimap", settings.show_minimap);
			settings.ground_names = parse_ground_names_mode(
				game.value("ground_names", ground_names_mode_name(settings.ground_names)), settings.ground_names);
			settings.warn_before_dropping = game.value("warn_before_dropping", settings.warn_before_dropping);
			settings.shop_skip_sell_confirm = game.value("shop_skip_sell_confirm", settings.shop_skip_sell_confirm);
			settings.chat_resizable = game.value("chat_resizable", settings.chat_resizable);
			// carried raw; the chat overlay owns the bounds and clamps these on load
			settings.chat_log_width = game.value("chat_log_width", settings.chat_log_width);
			settings.chat_log_height = game.value("chat_log_height", settings.chat_log_height);
			settings.safe_attack = game.value("safe_attack", settings.safe_attack);
			settings.spell_study_auto_advance =
				game.value("spell_study_auto_advance", settings.spell_study_auto_advance);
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
		game["show_stat_values"] = settings.show_stat_values;
		game["stat_format"] = stat_format_name(settings.stat_format);
		game["show_exp_value"] = settings.show_exp_value;
		game["exp_format"] = exp_format_name(settings.exp_format);
		game["fps"] = fps_display_name(settings.fps);
		game["show_minimap"] = settings.show_minimap;
		game["ground_names"] = ground_names_mode_name(settings.ground_names);
		game["warn_before_dropping"] = settings.warn_before_dropping;
		game["shop_skip_sell_confirm"] = settings.shop_skip_sell_confirm;
		game["chat_resizable"] = settings.chat_resizable;
		game["chat_log_width"] = settings.chat_log_width;
		game["chat_log_height"] = settings.chat_log_height;
		game["safe_attack"] = settings.safe_attack;
		game["spell_study_auto_advance"] = settings.spell_study_auto_advance;
		document["game"] = std::move(game);

		std::ofstream file(config_path);
		if (!file.is_open())
		{
			log::warning("could not write client config to {}", config_path.string());
			return false;
		}
		file << document.dump(hb::shared::config::json_indent_spaces) << '\n';
		return true;
	}

} // namespace hb::client
