#include "settings_catalog.h"

#include "chat_message_face.h" // the chat font row's range
#include "game_settings.h"
#include "graphics_settings.h"
#include "lang.h"
#include "sound_settings.h"

#include "shared/util/claude_testing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <numeric> // std::gcd (the aspect-ratio label reduces w:h)
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client::settings_catalog
{
	namespace
	{
		// the binding table and the row vocabulary it is written in stay together here: this file IS the table,
		// and it has no class to own them

		// entries are stored grouped by section, in display order
		constexpr std::string_view section_display = "settings.section_display";
		constexpr std::string_view section_quality = "settings.section_quality";
		constexpr std::string_view section_scaling = "settings.section_scaling";
		constexpr std::string_view section_hud = "settings.section_hud";
		constexpr std::string_view section_chat = "settings.section_chat";
		constexpr std::string_view section_movement = "settings.section_movement";
		constexpr std::string_view section_confirmations = "settings.section_confirmations";
		constexpr std::string_view section_specific_sounds = "settings.section_specific_sounds";

		// --- the side-effect sets the rows carry, named so a row states an intent ---------------------------
		// a renderer re-apply then a save: what every cheap graphics row does the moment it changes
		constexpr apply_flags live_graphics = apply_flags::reapply_display | apply_flags::persist_graphics;
		// A save alone - for a row the draw path reads live every frame, so there is nothing to re-apply.
		constexpr apply_flags save_graphics = apply_flags::persist_graphics;
		constexpr apply_flags save_game = apply_flags::persist_game;
		// a save alone: the sound sites read the toggle at the moment they would play
		constexpr apply_flags save_sound = apply_flags::persist_sound;
		// A display-MODE row: the real window is re-made first, then the renderer re-applied and the choice saved.
		constexpr apply_flags display_mode_change = apply_flags::resize_window | live_graphics;
		// The UI scale re-bakes the dialog font atlases at the new density before the re-apply.
		constexpr apply_flags ui_scale_change = apply_flags::rebake_fonts | live_graphics;
		// Dev view-state: flipped live and deliberately never persisted (it must not leak into client.json).
		constexpr apply_flags session_only = apply_flags::none;
		// session-only too, but the icon sheet must be told: its cached sizes rebake the new way
		constexpr apply_flags item_upscaler_change = apply_flags::rebake_item_icons;

		// --- index <-> value tables: option i means the i-th entry ----------------------------------------

		// the UI-scale presets, up to max_ui_scale (150%): an older config's 1.75 / 2.0 lands on the last one
		constexpr std::array<float, 5> ui_scale_presets = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f};

		// the stored refresh rate meaning "leave the display at whatever rate it is running" (option 0)
		constexpr int unlimited_refresh_rate = 0;

#ifdef DEF_CLAUDE_TESTING
		// the dev Debug-tab camera-zoom dropdown presets (the quarter steps the 'z' key cycles through)
		constexpr std::array<float, 5> camera_zoom_presets = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
		// the minimap LOD choices the row offers; the stored int (also stepped by +/- and the wheel) is clamped in
		constexpr int debug_minimap_option_count = 3;
		// item_upscaler_choices' length (sharp_resampler.h): Nearest | Sharp bilinear | Sharp + unsharp | Scale2x | xBR
		constexpr int debug_item_upscaler_option_count = 5;
		// path_candidates' length (shared/game/path_candidates.h): A* hashed | A* flat | Jump Point Search
		constexpr int debug_pathfinder_option_count = 3;
		// the Debug page's last group: the sky's clock, shafts and clouds
		constexpr std::string_view section_debug_sky = "settings.section_debug_sky";
#endif

		// an anti-aliasing row: option i is aa_strength_steps[i], so the stored percent is read back as its step
		setting_value read_aa_strength(int percent)
		{
			const int snapped = snap_aa_strength(percent);
			for (std::size_t i = 0; i < aa_strength_steps.size(); ++i)
			{
				if (aa_strength_steps[i] == snapped)
				{
					return setting_value::from_index(static_cast<int>(i));
				}
			}
			return setting_value::from_index(0);
		}

		void write_aa_strength(setting_value chosen, int& field)
		{
			const std::size_t index = static_cast<std::size_t>(std::max(0, chosen.as_index()));
			if (index < aa_strength_steps.size())
			{
				field = aa_strength_steps[index];
			}
		}

		// the preset nearest a stored float: a scale is stored as its value, so any config lands on a choice
		template <std::size_t N>
		int nearest_index_float(const std::array<float, N>& table, float value)
		{
			int best = 0;
			float best_distance = std::abs(table[0] - value);
			for (std::size_t i = 1; i < table.size(); ++i)
			{
				const float distance = std::abs(table[i] - value);
				if (distance < best_distance)
				{
					best_distance = distance;
					best = static_cast<int>(i);
				}
			}
			return best;
		}

		// a dropdown pick written back as its preset; an index outside the table leaves the field as it was
		template <std::size_t N>
		void assign_preset(const std::array<float, N>& table, setting_value chosen, float& field)
		{
			const std::size_t index = static_cast<std::size_t>(std::max(0, chosen.as_index()));
			if (index < table.size())
			{
				field = table[index];
			}
		}

		// the shadow-style binding, shared by the Graphics row and its Debug-tab twin
		setting_value read_shadow(const settings_bundle& values)
		{
			return setting_value::from_index(static_cast<int>(values.graphics.shadow));
		}

		void write_shadow(settings_bundle& values, setting_value chosen)
		{
			values.graphics.shadow = static_cast<shadow_mode>(chosen.as_index());
		}

		// --- runtime option lists: the display values the surface hands in, as option text ----------------

		// the ratios displays are sold by, as w:h; a mode within aspect_tag_tolerance of one takes its name, so
		// 1920x1200 reads 16:10, 2560x1080 (64:27), 3440x1440 (43:18) and 3840x1600 (12:5) read 21:9, 1366x768 reads 16:9
		constexpr std::array<std::pair<int, int>, 6> aspect_tags{
			{{4, 3}, {5, 4}, {3, 2}, {16, 10}, {16, 9}, {21, 9}}};
		// relative width/height slack: wide enough for the 21:9 family (12:5 is 2.9% off), narrow enough to keep
		// neighbours apart (16:10 and 5:3 differ by 4.2%)
		constexpr double aspect_tag_tolerance = 0.03;

		// e.g. "1920 x 1080 (16:9)": the nearest named ratio within tolerance, else the reduced w:h
		std::string resolution_label(int width, int height)
		{
			const int divisor = std::max(1, std::gcd(width, height));
			std::string tag = std::format("{}:{}", width / divisor, height / divisor);
			if (height > 0)
			{
				const double aspect = static_cast<double>(width) / static_cast<double>(height);
				double best_error = aspect_tag_tolerance;
				for (const auto& [tag_w, tag_h] : aspect_tags)
				{
					const double tag_aspect = static_cast<double>(tag_w) / static_cast<double>(tag_h);
					const double error = std::abs(aspect - tag_aspect) / tag_aspect;
					if (error <= best_error)
					{
						best_error = error;
						tag = std::format("{}:{}", tag_w, tag_h);
					}
				}
			}
			return lang::format("settings.value_resolution_ratio", {std::to_string(width), std::to_string(height), tag});
		}

		std::vector<std::string> resolution_option_texts(const runtime_options& display)
		{
			std::vector<std::string> out;
			for (const auto& [width, height] : display.resolutions)
			{
				out.push_back(resolution_label(width, height));
			}
			return out;
		}

		std::vector<std::string> refresh_rate_option_texts(const runtime_options& display)
		{
			std::vector<std::string> out;
			for (const int rate : display.refresh_rates)
			{
				// the unit is text, so it is authored - "Hz" is not universal and the placement varies
				out.push_back(rate == unlimited_refresh_rate
				                  ? std::string(lang::get("settings.value_unlimited"))
				                  : lang::format("settings.value_hz", {std::to_string(rate)}));
			}
			return out;
		}

		// --- the table: label, control, hint, section AND binding on one row, so a mismatch shows ---------

		constexpr std::array<entry, 19> graphics_entries{{
			{setting_id::resolution, kind::dropdown, "settings.row_resolution", "settings.hint_resolution",
			 section_display,
			 [](const settings_bundle& values) {
				 for (std::size_t i = 0; i < values.display.resolutions.size(); ++i)
				 {
					 if (values.display.resolutions[i].first == values.graphics.output_width &&
					     values.display.resolutions[i].second == values.graphics.output_height)
					 {
						 return setting_value::from_index(static_cast<int>(i));
					 }
				 }
				 return setting_value{}; // a size the display does not list: leave the control where it is
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 const std::size_t index = static_cast<std::size_t>(std::max(0, chosen.as_index()));
				 if (index >= values.display.resolutions.size())
				 {
					 return;
				 }
				 values.graphics.output_width = values.display.resolutions[index].first;
				 values.graphics.output_height = values.display.resolutions[index].second;
				 clamp_output_resolution(values.graphics.output_width, values.graphics.output_height);
			 },
			 display_mode_change, resolution_option_texts},

			{setting_id::window_mode, kind::dropdown, "settings.row_window_mode", "settings.hint_window_mode",
			 section_display,
			 [](const settings_bundle& values) {
				 switch (values.graphics.mode)
				 {
				 case window_mode::borderless_fullscreen:
					 return setting_value::from_index(window_mode_option_borderless);
				 case window_mode::exclusive_fullscreen:
					 return setting_value::from_index(window_mode_option_exclusive);
				 case window_mode::windowed:
				 default:
					 return setting_value::from_index(window_mode_option_windowed);
				 }
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 values.graphics.mode = (chosen.as_index() == window_mode_option_windowed)     ? window_mode::windowed
				                        : (chosen.as_index() == window_mode_option_borderless) ? window_mode::borderless_fullscreen
				                                                                               : window_mode::exclusive_fullscreen;
			 },
			 display_mode_change},

			// stored as picked: the renderer, not this row, applies "windowed implies stretch"
			{setting_id::aspect_ratio, kind::dropdown, "settings.row_aspect_ratio", "settings.hint_aspect_ratio",
			 section_display,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.graphics.aspect)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.graphics.aspect = static_cast<aspect_mode>(chosen.as_index());
			 },
			 display_mode_change},

			{setting_id::refresh_rate, kind::dropdown, "settings.row_refresh_rate", "settings.hint_refresh_rate",
			 section_display,
			 [](const settings_bundle& values) {
				 for (std::size_t i = 0; i < values.display.refresh_rates.size(); ++i)
				 {
					 if (values.display.refresh_rates[i] == values.graphics.refresh_rate)
					 {
						 return setting_value::from_index(static_cast<int>(i));
					 }
				 }
				 return setting_value::from_index(0); // a rate the display does not offer falls back to Unlimited
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 // the rate travels WITH the size: a display mode is a (size, rate) pair
				 const std::size_t index = static_cast<std::size_t>(std::max(0, chosen.as_index()));
				 values.graphics.refresh_rate = index < values.display.refresh_rates.size()
				                                    ? values.display.refresh_rates[index]
				                                    : unlimited_refresh_rate;
			 },
			 display_mode_change, refresh_rate_option_texts},

			{setting_id::vsync, kind::toggle, "settings.row_vsync", "settings.hint_vsync", section_display,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.vsync); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.vsync = chosen.as_bool(); },
			 live_graphics},

			{setting_id::world_antialiasing, kind::segmented, "settings.row_world_antialiasing",
			 "settings.hint_world_antialiasing", section_quality,
			 [](const settings_bundle& values) { return read_aa_strength(values.graphics.world_antialiasing); },
			 [](settings_bundle& values, setting_value chosen)
			 { write_aa_strength(chosen, values.graphics.world_antialiasing); },
			 live_graphics},

			{setting_id::shadows, kind::dropdown, "settings.row_shadows", "settings.hint_shadows", section_quality,
			 read_shadow, write_shadow, live_graphics},

			// read live by the sun fill each frame; the re-apply here is what persists it
			{setting_id::light_tone, kind::dropdown, "settings.row_light_tone", "settings.hint_light_tone",
			 section_quality,
			 [](const settings_bundle& values)
			 { return setting_value::from_index(static_cast<int>(values.graphics.light_tone_choice)); },
			 [](settings_bundle& values, setting_value chosen)
			 {
				 values.graphics.light_tone_choice = chosen.as_index() == static_cast<int>(light_tone::neutral)
				                                         ? light_tone::neutral
				                                         : light_tone::warm;
			 },
			 live_graphics},

			// read live by the light pass (HB-0884): ticked, effects and spells throw no light pool, their art still glows
			{setting_id::no_effect_light_pools, kind::toggle, "settings.row_no_effect_light_pools",
			 "settings.hint_no_effect_light_pools", section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.no_effect_light_pools); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.no_effect_light_pools = chosen.as_bool(); },
			 live_graphics},

			// read live by the world draw; the re-apply here is what persists it
			{setting_id::tree_sway, kind::toggle, "settings.row_tree_sway", "settings.hint_tree_sway",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.tree_sway); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.tree_sway = chosen.as_bool(); },
			 live_graphics},

			// the invisible body's RIPPLE only (plans/partial/spells.md 4.80): unticked, an invisible ally still draws faint
			{setting_id::invisibility_ripple, kind::toggle, "settings.row_invisibility_ripple",
			 "settings.hint_invisibility_ripple", section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.invisibility_ripple); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.invisibility_ripple = chosen.as_bool(); },
			 live_graphics},

			// read live by the world draw (HB-0714): unticked, the water is the still tile art and nothing bakes
			{setting_id::animated_water, kind::toggle, "settings.row_animated_water", "settings.hint_animated_water",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.animated_water); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.animated_water = chosen.as_bool(); },
			 live_graphics},

			// read live by the world draw (HB-0721): unticked, no fish swim or are simulated
			{setting_id::ambient_fish, kind::toggle, "settings.row_ambient_fish", "settings.hint_ambient_fish",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.ambient_fish); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.ambient_fish = chosen.as_bool(); },
			 live_graphics},

			// read live by the world draw (HB-0742): unticked, the grass is the flat tile art and nothing bakes
			{setting_id::grass, kind::toggle, "settings.row_grass", "settings.hint_grass", section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.grass); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.grass = chosen.as_bool(); },
			 save_graphics},

			// read live by the world draw (HB-0745): Density and Average height scale the baked blades each frame, never
			// rebaking them
			{setting_id::grass_density, kind::slider, "settings.row_grass_density", "settings.hint_grass_density",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.grass_density); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.grass_density = chosen.as_number(); },
			 save_graphics},

			{setting_id::grass_height, kind::slider, "settings.row_grass_height", "settings.hint_grass_height",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.grass_height); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.grass_height = chosen.as_number(); },
			 save_graphics},

			// read live by the world draw: unticked, nothing bends the blades and the presses cost nothing
			{setting_id::grass_displacement, kind::toggle, "settings.row_grass_displacement",
			 "settings.hint_grass_displacement", section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.grass_displacement); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.grass_displacement = chosen.as_bool(); },
			 save_graphics},

			// read live by the world draw (HB-0745): High lays the blades out at the window's resolution
			{setting_id::grass_quality, kind::dropdown, "settings.row_grass_quality", "settings.hint_grass_quality",
			 section_quality,
			 [](const settings_bundle& values)
			 { return setting_value::from_index(static_cast<int>(values.graphics.grass_quality_choice)); },
			 [](settings_bundle& values, setting_value chosen)
			 {
				 values.graphics.grass_quality_choice = chosen.as_index() == static_cast<int>(grass_quality::high)
				                                            ? grass_quality::high
				                                            : grass_quality::standard;
			 },
			 save_graphics},

			// read live by the world draw (HB-0905): the ground snow's detail and cost, never where it lies
			{setting_id::snow_intensity, kind::slider, "settings.row_snow_intensity", "settings.hint_snow_intensity",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.snow_intensity); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.snow_intensity = chosen.as_number(); },
			 save_graphics},
		}};

		// --- the Sound tab's specific-sound toggles: one row per sound family; more are added here ------------
		constexpr std::array<entry, 1> sound_entries{{
			{setting_id::angel_summon_sounds, kind::toggle, "settings.row_angel_summon_sounds",
			 "settings.hint_angel_summon_sounds", section_specific_sounds,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.sound.angel_summon_sounds); },
			 [](settings_bundle& values, setting_value chosen) { values.sound.angel_summon_sounds = chosen.as_bool(); },
			 save_sound},
		}};

		constexpr std::array<entry, 16> interface_entries{{
			{setting_id::ui_scale, kind::dropdown, "settings.row_ui_scale", "settings.hint_ui_scale",
			 section_scaling,
			 [](const settings_bundle& values) {
				 return setting_value::from_index(nearest_index_float(ui_scale_presets, values.graphics.ui_scale));
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 assign_preset(ui_scale_presets, chosen, values.graphics.ui_scale);
			 },
			 ui_scale_change, nullptr, true},

			{setting_id::action_bar_scale, kind::slider, "settings.row_bar_scale", "settings.hint_bar_scale",
			 section_scaling,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.action_bar_scale); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.action_bar_scale = chosen.as_number(); },
			 save_graphics, nullptr, true},

			// read live at draw time by the cursor draw, so there is nothing to re-apply - just save it
			{setting_id::cursor_scale, kind::slider, "settings.row_cursor_scale", "settings.hint_cursor_scale",
			 section_scaling,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.cursor_scale); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.cursor_scale = chosen.as_number(); },
			 save_graphics},

			// read live each frame by the game's cursor draw, so there is nothing to re-apply - just save it
			{setting_id::hardware_cursor, kind::toggle, "settings.row_hardware_cursor", "settings.hint_hardware_cursor",
			 section_scaling,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.hardware_cursor); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.hardware_cursor = chosen.as_bool(); },
			 save_graphics},

			// the GPU frame cap is set by the renderer re-apply; the main loop reads the extra input poll live
			{setting_id::reduce_input_lag, kind::toggle, "settings.row_reduce_input_lag", "settings.hint_reduce_input_lag",
			 section_scaling,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.reduce_input_lag); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.reduce_input_lag = chosen.as_bool(); },
			 live_graphics},

			{setting_id::ui_antialiasing, kind::segmented, "settings.row_ui_antialiasing",
			 "settings.hint_ui_antialiasing", section_scaling,
			 [](const settings_bundle& values) { return read_aa_strength(values.graphics.ui_antialiasing); },
			 [](settings_bundle& values, setting_value chosen)
			 { write_aa_strength(chosen, values.graphics.ui_antialiasing); },
			 live_graphics},

			{setting_id::show_minimap, kind::toggle, "settings.row_show_minimap", "settings.hint_show_minimap",
			 section_hud,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.show_minimap); },
			 [](settings_bundle& values, setting_value chosen) { values.game.show_minimap = chosen.as_bool(); },
			 save_game},

			{setting_id::show_stat_values, kind::toggle, "settings.row_show_stat_values",
			 "settings.hint_show_stat_values", section_hud,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.show_stat_values); },
			 [](settings_bundle& values, setting_value chosen) { values.game.show_stat_values = chosen.as_bool(); },
			 save_game},

			{setting_id::show_exp_value, kind::toggle, "settings.row_show_exp_value", "settings.hint_show_exp_value",
			 section_hud,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.show_exp_value); },
			 [](settings_bundle& values, setting_value chosen) { values.game.show_exp_value = chosen.as_bool(); },
			 save_game},

			{setting_id::stat_format, kind::dropdown, "settings.row_stat_format", "settings.hint_stat_format",
			 section_hud,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.stat_format)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.stat_format = static_cast<stat_value_format>(chosen.as_index());
			 },
			 save_game},

			{setting_id::exp_format, kind::dropdown, "settings.row_exp_format", "settings.hint_exp_format",
			 section_hud,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.exp_format)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.exp_format = static_cast<exp_value_format>(chosen.as_index());
			 },
			 save_game},

			{setting_id::fps_readout, kind::dropdown, "settings.row_fps_readout", "settings.hint_fps_readout",
			 section_hud,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.fps_readout)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.fps_readout = static_cast<fps_display>(chosen.as_index());
			 },
			 save_game},

			{setting_id::ground_names, kind::dropdown, "settings.row_ground_names", "settings.hint_ground_names",
			 section_hud,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.ground_names)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.ground_names = static_cast<ground_names_mode>(chosen.as_index());
			 },
			 save_game},

			// the chat log's resize grip, read live; turning it off locks the current size rather than resetting it
			{setting_id::chat_resizable, kind::toggle, "settings.row_chat_resizable",
			 "settings.hint_chat_resizable", section_chat,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.chat_resizable); },
			 [](settings_bundle& values, setting_value chosen) { values.game.chat_resizable = chosen.as_bool(); },
			 save_game},

			// HB-0610: whole px around the shared chat face, read live by every chat surface (chat_message_face.h)
			{setting_id::chat_font_size, kind::slider, "settings.row_chat_font_size", "settings.hint_chat_font_size",
			 section_chat,
			 [](const settings_bundle& values) {
				 const int offset = clamp_chat_font_offset(values.game.chat_font_offset);
				 return setting_value::from_number(static_cast<float>(offset));
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 const int offset = static_cast<int>(std::lround(chosen.as_number()));
				 values.game.chat_font_offset = clamp_chat_font_offset(offset);
			 },
			 save_game},

			// HB-0563: a status feed line when a friend comes online
			{setting_id::friend_online_notice, kind::toggle, "settings.row_friend_online_notice",
			 "settings.hint_friend_online_notice", section_chat,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.friend_online_notice); },
			 [](settings_bundle& values, setting_value chosen) { values.game.friend_online_notice = chosen.as_bool(); },
			 save_game},
		}};

		constexpr std::array<entry, 4> gameplay_entries{{
			// the run LATCH (the Toggle run hotkey drives the same field and saves it too): kept between sessions
			{setting_id::run_toggle, kind::toggle, "settings.row_run_toggle", "settings.hint_run_toggle",
			 section_movement,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.run_toggle); },
			 [](settings_bundle& values, setting_value chosen) { values.game.run_toggle = chosen.as_bool(); },
			 save_game},

			// read live by the world draw (HB-0400): unticked, a walk click leaves no ring and none is baked
			{setting_id::tap_marker, kind::toggle, "settings.row_tap_marker", "settings.hint_tap_marker",
			 section_movement,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.tap_marker); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.tap_marker = chosen.as_bool(); },
			 live_graphics},

			// phrased "don't warn me", so the drop row stores the INVERSE of the field it binds
			{setting_id::dont_warn_drop, kind::toggle, "settings.row_dont_warn_drop", "settings.hint_dont_warn_drop",
			 section_confirmations,
			 [](const settings_bundle& values) { return setting_value::from_bool(!values.game.warn_before_dropping); },
			 [](settings_bundle& values, setting_value chosen) { values.game.warn_before_dropping = !chosen.as_bool(); },
			 save_game},

			{setting_id::dont_warn_sell, kind::toggle, "settings.row_dont_warn_sell", "settings.hint_dont_warn_sell",
			 section_confirmations,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.shop_skip_sell_confirm); },
			 [](settings_bundle& values, setting_value chosen) { values.game.shop_skip_sell_confirm = chosen.as_bool(); },
			 save_game},
		}};

		// read-outs only: no headings, hints or binding (they come from the session and the renderer)
		constexpr std::array<entry, 6> system_entries{{
			{setting_id::info_local_time, kind::info, "settings.info_local_time"},
			{setting_id::info_server_time, kind::info, "settings.info_server_time"},
			{setting_id::info_ping, kind::info, "settings.info_ping"},
			{setting_id::info_renderer, kind::info, "settings.info_renderer"},
			{setting_id::info_resolution, kind::info, "settings.info_resolution"},
			{setting_id::info_window, kind::info, "settings.info_window"},
		}};

