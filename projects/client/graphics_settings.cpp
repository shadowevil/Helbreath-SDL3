#include "graphics_settings.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>

namespace hb::client
{
namespace
{

// Resolution guards: never below the 640x480 logical view, never absurdly large. Edited
// client.json values are clamped into this range so a bad edit can't produce a broken window.
constexpr int min_output_width = 640;
constexpr int min_output_height = 480;
constexpr int max_output_dimension = 16384;

// Enums travel as strings so client.json stays human-readable and editable.

window_mode parse_window_mode(const std::string& text, window_mode fallback)
{
	if (text == "windowed") return window_mode::windowed;
	if (text == "borderless_fullscreen") return window_mode::borderless_fullscreen;
	log::warning("client.json: unknown window_mode '{}', using default", text);
	return fallback;
}

std::string window_mode_name(window_mode mode)
{
	switch (mode)
	{
	case window_mode::windowed: return "windowed";
	case window_mode::borderless_fullscreen: return "borderless_fullscreen";
	default: return "windowed";
	}
}

scaling_filter parse_filter(const std::string& text, scaling_filter fallback)
{
	if (text == "sharp_bilinear") return scaling_filter::sharp_bilinear;
	if (text == "integer_perfect") return scaling_filter::integer_perfect;
	log::warning("client.json: unknown scaling_filter '{}', using default", text);
	return fallback;
}

std::string filter_name(scaling_filter filter)
{
	switch (filter)
	{
	case scaling_filter::sharp_bilinear: return "sharp_bilinear";
	case scaling_filter::integer_perfect: return "integer_perfect";
	default: return "sharp_bilinear";
	}
}

aspect_mode parse_aspect(const std::string& text, aspect_mode fallback)
{
	if (text == "letterbox") return aspect_mode::letterbox;
	if (text == "stretch") return aspect_mode::stretch;
	log::warning("client.json: unknown aspect_mode '{}', using default", text);
	return fallback;
}

std::string aspect_name(aspect_mode aspect)
{
	switch (aspect)
	{
	case aspect_mode::letterbox: return "letterbox";
	case aspect_mode::stretch: return "stretch";
	default: return "letterbox";
	}
}

shadow_mode parse_shadow(const std::string& text, shadow_mode fallback)
{
	if (text == "off") return shadow_mode::off;
	if (text == "crisp") return shadow_mode::crisp;
	if (text == "crisp_soft") return shadow_mode::crisp_soft;
	if (text == "soft") return shadow_mode::soft;
	log::warning("client.json: unknown shadow_mode '{}', using default", text);
	return fallback;
}

std::string shadow_name(shadow_mode shadow)
{
	switch (shadow)
	{
	case shadow_mode::off: return "off";
	case shadow_mode::crisp: return "crisp";
	case shadow_mode::crisp_soft: return "crisp_soft";
	case shadow_mode::soft: return "soft";
	default: return "crisp";
	}
}

} // namespace

void clamp_output_resolution(int& width, int& height)
{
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
		const nlohmann::json document = nlohmann::json::parse(file, nullptr, true, true);
		const nlohmann::json& graphics = document.contains("graphics") ? document.at("graphics") : document;

		settings.mode = parse_window_mode(graphics.value("window_mode", window_mode_name(settings.mode)),
		                                  settings.mode);
		settings.output_width = graphics.value("output_width", settings.output_width);
		settings.output_height = graphics.value("output_height", settings.output_height);
		settings.vsync = graphics.value("vsync", settings.vsync);
		settings.fps_cap = graphics.value("fps_cap", settings.fps_cap);
		settings.filter = parse_filter(graphics.value("scaling_filter", filter_name(settings.filter)),
		                               settings.filter);
		settings.aspect = parse_aspect(graphics.value("aspect_mode", aspect_name(settings.aspect)),
		                               settings.aspect);
		settings.shadow = parse_shadow(graphics.value("shadow_mode", shadow_name(settings.shadow)),
		                               settings.shadow);
		settings.damage_numbers_sprite_font =
			graphics.value("damage_numbers_sprite_font", settings.damage_numbers_sprite_font);
		settings.antialiasing = graphics.value("antialiasing", settings.antialiasing);
		settings.action_bar_scale = graphics.value("action_bar_scale", settings.action_bar_scale);
		settings.ui_scale = graphics.value("ui_scale", settings.ui_scale);
		settings.cursor_scale = graphics.value("cursor_scale", settings.cursor_scale);
	}
	catch (const std::exception& error)
	{
		log::warning("client config parse failed ({}); using defaults", error.what());
		return graphics_settings{};
	}

	clamp_output_resolution(settings.output_width, settings.output_height);
	if (settings.fps_cap < 0)
	{
		settings.fps_cap = 0;
	}
	settings.action_bar_scale =
		std::clamp(settings.action_bar_scale, min_action_bar_scale, max_action_bar_scale);
	settings.ui_scale = std::clamp(settings.ui_scale, min_ui_scale, max_ui_scale);
	settings.cursor_scale = std::clamp(settings.cursor_scale, min_cursor_scale, max_cursor_scale);
	return settings;
}

bool save_graphics_settings(const graphics_settings& settings, const std::filesystem::path& config_path)
{
	nlohmann::json graphics;
	graphics["window_mode"] = window_mode_name(settings.mode);
	graphics["output_width"] = settings.output_width;
	graphics["output_height"] = settings.output_height;
	graphics["vsync"] = settings.vsync;
	graphics["fps_cap"] = settings.fps_cap;
	graphics["scaling_filter"] = filter_name(settings.filter);
	graphics["aspect_mode"] = aspect_name(settings.aspect);
	graphics["shadow_mode"] = shadow_name(settings.shadow);
	graphics["damage_numbers_sprite_font"] = settings.damage_numbers_sprite_font;
	graphics["antialiasing"] = settings.antialiasing;
	graphics["action_bar_scale"] = settings.action_bar_scale;
	graphics["ui_scale"] = settings.ui_scale;
	graphics["cursor_scale"] = settings.cursor_scale;

	// read-modify-write so the "game" section (and any other) survives a graphics-only save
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
				document = nlohmann::json::object();
			}
		}
	}
	document["graphics"] = std::move(graphics);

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
