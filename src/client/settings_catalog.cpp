#include "settings_catalog.h"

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
#include <vector>

namespace hb::client::settings_catalog
{
	namespace
	{

		// Labels are lang.json IDS, not text. Both surfaces used to hand-list their own literals, which is
		// how they drifted apart in wording as well as content - the same setting read "UI Scale" in-game
		// and "UI scale" in the front end, "Show values" versus "Show stat values", "FPS" versus "FPS
		// read-out". One id per setting removes the possibility.
		// Entries are stored GROUPED BY SECTION and in display order - a surface draws a heading whenever
		// the section changes. Sections read as the question a player is answering: how the window is set
		// up, how big they read it at, how pretty it is.
		constexpr std::string_view section_display = "settings.section_display";
		constexpr std::string_view section_interface = "settings.section_interface";
		constexpr std::string_view section_quality = "settings.section_quality";
		constexpr std::string_view section_numeric = "settings.section_numeric";
		constexpr std::string_view section_confirmations = "settings.section_confirmations";

		// --- the side-effect sets the rows below carry --------------------------------------------------
		// Named once so a row declares an intent ("this one live-applies") rather than re-spelling a bitmask,
		// and so a whole class of rows can be read at a glance down the table.
		// A renderer re-apply then a save: what every cheap graphics row does the moment it changes.
		constexpr apply_flags live_graphics = apply_flags::reapply_display | apply_flags::persist_graphics;
		// A save alone - for a row the draw path reads live every frame, so there is nothing to re-apply.
		constexpr apply_flags save_graphics = apply_flags::persist_graphics;
		constexpr apply_flags save_game = apply_flags::persist_game;
		// A display-MODE row: the real window is re-made first, then the renderer re-applied and the choice saved.
		constexpr apply_flags display_mode_change = apply_flags::resize_window | live_graphics;
		// The UI scale re-bakes the dialog font atlases at the new density before the re-apply.
		constexpr apply_flags ui_scale_change = apply_flags::rebake_fonts | live_graphics;
		// Dev view-state: flipped live and deliberately never persisted (it must not leak into client.json).
		constexpr apply_flags session_only = apply_flags::none;

		// --- index <-> value tables -----------------------------------------------------------------------
		// These sit BESIDE the option-id lists they decode on purpose: option i means the i-th entry here, and
		// the two lived in separate files (once per surface) where nothing stopped them drifting into two
		// different values for the same visible label.

		// the UI-scale dropdown presets (the action-bar and cursor scales use sliders instead); 100% = native.
		// The list STOPS AT 150% (max_ui_scale, graphics_settings.h): 175% and 200% were dropped because the
		// chat block overflowed the 480-tall view at 200% with the emoji picker open. A stored value from an
		// older config is clamped to max_ui_scale on load and then lands on the nearest entry below, so a stale
		// 1.75 / 2.0 resolves to this list's last option rather than falling off it.
		constexpr std::array<float, 5> ui_scale_presets = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f};

		// the stored refresh rate meaning "leave the display at whatever rate it is running" (option 0)
		constexpr int unlimited_refresh_rate = 0;

#ifdef DEF_CLAUDE_TESTING
		// the dev Debug-tab camera-zoom dropdown presets (the quarter steps the 'z' key cycles through)
		constexpr std::array<float, 5> camera_zoom_presets = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
		// how many minimap LOD choices that row offers - the stored value is a plain int (it is also driven by
		// the +/- keys and the wheel), so the row clamps it into the options it actually lists
		constexpr int debug_minimap_option_count = 3;
#endif

		// The index of the preset closest to a stored float. A scale is stored as the VALUE, not the option,
		// so a config written by hand (or by an older build with a different preset list) still lands on the
		// nearest offered choice instead of falling back to the first.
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

		// --- runtime option lists -------------------------------------------------------------------------
		// Two rows do not have a static option list: the resolution and refresh-rate choices come from the
		// DISPLAY. The surface hands the raw values in (runtime_options) and these turn them into option text,
		// so the wording still lives here with the rest of the labels rather than once per surface.

