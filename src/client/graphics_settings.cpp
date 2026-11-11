#include "graphics_settings.h"

#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <string>
#include <utility>

namespace hb::client
{
	namespace
	{
		// file-local JSON <-> enum name tables; each value's name is spelled once, for both directions.
		// Enums travel as strings so client.json stays human-readable and editable.

		constexpr client_config::name_table<window_mode, 3> window_mode_names{
			{{window_mode::windowed, "windowed"},
			 {window_mode::borderless_fullscreen, "borderless_fullscreen"},
			 {window_mode::exclusive_fullscreen, "exclusive_fullscreen"}}};

		constexpr client_config::name_table<aspect_mode, 2> aspect_names{
			{{aspect_mode::letterbox, "letterbox"}, {aspect_mode::stretch, "stretch"}}};

		constexpr client_config::name_table<shadow_mode, 4> shadow_names{
			{{shadow_mode::off, "off"},
			 {shadow_mode::crisp, "crisp"},
			 {shadow_mode::crisp_soft, "crisp_soft"},
			 {shadow_mode::soft, "soft"}}};

		constexpr client_config::name_table<player_model_style, 2> player_model_names{
			{{player_model_style::sprite, "sprite"}, {player_model_style::model, "model"}}};

		constexpr client_config::name_table<light_tone, 2> light_tone_names{
			{{light_tone::warm, "warm"}, {light_tone::neutral, "neutral"}}};

		constexpr client_config::name_table<grass_quality, 2> grass_quality_names{
			{{grass_quality::standard, "standard"}, {grass_quality::high, "high"}}};

	} // namespace

	void clamp_output_resolution(int& width, int& height)
	{
		// never below the 640x480 logical view nor absurdly large
		constexpr int min_output_width = 640;
		constexpr int min_output_height = 480;
		constexpr int max_output_dimension = 16384;

		width = std::clamp(width, min_output_width, max_output_dimension);
		height = std::clamp(height, min_output_height, max_output_dimension);
	}

	graphics_settings load_graphics_settings(const std::filesystem::path& config_path)
	{
		graphics_settings settings;

		std::ifstream file(config_path);
		if (!file.is_open())
		{
			// first run: write the defaults so the file exists and is editable from here on
			log::info("no client config at {} - writing defaults", config_path.string());
			save_graphics_settings(settings, config_path);
			return settings;
		}

		try
		{
			// ignore_comments=true so client.json may carry // notes, like the server configs
			const nlohmann::json document = client_config::parse_with_comments(file);
			const nlohmann::json& graphics = document.contains("graphics") ? document.at("graphics") : document;

			settings.mode = client_config::parse_name(
				window_mode_names, graphics.value("window_mode", client_config::name_of(window_mode_names, settings.mode)),
				settings.mode, "window_mode");
			settings.output_width = graphics.value("output_width", settings.output_width);
			settings.output_height = graphics.value("output_height", settings.output_height);
			// the retired "fps_cap" key is a load-only fallback (see decisions/rendering.md)
			settings.refresh_rate =
				graphics.value("refresh_rate", graphics.value("fps_cap", settings.refresh_rate));
			settings.vsync = graphics.value("vsync", settings.vsync);
			settings.aspect = client_config::parse_name(
				aspect_names, graphics.value("aspect_mode", client_config::name_of(aspect_names, settings.aspect)),
				settings.aspect, "aspect_mode");
			settings.shadow = client_config::parse_name(
				shadow_names, graphics.value("shadow_mode", client_config::name_of(shadow_names, settings.shadow)),
				settings.shadow, "shadow_mode");
			settings.player_models = client_config::parse_name(
				player_model_names,
				graphics.value("player_models", client_config::name_of(player_model_names, settings.player_models)),
				settings.player_models, "player_models");
			settings.light_tone_choice = client_config::parse_name(
				light_tone_names,
				graphics.value("light_tone", client_config::name_of(light_tone_names, settings.light_tone_choice)),
				settings.light_tone_choice, "light_tone");
			settings.no_effect_light_pools = graphics.value("no_effect_light_pools", settings.no_effect_light_pools);
			// the retired "damage_numbers_decorative" / "damage_numbers_sprite_font" keys are ignored and
			// dropped on the next save: combat text has one face per tier now (plans/completed/font_overhaul.md)
			// the retired bool "antialiasing" key migrates on load (true -> full world anti-aliasing, false -> none)
			// and is dropped on the next save
			const int migrated_world_aa = graphics.value("antialiasing", false) ? aa_strength_full : aa_strength_off;
			settings.world_antialiasing = graphics.value("world_antialiasing", migrated_world_aa);
			settings.ui_antialiasing = graphics.value("ui_antialiasing", settings.ui_antialiasing);
			settings.tree_sway = graphics.value("tree_sway", settings.tree_sway);
			settings.invisibility_ripple = graphics.value("invisibility_ripple", settings.invisibility_ripple);
			settings.tap_marker = graphics.value("tap_marker", settings.tap_marker);
			settings.animated_water = graphics.value("animated_water", settings.animated_water);
			settings.ambient_fish = graphics.value("ambient_fish", settings.ambient_fish);
			settings.grass = graphics.value("grass", settings.grass);
			settings.grass_density = graphics.value("grass_density", settings.grass_density);
			settings.grass_height = graphics.value("grass_height", settings.grass_height);
			settings.grass_displacement = graphics.value("grass_displacement", settings.grass_displacement);
			settings.grass_quality_choice = client_config::parse_name(
				grass_quality_names,
				graphics.value("grass_quality", client_config::name_of(grass_quality_names, settings.grass_quality_choice)),
				settings.grass_quality_choice, "grass_quality");
			// the retired "light_screen_blend" key (spells.md 4.79) is ignored and dropped on the next save
			settings.action_bar_scale = graphics.value("action_bar_scale", settings.action_bar_scale);
			settings.ui_scale = graphics.value("ui_scale", settings.ui_scale);
			settings.cursor_scale = graphics.value("cursor_scale", settings.cursor_scale);
			settings.hardware_cursor = graphics.value("hardware_cursor", settings.hardware_cursor);
			settings.reduce_input_lag = graphics.value("reduce_input_lag", settings.reduce_input_lag);
		}
		catch (const std::exception& error)
		{
			log::warning("client config parse failed ({}); using defaults", error.what());
			return graphics_settings{};
		}

		clamp_output_resolution(settings.output_width, settings.output_height);
		if (settings.refresh_rate < 0)
		{
			settings.refresh_rate = 0; // 0 = uncapped
		}
		// "windowed implies stretch" is left to sdl_renderer::apply_settings (see decisions/display-scaling.md)
		settings.action_bar_scale =
			std::clamp(settings.action_bar_scale, min_action_bar_scale, max_action_bar_scale);
		settings.ui_scale = std::clamp(settings.ui_scale, min_ui_scale, max_ui_scale);
		settings.cursor_scale = std::clamp(settings.cursor_scale, min_cursor_scale, max_cursor_scale);
		settings.grass_density = std::clamp(settings.grass_density, min_grass_share, max_grass_share);
		settings.grass_height = std::clamp(settings.grass_height, min_grass_share, max_grass_share);
		settings.world_antialiasing = snap_aa_strength(settings.world_antialiasing);
		settings.ui_antialiasing = snap_aa_strength(settings.ui_antialiasing);
		return settings;
	}