#ifdef DEF_CLAUDE_TESTING
		// the dev diagnostics: every row session-only except the shadow copy of the real graphics setting
		constexpr auto debug_entries = std::to_array<entry>({
			{setting_id::debug_perf, kind::toggle, "settings.row_debug_perf", "settings.hint_debug_perf", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_perf); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_perf = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_grid, kind::toggle, "settings.row_debug_grid", "settings.hint_debug_grid", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_grid); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_grid = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_path, kind::toggle, "settings.row_debug_path", "settings.hint_debug_path", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_path); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_path = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_tints, kind::toggle, "settings.row_debug_tints", "settings.hint_debug_tints", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_tints); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_tints = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_object_ids, kind::toggle, "settings.row_debug_object_ids",
			 "settings.hint_debug_object_ids", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_object_ids); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_object_ids = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_object_editor, kind::toggle, "settings.row_debug_object_editor",
			 "settings.hint_debug_object_editor", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_object_editor); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_object_editor = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_teleport_editor, kind::toggle, "settings.row_debug_teleport_editor",
			 "settings.hint_debug_teleport_editor", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_teleport_editor); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_teleport_editor = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_overview, kind::toggle, "settings.row_debug_overview", "settings.hint_debug_overview", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_overview); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_overview = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_free_cam, kind::toggle, "settings.row_debug_free_cam", "settings.hint_debug_free_cam", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_free_cam); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_free_cam = chosen.as_bool(); },
			 session_only},
			// the SAME setting as the Graphics row, repeated for a side-by-side, with that row's binding and applies
			{setting_id::debug_shadow, kind::dropdown, "settings.row_debug_shadow", "settings.hint_debug_shadow", {},
			 read_shadow, write_shadow, live_graphics},
			{setting_id::debug_zoom, kind::dropdown, "settings.row_debug_zoom", "settings.hint_debug_zoom", {},
			 [](const settings_bundle& values) {
				 return setting_value::from_index(nearest_index_float(camera_zoom_presets, values.game.debug_camera_zoom));
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 assign_preset(camera_zoom_presets, chosen, values.game.debug_camera_zoom);
			 },
			 session_only},
			{setting_id::debug_minimap, kind::dropdown, "settings.row_debug_minimap", "settings.hint_debug_minimap", {},
			 [](const settings_bundle& values) {
				 // the field is a plain int (minimap LOD), so it is clamped into the options this row offers
				 return setting_value::from_index(std::clamp(values.game.debug_minimap_zoom, 0, debug_minimap_option_count - 1));
			 },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_minimap_zoom = chosen.as_index(); },
			 session_only},
			{setting_id::debug_light_overlay, kind::toggle, "settings.row_debug_light_overlay",
			 "settings.hint_debug_light_overlay", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_light_overlay); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_light_overlay = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_depth_overlay, kind::toggle, "settings.row_debug_depth_overlay",
			 "settings.hint_debug_depth_overlay", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_depth_overlay); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_depth_overlay = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_depth_lit, kind::toggle, "settings.row_debug_depth_lit",
			 "settings.hint_debug_depth_lit", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_depth_lit); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_depth_lit = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_overexpose, kind::toggle, "settings.row_debug_overexpose",
			 "settings.hint_debug_overexpose", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_overexpose); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_overexpose = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_cloud_occlusion, kind::toggle, "settings.row_debug_cloud_occlusion",
			 "settings.hint_debug_cloud_occlusion", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_cloud_occlusion); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_cloud_occlusion = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_legacy_ambient, kind::toggle, "settings.row_debug_legacy_ambient",
			 "settings.hint_debug_legacy_ambient", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_legacy_ambient); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_legacy_ambient = chosen.as_bool(); },
			 session_only},
			// HB-0396: which upscaler the dialogs' item icons are drawn with, to compare them in game
			{setting_id::debug_item_upscaler, kind::segmented, "settings.row_debug_item_upscaler",
			 "settings.hint_debug_item_upscaler", {},
			 [](const settings_bundle& values) {
				 return setting_value::from_index(
					 std::clamp(values.game.debug_item_upscaler, 0, debug_item_upscaler_option_count - 1));
			 },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_item_upscaler = chosen.as_index(); },
			 item_upscaler_change},
			// HB-0398: which search plans click-to-move, read on each click
			{setting_id::debug_pathfinder, kind::segmented, "settings.row_debug_pathfinder",
			 "settings.hint_debug_pathfinder", {},
			 [](const settings_bundle& values) {
				 return setting_value::from_index(
					 std::clamp(values.game.debug_pathfinder, 0, debug_pathfinder_option_count - 1));
			 },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_pathfinder = chosen.as_index(); },
			 session_only},
			// local only, never sent: moving the slider holds the sky at its time, the button gives it back to the
			// server's clock; the world applies both and mirrors the live sky back (in_game_screen::debug_sky_watch)
			{setting_id::debug_time_of_day, kind::sky_time, "settings.row_debug_time_of_day",
			 "settings.hint_debug_time_of_day", section_debug_sky,
			 [](const settings_bundle& values) { return setting_value::from_number(values.game.debug_sky_time); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.debug_sky_time = chosen.as_number();
				 values.game.debug_sky_held = true;
			 },
			 session_only},
			{setting_id::debug_server_time, kind::action, "settings.row_debug_server_time",
			 "settings.hint_debug_server_time", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_sky_held); },
			 [](settings_bundle& values, setting_value) { values.game.debug_sky_held = false; },
			 session_only, nullptr, false, "settings.button_debug_server_time"},
			{setting_id::debug_light_shafts, kind::toggle, "settings.row_debug_light_shafts",
			 "settings.hint_debug_light_shafts", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_light_shafts); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_light_shafts = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_clouds, kind::toggle, "settings.row_debug_clouds", "settings.hint_debug_clouds", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_clouds); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_clouds = chosen.as_bool(); },
			 session_only},
			// HB-0812: the grass variation A/B, read each frame by the grass pass (unticked rebakes without it)
			{setting_id::debug_grass_variation, kind::toggle, "settings.row_debug_grass_variation",
			 "settings.hint_debug_grass_variation", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_grass_variation); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_grass_variation = chosen.as_bool(); },
			 session_only},
			// HB-0823: the grass look menu, every painter slider live in game; the in-game screen opens and closes it
			{setting_id::debug_grass_look, kind::toggle, "settings.row_debug_grass_look", "settings.hint_debug_grass_look",
			 {}, [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_grass_look); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_grass_look = chosen.as_bool(); },
			 session_only},
			// HB-0884: the press map tinted over the world, read back from the GPU while ticked
			{setting_id::debug_press_overlay, kind::toggle, "settings.row_debug_press_overlay",
			 "settings.hint_debug_press_overlay", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_press_overlay); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_press_overlay = chosen.as_bool(); },
			 session_only},
			// HB-0905: the snow depth in place of the server's, read each frame by the snow pass (0 = the server's)
			{setting_id::debug_snow_depth, kind::slider, "settings.row_debug_snow_depth",
			 "settings.hint_debug_snow_depth", {},
			 [](const settings_bundle& values) { return setting_value::from_number(values.game.debug_snow_depth); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_snow_depth = chosen.as_number(); },
			 session_only},
			// HB-0905: the precipitation in place of the server's, read each frame by the weather (0 = the server's)
			{setting_id::debug_precipitation, kind::slider, "settings.row_debug_precipitation",
			 "settings.hint_debug_precipitation", {},
			 [](const settings_bundle& values) { return setting_value::from_number(values.game.debug_precipitation); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_precipitation = chosen.as_number(); },
			 session_only},
		});