		// a human label for a resolution, e.g. "1920 x 1080 (16:9)" - the aspect tag names the common ratios and
		// falls back to the reduced w:h for anything unusual.
		std::string resolution_label(int width, int height)
		{
			const int divisor = std::max(1, std::gcd(width, height));
			const int ratio_w = width / divisor;
			const int ratio_h = height / divisor;
			std::string tag;
			if (ratio_w == 4 && ratio_h == 3) tag = "4:3";
			else if (ratio_w == 16 && ratio_h == 9) tag = "16:9";
			else if (ratio_w == 16 && ratio_h == 10) tag = "16:10";
			else if (ratio_w == 5 && ratio_h == 4) tag = "5:4";
			else if (ratio_w == 3 && ratio_h == 2) tag = "3:2";
			else if (ratio_w == 21 && ratio_h == 9) tag = "21:9";
			else tag = std::to_string(ratio_w) + ":" + std::to_string(ratio_h);
			return std::to_string(width) + " x " + std::to_string(height) + " (" + tag + ")";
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
				                  : std::vformat(lang::get("settings.value_hz"), std::make_format_args(rate)));
			}
			return out;
		}

		// --- the table ------------------------------------------------------------------------------------
		// Each row carries its label, its control, its hint, its section AND its binding, so a mismatch is
		// visible on one line instead of living in three files. The read/write pairs are CAPTURELESS lambdas,
		// which convert to plain function pointers - the table stays constexpr, with no allocation and no
		// std::function anywhere.

		constexpr std::array<entry, 13> graphics_entries{{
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

			// Aspect is its own setting rather than being folded into the window mode. The player's pick is
			// stored as-is; "windowed implies stretch" is applied by the renderer, not written back here.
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

			{setting_id::ui_scale, kind::dropdown, "settings.row_ui_scale", "settings.hint_ui_scale",
			 section_interface,
			 [](const settings_bundle& values) {
				 return setting_value::from_index(nearest_index_float(ui_scale_presets, values.graphics.ui_scale));
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 const std::size_t index = static_cast<std::size_t>(std::max(0, chosen.as_index()));
				 if (index < ui_scale_presets.size())
				 {
					 values.graphics.ui_scale = ui_scale_presets[index];
				 }
			 },
			 ui_scale_change, nullptr, true},

			{setting_id::bar_scale, kind::slider, "settings.row_bar_scale", "settings.hint_bar_scale",
			 section_interface,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.action_bar_scale); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.action_bar_scale = chosen.as_number(); },
			 save_graphics, nullptr, true},

			// read live at draw time by the cursor draw, so there is nothing to re-apply - just save it
			{setting_id::cursor_scale, kind::slider, "settings.row_cursor_scale", "settings.hint_cursor_scale",
			 section_interface,
			 [](const settings_bundle& values) { return setting_value::from_number(values.graphics.cursor_scale); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.cursor_scale = chosen.as_number(); },
			 save_graphics},

			{setting_id::antialiasing, kind::toggle, "settings.row_antialiasing", "settings.hint_antialiasing",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.antialiasing); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.antialiasing = chosen.as_bool(); },
			 live_graphics},

			{setting_id::shadows, kind::dropdown, "settings.row_shadows", "settings.hint_shadows", section_quality,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.graphics.shadow)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.graphics.shadow = static_cast<shadow_mode>(chosen.as_index());
			 },
			 live_graphics},

			// the world draw reads the flag every frame, so nothing renderer-side re-applies - the re-apply here is
			// what persists the choice
			{setting_id::tree_sway, kind::toggle, "settings.row_tree_sway", "settings.hint_tree_sway",
			 section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.tree_sway); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.tree_sway = chosen.as_bool(); },
			 live_graphics},

			// BESIDE TREE SWAY, and the same shape (.claude/design/plans/spells.md 4.80): the body draw reads the flag every
			// frame. It turns an invisible body's RIPPLE on and off and nothing else - the translucency is the
			// status's, so an unticked box still draws an invisible ally faint and steady.
			{setting_id::invisibility_ripple, kind::toggle, "settings.row_invisibility_ripple",
			 "settings.hint_invisibility_ripple", section_quality,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.graphics.invisibility_ripple); },
			 [](settings_bundle& values, setting_value chosen) { values.graphics.invisibility_ripple = chosen.as_bool(); },
			 live_graphics},

			// The floating damage numbers' face: ticked = the decorative script (the 1999 look), unticked = the
			// plain bold UI font. Same shape again - the damage draw picks the face every frame. This row REPLACED
			// an undocumented 'u' hotkey that silently persisted the same field, which is how a config ended up
			// with the decorative face off and nobody could say why.
			{setting_id::ornate_damage_numbers, kind::toggle, "settings.row_ornate_damage_numbers",
			 "settings.hint_ornate_damage_numbers", section_quality,
			 [](const settings_bundle& values) {
				 return setting_value::from_bool(values.graphics.damage_numbers_decorative);
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 values.graphics.damage_numbers_decorative = chosen.as_bool();
			 },
			 live_graphics},
		}};

		constexpr std::array<entry, 10> game_entries{{
			{setting_id::show_minimap, kind::toggle, "settings.row_show_minimap", "settings.hint_show_minimap",
			 section_interface,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.show_minimap); },
			 [](settings_bundle& values, setting_value chosen) { values.game.show_minimap = chosen.as_bool(); },
			 save_game},

			{setting_id::show_stat_values, kind::toggle, "settings.row_show_stat_values",
			 "settings.hint_show_stat_values", section_interface,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.show_stat_values); },
			 [](settings_bundle& values, setting_value chosen) { values.game.show_stat_values = chosen.as_bool(); },
			 save_game},

			{setting_id::show_exp_value, kind::toggle, "settings.row_show_exp_value", "settings.hint_show_exp_value",
			 section_interface,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.show_exp_value); },
			 [](settings_bundle& values, setting_value chosen) { values.game.show_exp_value = chosen.as_bool(); },
			 save_game},

			{setting_id::ground_names, kind::dropdown, "settings.row_ground_names", "settings.hint_ground_names",
			 section_interface,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.ground_names)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.ground_names = static_cast<ground_names_mode>(chosen.as_index());
			 },
			 save_game},

			// The chat log's resize grip. The overlay reads this live every frame, so there is nothing to
			// re-apply - just save it. Turning it OFF locks the current size rather than resetting it.
			{setting_id::chat_resizable, kind::toggle, "settings.row_chat_resizable",
			 "settings.hint_chat_resizable", section_interface,
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.chat_resizable); },
			 [](settings_bundle& values, setting_value chosen) { values.game.chat_resizable = chosen.as_bool(); },
			 save_game},

			{setting_id::stat_format, kind::dropdown, "settings.row_stat_format", "settings.hint_stat_format",
			 section_numeric,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.stat_format)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.stat_format = static_cast<stat_value_format>(chosen.as_index());
			 },
			 save_game},

			{setting_id::exp_format, kind::dropdown, "settings.row_exp_format", "settings.hint_exp_format",
			 section_numeric,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.exp_format)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.exp_format = static_cast<exp_value_format>(chosen.as_index());
			 },
			 save_game},

			{setting_id::fps_readout, kind::dropdown, "settings.row_fps_readout", "settings.hint_fps_readout",
			 section_numeric,
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.game.fps)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.game.fps = static_cast<fps_display>(chosen.as_index());
			 },
			 save_game},

			// Both confirmation rows are phrased as "don't warn me", so the CHECKED box means the warning is
			// off - the drop row stores the inverse of the field it binds, which is precisely the kind of
			// mismatch that belongs on the row itself rather than in a handler two files away.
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

		// System is all read-outs of one kind, so it carries no headings - there is nothing to separate - and no
		// hints: each row's own label already names exactly what the value beside it is. They carry no binding
		// either: a read-out is not a setting, and what it shows comes from the session and the renderer rather
		// than from the config (see each surface's System page).
		constexpr std::array<entry, 6> system_entries{{
			{setting_id::info_local_time, kind::info, "settings.info_local_time"},
			{setting_id::info_server_time, kind::info, "settings.info_server_time"},
			{setting_id::info_ping, kind::info, "settings.info_ping"},
			{setting_id::info_renderer, kind::info, "settings.info_renderer"},
			{setting_id::info_resolution, kind::info, "settings.info_resolution"},
			{setting_id::info_window, kind::info, "settings.info_window"},
		}};