	bool save_graphics_settings(const graphics_settings& settings, const std::filesystem::path& config_path)
	{
		nlohmann::json graphics;
		graphics["window_mode"] = client_config::name_of(window_mode_names, settings.mode);
		graphics["output_width"] = settings.output_width;
		graphics["output_height"] = settings.output_height;
		graphics["refresh_rate"] = settings.refresh_rate;
		graphics["vsync"] = settings.vsync;
		graphics["aspect_mode"] = client_config::name_of(aspect_names, settings.aspect);
		graphics["shadow_mode"] = client_config::name_of(shadow_names, settings.shadow);
		graphics["player_models"] = client_config::name_of(player_model_names, settings.player_models);
		graphics["light_tone"] = client_config::name_of(light_tone_names, settings.light_tone_choice);
		graphics["no_effect_light_pools"] = settings.no_effect_light_pools;
		graphics["world_antialiasing"] = settings.world_antialiasing;
		graphics["ui_antialiasing"] = settings.ui_antialiasing;
		graphics["tree_sway"] = settings.tree_sway;
		graphics["invisibility_ripple"] = settings.invisibility_ripple;
		graphics["tap_marker"] = settings.tap_marker;
		graphics["animated_water"] = settings.animated_water;
		graphics["ambient_fish"] = settings.ambient_fish;
		graphics["grass"] = settings.grass;
		graphics["grass_density"] = settings.grass_density;
		graphics["grass_height"] = settings.grass_height;
		graphics["grass_displacement"] = settings.grass_displacement;
		graphics["grass_quality"] = client_config::name_of(grass_quality_names, settings.grass_quality_choice);
		graphics["action_bar_scale"] = settings.action_bar_scale;
		graphics["ui_scale"] = settings.ui_scale;
		graphics["cursor_scale"] = settings.cursor_scale;
		graphics["hardware_cursor"] = settings.hardware_cursor;
		graphics["reduce_input_lag"] = settings.reduce_input_lag;

		// read-modify-write inside save_section, so the "game" section (and any other) survives
		return client_config::save_section(config_path, "graphics", std::move(graphics));
	}

} // namespace hb::client
