#include "game_settings.h"

#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <optional>
#include <string>
#include <string_view>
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

		// HB-0610 plain key names; each old name is read once as a fallback so a saved value carries over, and only
		// the new name is written (the save replaces the whole section, so the old key drops out)
		constexpr std::string_view key_fps_readout = "fps_readout";
		constexpr std::string_view old_key_fps_readout = "fps";
		constexpr std::string_view key_confirm_drop = "confirm_drop";
		constexpr std::string_view old_key_confirm_drop = "warn_before_dropping"; // the same sense
		constexpr std::string_view key_confirm_sell = "confirm_sell";
		constexpr std::string_view old_key_confirm_sell = "shop_skip_sell_confirm"; // the OPPOSITE sense
		constexpr std::string_view key_run_toggle = "run_toggle";
		// HB-0633: the hotkey table's own section, beside "game"
		constexpr std::string_view key_hotkeys_section = "hotkeys";
		constexpr std::string_view key_chat_font_offset = "chat_font_offset";
		constexpr std::string_view key_friend_online_notice = "friend_online_notice"; // HB-0563

		// a renamed text entry: the new key when it holds text, else the old one (absent or mistyped falls back, as
		// read_renamed_bool does); empty when neither holds text
		std::optional<std::string> read_renamed_text(const nlohmann::json& section, std::string_view key,
		                                             std::string_view old_key)
		{
			const auto found = section.find(key);
			if (found != section.end() && found->is_string())
			{
				return found->get<std::string>();
			}
			const auto old = section.find(old_key);
			if (old != section.end() && old->is_string())
			{
				return old->get<std::string>();
			}
			return std::nullopt;
		}

		// a toggle read type-checked: absent or not a bool keeps `fallback`, so a bad value never throws
		bool read_bool(const nlohmann::json& section, std::string_view key, bool fallback)
		{
			const auto found = section.find(key);
			if (found == section.end() || !found->is_boolean())
			{
				return fallback;
			}
			return found->get<bool>();
		}

		// a renamed toggle, in the NEW key's sense; `old_inverted` = the old name stored the opposite
		bool read_renamed_bool(const nlohmann::json& section, std::string_view key, std::string_view old_key,
		                       bool old_inverted, bool fallback)
		{
			const auto found = section.find(key);
			if (found != section.end() && found->is_boolean())
			{
				return found->get<bool>();
			}
			const auto old = section.find(old_key);
			if (old != section.end() && old->is_boolean())
			{
				return old->get<bool>() != old_inverted;
			}
			return fallback;
		}

		// the chat font offset read type-checked like the dialog geometry, then clamped to its range
		int read_chat_font_offset(const nlohmann::json& section, int fallback)
		{
			const auto found = section.find(key_chat_font_offset);
			if (found == section.end() || !found->is_number_integer())
			{
				return fallback;
			}
			return clamp_chat_font_offset(found->get<int>());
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
			const nlohmann::json document = client_config::parse_with_comments(file);
			if (const auto saved = document.find(key_hotkeys_section); saved != document.end())
			{
				settings.hotkeys.load_json(*saved);
			}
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
			if (const std::optional<std::string> fps = read_renamed_text(game, key_fps_readout, old_key_fps_readout))
			{
				settings.fps_readout =
					client_config::parse_name(fps_display_names, *fps, settings.fps_readout, "fps_readout");
			}
			settings.show_minimap = game.value("show_minimap", settings.show_minimap);
			settings.ground_names = client_config::parse_name(
				ground_names_mode_names,
				game.value("ground_names", client_config::name_of(ground_names_mode_names, settings.ground_names)),
				settings.ground_names, "ground_names mode");
			settings.warn_before_dropping = read_renamed_bool(game, key_confirm_drop, old_key_confirm_drop, false,
			                                                  settings.warn_before_dropping);
			// confirm_sell is stored positive; the field keeps the shop's "skip" sense
			settings.shop_skip_sell_confirm = !read_renamed_bool(game, key_confirm_sell, old_key_confirm_sell, true,
			                                                     !settings.shop_skip_sell_confirm);
			settings.chat_resizable = game.value("chat_resizable", settings.chat_resizable);
			settings.chat_font_offset = read_chat_font_offset(game, settings.chat_font_offset);
			// carried raw; the chat overlay owns the bounds and clamps these on load
			settings.chat_log_width = game.value("chat_log_width", settings.chat_log_width);
			settings.chat_log_height = game.value("chat_log_height", settings.chat_log_height);
			settings.friend_online_notice = read_bool(game, key_friend_online_notice, settings.friend_online_notice);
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
			settings.run_toggle = read_bool(game, key_run_toggle, settings.run_toggle);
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
		game[key_fps_readout] = client_config::name_of(fps_display_names, settings.fps_readout);
		game["show_minimap"] = settings.show_minimap;
		game["ground_names"] = client_config::name_of(ground_names_mode_names, settings.ground_names);
		game[key_confirm_drop] = settings.warn_before_dropping;
		game[key_confirm_sell] = !settings.shop_skip_sell_confirm;
		game["chat_resizable"] = settings.chat_resizable;
		game[key_chat_font_offset] = settings.chat_font_offset;
		game["chat_log_width"] = settings.chat_log_width;
		game["chat_log_height"] = settings.chat_log_height;
		game[key_friend_online_notice] = settings.friend_online_notice;
		nlohmann::json geometry = nlohmann::json::object();
		for (const auto& [name, placed] : settings.dialog_geometries)
		{
			geometry[name] = {{"x", placed.x}, {"y", placed.y}, {"width", placed.width}, {"height", placed.height}};
		}
		game["dialog_geometry"] = std::move(geometry);
		game["safe_attack"] = settings.safe_attack;
		game[key_run_toggle] = settings.run_toggle;
		game["spell_study_auto_advance"] = settings.spell_study_auto_advance;
		game["status_feed_seconds"] = settings.status_feed_seconds;
		// both sections are written whatever the first did; save_section logs its own failure
		const bool game_saved = client_config::save_section(config_path, "game", std::move(game));
		const bool hotkeys_saved =
			client_config::save_section(config_path, key_hotkeys_section, settings.hotkeys.to_json());
		return game_saved && hotkeys_saved;
	}

} // namespace hb::client