#ifdef DEF_CLAUDE_TESTING
		// The dev diagnostics. Every row here is SESSION-ONLY (session_only = no applies, no save) except the
		// shadow copy, which is the same real graphics setting the Graphics tab carries and behaves like it.
		constexpr std::array<entry, 17> debug_entries{{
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
			{setting_id::debug_overview, kind::toggle, "settings.row_debug_overview", "settings.hint_debug_overview", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_overview); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_overview = chosen.as_bool(); },
			 session_only},
			{setting_id::debug_free_cam, kind::toggle, "settings.row_debug_free_cam", "settings.hint_debug_free_cam", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.debug_free_cam); },
			 [](settings_bundle& values, setting_value chosen) { values.game.debug_free_cam = chosen.as_bool(); },
			 session_only},
			// the run LATCH (Ctrl+R) - gameplay state, not a diagnostic, but it lives on this tab with the keys
			{setting_id::debug_run, kind::toggle, "settings.row_debug_run", "settings.hint_debug_run", {},
			 [](const settings_bundle& values) { return setting_value::from_bool(values.game.run_toggle); },
			 [](settings_bundle& values, setting_value chosen) { values.game.run_toggle = chosen.as_bool(); },
			 session_only},
			// the SAME setting as the Graphics row, repeated here for a quick side-by-side - so it shares that
			// row's binding and its applies rather than holding a second copy that could drift
			{setting_id::debug_shadow, kind::dropdown, "settings.row_debug_shadow", "settings.hint_debug_shadow", {},
			 [](const settings_bundle& values) { return setting_value::from_index(static_cast<int>(values.graphics.shadow)); },
			 [](settings_bundle& values, setting_value chosen) {
				 values.graphics.shadow = static_cast<shadow_mode>(chosen.as_index());
			 },
			 live_graphics},
			{setting_id::debug_zoom, kind::dropdown, "settings.row_debug_zoom", "settings.hint_debug_zoom", {},
			 [](const settings_bundle& values) {
				 return setting_value::from_index(nearest_index_float(camera_zoom_presets, values.game.debug_camera_zoom));
			 },
			 [](settings_bundle& values, setting_value chosen) {
				 const std::size_t index = static_cast<std::size_t>(std::max(0, chosen.as_index()));
				 if (index < camera_zoom_presets.size())
				 {
					 values.game.debug_camera_zoom = camera_zoom_presets[index];
				 }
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
		}};
