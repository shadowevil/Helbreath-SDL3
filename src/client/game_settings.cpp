#include "game_settings.h"

#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <optional>
#include <string>
#include <utility>

namespace hb::client
{
	namespace
	{
		// file-local JSON <-> enum name tables; each value's name is spelled once, for both directions

		constexpr client_config::name_table<stat_value_format, 3> stat_format_names{
			{{stat_value_format::numeric, "numeric"},
			 {stat_value_format::current_max, "current_max"},
			 {stat_value_format::percentage, "percentage"}}};

		constexpr client_config::name_table<exp_value_format, 3> exp_format_names{
			{{exp_value_format::percentage, "percentage"},
			 {exp_value_format::next_level, "next_level"},
			 {exp_value_format::current_next, "current_next"}}};

		constexpr client_config::name_table<fps_display, 8> fps_display_names{
			{{fps_display::none, "none"},
			 {fps_display::fps, "fps"},
			 {fps_display::fps_average, "fps_average"},
			 {fps_display::fps_average_low, "fps_average_low"},
			 {fps_display::fps_low, "fps_low"},
			 {fps_display::average_low, "average_low"},
			 {fps_display::average, "average"},
			 {fps_display::low, "low"}}};

		constexpr client_config::name_table<ground_names_mode, 2> ground_names_mode_names{
			{{ground_names_mode::hold, "hold"}, {ground_names_mode::toggle, "toggle"}}};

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
			const nlohmann::json document = client_config::parse_with_comments(file);
			if (!document.contains("game"))
			{
				return settings;
			}
			const nlohmann::json& game = document.at("game");
			settings.show_stat_values = game.value("show_stat_values", settings.show_stat_values);
			settings.stat_format = client_config::parse_name(
				stat_format_names, game.value("stat_format", client_config::name_of(stat_format_names, settings.stat_format)),
				settings.stat_format, "stat_format");
			settings.show_exp_value = game.value("show_exp_value", settings.show_exp_value);
			settings.exp_format = client_config::parse_name(
				exp_format_names, game.value("exp_format", client_config::name_of(exp_format_names, settings.exp_format)),
				settings.exp_format, "exp_format");
			settings.fps = client_config::parse_name(
				fps_display_names, game.value("fps", client_config::name_of(fps_display_names, settings.fps)), settings.fps,
				"fps display");
			settings.show_minimap = game.value("show_minimap", settings.show_minimap);
			settings.ground_names = client_config::parse_name(
				ground_names_mode_names,
				game.value("ground_names", client_config::name_of(ground_names_mode_names, settings.ground_names)),
				settings.ground_names, "ground_names mode");
			settings.warn_before_dropping = game.value("warn_before_dropping", settings.warn_before_dropping);
			settings.shop_skip_sell_confirm = game.value("shop_skip_sell_confirm", settings.shop_skip_sell_confirm);
			settings.chat_resizable = game.value("chat_resizable", settings.chat_resizable);
			// carried raw; the chat overlay owns the bounds and clamps these on load
			settings.chat_log_width = game.value("chat_log_width", settings.chat_log_width);
			settings.chat_log_height = game.value("chat_log_height", settings.chat_log_height);
			if (game.contains("dialog_geometry") && game.at("dialog_geometry").is_object())
			{
				for (const auto& [name, saved] : game.at("dialog_geometry").items())
				{
					// a malformed entry is skipped on its own, never the whole game section
					if (!saved.is_object())
					{
						continue;
					}
					const auto whole = [&saved](const char* key) -> std::optional<int>
					{
						const auto found = saved.find(key);
						if (found == saved.end() || !found->is_number_integer())
						{
							return std::nullopt;
						}
						return found->get<int>();
					};
					const std::optional<int> x = whole("x");
					const std::optional<int> y = whole("y");
					const std::optional<int> width = whole("width");
					const std::optional<int> height = whole("height");
					if (x && y && width && height)
					{
						settings.dialog_geometries[name] = dialog_geometry{*x, *y, *width, *height};
					}
				}
			}
			settings.safe_attack = game.value("safe_attack", settings.safe_attack);
			settings.spell_study_auto_advance =
				game.value("spell_study_auto_advance", settings.spell_study_auto_advance);
			settings.status_feed_seconds = game.value("status_feed_seconds", settings.status_feed_seconds);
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
		nlohmann::json game;
		game["show_stat_values"] = settings.show_stat_values;
		game["stat_format"] = client_config::name_of(stat_format_names, settings.stat_format);
		game["show_exp_value"] = settings.show_exp_value;
		game["exp_format"] = client_config::name_of(exp_format_names, settings.exp_format);
		game["fps"] = client_config::name_of(fps_display_names, settings.fps);
		game["show_minimap"] = settings.show_minimap;
		game["ground_names"] = client_config::name_of(ground_names_mode_names, settings.ground_names);
		game["warn_before_dropping"] = settings.warn_before_dropping;
		game["shop_skip_sell_confirm"] = settings.shop_skip_sell_confirm;
		game["chat_resizable"] = settings.chat_resizable;
		game["chat_log_width"] = settings.chat_log_width;
		game["chat_log_height"] = settings.chat_log_height;
		nlohmann::json geometry = nlohmann::json::object();
		for (const auto& [name, placed] : settings.dialog_geometries)
		{
			geometry[name] = {{"x", placed.x}, {"y", placed.y}, {"width", placed.width}, {"height", placed.height}};
		}
		game["dialog_geometry"] = std::move(geometry);
		game["safe_attack"] = settings.safe_attack;
		game["spell_study_auto_advance"] = settings.spell_study_auto_advance;
		game["status_feed_seconds"] = settings.status_feed_seconds;
		return client_config::save_section(config_path, "game", std::move(game));
	}

} // namespace hb::client