#endif

	} // namespace

	std::span<const entry> entries_of(category which)
	{
		switch (which)
		{
		case category::graphics:
			return graphics_entries;
		case category::user_interface:
			return interface_entries;
		case category::gameplay:
			return gameplay_entries;
		case category::system:
			return system_entries;
		case category::debug:
#ifdef DEF_CLAUDE_TESTING
			return debug_entries;
#else
			return {};
#endif
		case category::sound:
			return sound_entries; // the toggles; the volume rows are generated per channel by each surface
		default:
			return {};
		}
	}

	std::span<const std::string_view> options_for(setting_id which)
	{
		// --- dropdown option lists: the INDEX is the value, so each matches the table that decodes it ----
		// window_mode: windowed / borderless / EXCLUSIVE (only that one takes the monitor over)
		static constexpr std::array<std::string_view, 3> window_mode_options{
			{"settings.opt_window_windowed", "settings.opt_window_borderless", "settings.opt_window_exclusive"}};
		// aspect_mode: letterbox / stretch ("widescreen")
		static constexpr std::array<std::string_view, 2> aspect_options{
			{"settings.opt_aspect_letterbox", "settings.opt_aspect_widescreen"}};
		// shadow_mode: off / crisp / crisp+soft tip / soft
		static constexpr std::array<std::string_view, 4> shadow_options{
			{"settings.opt_shadow_off", "settings.opt_shadow_crisp", "settings.opt_shadow_crisp_soft",
			 "settings.opt_shadow_soft"}};
		// light_tone: warm / neutral
		static constexpr std::array<std::string_view, 2> light_tone_options{
			{"settings.opt_light_warm", "settings.opt_light_neutral"}};
		// grass_quality: standard / high (the index IS the value)
		static constexpr std::array<std::string_view, 2> grass_quality_options{
			{"settings.opt_grass_standard", "settings.opt_grass_high"}};
		// ui_scale_presets: 50 / 75 / 100 / 125 / 150 percent. 175 and 200 are gone with the 150% ceiling.
		static constexpr std::array<std::string_view, 5> ui_scale_options{
			{"settings.opt_scale_50", "settings.opt_scale_75", "settings.opt_scale_100", "settings.opt_scale_125",
			 "settings.opt_scale_150"}};
		static_assert(ui_scale_options.size() == ui_scale_presets.size(),
		              "one option per preset - the index IS the value");
		// stat_value_format: numeric / current-max / percentage
		static constexpr std::array<std::string_view, 3> stat_format_options{
			{"settings.opt_stat_numeric", "settings.opt_stat_current_max", "settings.opt_stat_percent"}};
		// exp_value_format: percentage / remaining / current-next
		static constexpr std::array<std::string_view, 3> exp_format_options{
			{"settings.opt_exp_percent", "settings.opt_exp_next_level", "settings.opt_exp_current_next"}};
		// fps_display: the eight combinations of the current / average / 1%-low lines
		static constexpr std::array<std::string_view, 8> fps_readout_options{
			{"settings.opt_fps_none", "settings.opt_fps_current", "settings.opt_fps_current_avg",
			 "settings.opt_fps_current_avg_low", "settings.opt_fps_current_low", "settings.opt_fps_avg_low",
			 "settings.opt_fps_avg", "settings.opt_fps_low"}};
		// aa_strength_steps: 0 / 10 / 25 / 50 / 75 / 100 percent, for both anti-aliasing rows
		static constexpr std::array<std::string_view, 6> aa_strength_options{
			{"settings.opt_aa_0", "settings.opt_aa_10", "settings.opt_aa_25", "settings.opt_aa_50",
			 "settings.opt_aa_75", "settings.opt_aa_100"}};
		static_assert(aa_strength_options.size() == aa_strength_steps.size(),
		              "one option per strength step - the index IS the value");
		// ground_names_mode: hold / toggle
		static constexpr std::array<std::string_view, 2> ground_names_options{
			{"settings.opt_ground_hold", "settings.opt_ground_toggle"}};
#ifdef DEF_CLAUDE_TESTING
		// camera_zoom_presets: 1.0 / 1.25 / 1.5 / 1.75 / 2.0
		static constexpr std::array<std::string_view, 5> debug_zoom_options{
			{"settings.opt_zoom_100", "settings.opt_zoom_125", "settings.opt_zoom_150", "settings.opt_zoom_175",
			 "settings.opt_zoom_200"}};
		static_assert(debug_zoom_options.size() == camera_zoom_presets.size(),
		              "one option per preset - the index IS the value");
		static constexpr std::array<std::string_view, 3> debug_minimap_options{
			{"settings.opt_minimap_full", "settings.opt_minimap_mid", "settings.opt_minimap_close"}};
		static_assert(debug_minimap_options.size() == debug_minimap_option_count,
		              "the minimap row clamps its stored LOD into this list");
		static constexpr std::array<std::string_view, 5> debug_item_upscaler_options{
			{"settings.opt_upscaler_nearest", "settings.opt_upscaler_sharp_bilinear",
			 "settings.opt_upscaler_sharp_unsharp", "settings.opt_upscaler_scale2x", "settings.opt_upscaler_xbr"}};
		static_assert(debug_item_upscaler_options.size() == debug_item_upscaler_option_count,
		              "one option per item_upscaler_choices entry - the index IS the value");
		static constexpr std::array<std::string_view, 3> debug_pathfinder_options{
			{"settings.opt_path_astar_hashed", "settings.opt_path_astar_flat", "settings.opt_path_jump_point"}};
		static_assert(debug_pathfinder_options.size() == debug_pathfinder_option_count,
		              "one option per path_candidates entry - the index IS the value");
#endif

		switch (which)
		{
		case setting_id::window_mode:
			return window_mode_options;
		case setting_id::aspect_ratio:
			return aspect_options;
		case setting_id::shadows:
			return shadow_options;
		case setting_id::light_tone:
			return light_tone_options;
		case setting_id::grass_quality:
			return grass_quality_options;
		case setting_id::ui_scale:
			return ui_scale_options;
		case setting_id::stat_format:
			return stat_format_options;
		case setting_id::exp_format:
			return exp_format_options;
		case setting_id::fps_readout:
			return fps_readout_options;
		case setting_id::ground_names:
			return ground_names_options;
		case setting_id::world_antialiasing:
		case setting_id::ui_antialiasing:
			return aa_strength_options;
#ifdef DEF_CLAUDE_TESTING
		case setting_id::debug_shadow:
			return shadow_options; // the Graphics row's setting, so its list
		case setting_id::debug_zoom:
			return debug_zoom_options;
		case setting_id::debug_minimap:
			return debug_minimap_options;
		case setting_id::debug_item_upscaler:
			return debug_item_upscaler_options;
		case setting_id::debug_pathfinder:
			return debug_pathfinder_options;
#endif
		default:
			return {}; // not a dropdown, or a list the display supplies at runtime
		}
	}

	std::vector<std::string> option_texts(const entry& def, const runtime_options& display)
	{
		if (def.options != nullptr)
		{
			return def.options(display);
		}
		std::vector<std::string> out;
		for (const std::string_view id : options_for(def.id))
		{
			out.emplace_back(lang::get(id));
		}
		return out;
	}

	std::string_view label_of(category which)
	{
		switch (which)
		{
		case category::system:
			return "settings.tab_system";
		case category::graphics:
			return "settings.tab_graphics";
		case category::user_interface:
			return "settings.tab_interface";
		case category::gameplay:
			return "settings.tab_gameplay";
		case category::sound:
			return "settings.tab_sound";
		case category::hotkeys:
			return "settings.tab_hotkeys";
		case category::debug:
			return "settings.tab_debug";
		default:
			return {};
		}
	}

	std::span<const category> active_categories()
	{
		// display order; DEBUG STAYS LAST: release drops it by shortening this span, so moving it ships the dev tab
		static constexpr std::array<category, 6> all_categories{{category::system, category::graphics,
		                                                         category::user_interface, category::gameplay,
		                                                         category::sound, category::debug}};
		static_assert(all_categories.back() == category::debug,
		              "release hides Debug by dropping the last entry - keep it last");

#ifdef DEF_CLAUDE_TESTING
		return all_categories;
#else
		constexpr std::size_t release_category_count = all_categories.size() - 1;
		return std::span<const category>{all_categories.data(), release_category_count};
#endif
	}

	std::span<const category> in_game_categories()
	{
		// display order; DEBUG STAYS LAST, as in active_categories
		static constexpr std::array<category, 7> all_categories{{category::system, category::graphics,
		                                                         category::user_interface, category::gameplay,
		                                                         category::sound, category::hotkeys, category::debug}};
		static_assert(all_categories.back() == category::debug,
		              "release hides Debug by dropping the last entry - keep it last");

#ifdef DEF_CLAUDE_TESTING
		return all_categories;
#else
		constexpr std::size_t release_category_count = all_categories.size() - 1;
		return std::span<const category>{all_categories.data(), release_category_count};
#endif
	}

} // namespace hb::client::settings_catalog