#endif

		// --- dropdown option lists -------------------------------------------------------------------------
		// lang.json ids, in the order the control lists them. The INDEX is the value (option i -> the i-th enum
		// value or preset), so these are ordered to match the tables above that decode them.
		// window_mode: windowed / borderless fullscreen / EXCLUSIVE fullscreen. Only the last takes the
		// monitor over (window::apply_display_mode); the aspect is its own setting now, not folded in here.
		constexpr std::array<std::string_view, 3> window_mode_options{
			{"settings.opt_window_windowed", "settings.opt_window_borderless", "settings.opt_window_exclusive"}};
		// aspect_mode: letterbox / stretch ("widescreen")
		constexpr std::array<std::string_view, 2> aspect_options{
			{"settings.opt_aspect_letterbox", "settings.opt_aspect_widescreen"}};
		// shadow_mode: off / crisp / crisp+soft tip / soft
		constexpr std::array<std::string_view, 4> shadow_options{
			{"settings.opt_shadow_off", "settings.opt_shadow_crisp", "settings.opt_shadow_crisp_soft",
			 "settings.opt_shadow_soft"}};
		// ui_scale_presets: 50 / 75 / 100 / 125 / 150 percent. 175 and 200 are gone with the 150% ceiling.
		constexpr std::array<std::string_view, 5> ui_scale_options{
			{"settings.opt_scale_50", "settings.opt_scale_75", "settings.opt_scale_100", "settings.opt_scale_125",
			 "settings.opt_scale_150"}};
		static_assert(ui_scale_options.size() == ui_scale_presets.size(),
		              "one option per preset - the index IS the value");
		// stat_value_format: numeric / current-max / percentage
		constexpr std::array<std::string_view, 3> stat_format_options{
			{"settings.opt_stat_numeric", "settings.opt_stat_current_max", "settings.opt_stat_percent"}};
		// exp_value_format: percentage / remaining / current-next
		constexpr std::array<std::string_view, 3> exp_format_options{
			{"settings.opt_exp_percent", "settings.opt_exp_next_level", "settings.opt_exp_current_next"}};
		// fps_display: the eight combinations of the current / average / 1%-low lines
		constexpr std::array<std::string_view, 8> fps_readout_options{
			{"settings.opt_fps_none", "settings.opt_fps_current", "settings.opt_fps_current_avg",
			 "settings.opt_fps_current_avg_low", "settings.opt_fps_current_low", "settings.opt_fps_avg_low",
			 "settings.opt_fps_avg", "settings.opt_fps_low"}};
		// ground_names_mode: hold / toggle
		constexpr std::array<std::string_view, 2> ground_names_options{
			{"settings.opt_ground_hold", "settings.opt_ground_toggle"}};
#ifdef DEF_CLAUDE_TESTING
		// camera_zoom_presets: 1.0 / 1.25 / 1.5 / 1.75 / 2.0
		constexpr std::array<std::string_view, 5> debug_zoom_options{
			{"settings.opt_zoom_100", "settings.opt_zoom_125", "settings.opt_zoom_150", "settings.opt_zoom_175",
			 "settings.opt_zoom_200"}};
		static_assert(debug_zoom_options.size() == camera_zoom_presets.size(),
		              "one option per preset - the index IS the value");
		constexpr std::array<std::string_view, 3> debug_minimap_options{
			{"settings.opt_minimap_full", "settings.opt_minimap_mid", "settings.opt_minimap_close"}};
		static_assert(debug_minimap_options.size() == debug_minimap_option_count,
		              "the minimap row clamps its stored LOD into this list");
#endif

		// Display order. DEBUG MUST STAY LAST: release drops it by shortening this span rather than holding
		// a second list, so moving it would silently ship the dev tab.
		constexpr std::array<category, 5> all_categories{
			{category::system, category::graphics, category::game, category::sound, category::debug}};
		static_assert(all_categories.back() == category::debug,
		              "release hides Debug by dropping the last entry - keep it last");
		constexpr std::size_t release_category_count = all_categories.size() - 1;

	} // namespace

	std::span<const entry> entries_of(category which)
	{
		switch (which)
		{
		case category::graphics:
			return graphics_entries;
		case category::game:
			return game_entries;
		case category::system:
			return system_entries;
		case category::debug:
#ifdef DEF_CLAUDE_TESTING
			return debug_entries;
#else
			return {};
#endif
		case category::sound:
		default:
			return {}; // generated per channel by each surface - see the header
		}
	}

	std::span<const std::string_view> options_for(setting_id which)
	{
		switch (which)
		{
		case setting_id::window_mode:
			return window_mode_options;
		case setting_id::aspect_ratio:
			return aspect_options;
		case setting_id::shadows:
			return shadow_options;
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
#ifdef DEF_CLAUDE_TESTING
		// the Debug shadow row is the SAME setting as the Graphics one, repeated for quick comparison, so it
		// shares its list rather than holding a second copy that could drift
		case setting_id::debug_shadow:
			return shadow_options;
		case setting_id::debug_zoom:
			return debug_zoom_options;
		case setting_id::debug_minimap:
			return debug_minimap_options;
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
		case category::game:
			return "settings.tab_game";
		case category::sound:
			return "settings.tab_sound";
		case category::debug:
			return "settings.tab_debug";
		default:
			return {};
		}
	}

	std::span<const category> active_categories()
	{
#ifdef DEF_CLAUDE_TESTING
		return all_categories;
#else
		return std::span<const category>{all_categories.data(), release_category_count};
#endif
	}

} // namespace hb::client::settings_catalog
