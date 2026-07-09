#include "settings_screen.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h"
#include "cover_fit.h"
#include "font.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "particle_system.h"
#include "screen_manager.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_effects.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <format>
#include <numeric>
#include <string>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};
constexpr int view_height = 480;
constexpr std::uint8_t scrim_opacity = 150; // a dim veil over the busy backdrop so the panels read clearly

// chrome bands within the 480-tall UI view (horizontal placement anchors to ui_width())
constexpr int title_y = 20;
constexpr int content_top = 74;
constexpr int content_bottom = 428;
constexpr int side_margin = 28;
constexpr int panel_gap = 14;     // gap between the nav list and the panel
constexpr int sidebar_w = 150;    // the nav column width

// rows inside the panel (sized so a 10-row category fits comfortably)
constexpr int row_h = 26;
constexpr int control_h = 20;
constexpr int row_pad = 6;         // padding inside a panel before the first row
constexpr int panel_inset = 18;    // panel border -> content inset
constexpr int label_col_frac_num = 9; // label column = 9/20 of the panel inner width
constexpr int label_col_frac_den = 20;
constexpr int control_max_w = 188;
constexpr int preview_btn_gap = 8; // gap between a scale control and its inline "Preview" button

// System read-out row ids (resolved to live values at render time)
constexpr int info_local_time = 0;
constexpr int info_server_time = 1;
constexpr int info_ping = 2;
constexpr int info_renderer = 3;
constexpr int info_resolution = 4;
constexpr int info_window = 5;

constexpr std::array<int, 6> fps_cap_presets = {0, 30, 60, 120, 144, 240};
constexpr std::array<float, 7> ui_scale_presets = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
#ifdef DEF_CLAUDE_TESTING
constexpr std::array<float, 5> camera_zoom_presets = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
#endif

// the volume sliders run the full 0..100% in 5% steps (mirrors the in-game Sound tab; the
// volume_fraction / volume_percent mapping lives in sound_settings.h)
constexpr float volume_slider_min = 0.0f;
constexpr float volume_slider_max = 1.0f;
constexpr float volume_slider_step = 0.05f;
// per-channel label ids (lang.json), indexed by sound_channel
constexpr std::array<std::string_view, sound_channel_count> channel_label_ids = {
	"settings.sound_ambiance", "settings.sound_effect", "settings.sound_music", "settings.sound_ui"};
// gap between the inline mute checkbox and the channel label (matches the toggle's own label gap)
constexpr int checkbox_label_gap = 8;

std::string resolution_label(int w, int h)
{
	const int g = std::max(1, std::gcd(w, h));
	const int rw = w / g;
	const int rh = h / g;
	std::string tag;
	if (rw == 4 && rh == 3) tag = "4:3";
	else if (rw == 16 && rh == 9) tag = "16:9";
	else if (rw == 16 && rh == 10) tag = "16:10";
	else if (rw == 5 && rh == 4) tag = "5:4";
	else if (rw == 3 && rh == 2) tag = "3:2";
	else if (rw == 21 && rh == 9) tag = "21:9";
	else tag = std::to_string(rw) + ":" + std::to_string(rh);
	return std::to_string(w) + " x " + std::to_string(h) + " (" + tag + ")";
}

int nearest_index_int(const std::array<int, 6>& table, int value)
{
	for (std::size_t i = 0; i < table.size(); ++i)
	{
		if (table[i] == value)
		{
			return static_cast<int>(i);
		}
	}
	return 0;
}

template <std::size_t N>
int nearest_index_float(const std::array<float, N>& table, float value)
{
	int best = 0;
	float best_dist = std::abs(table[0] - value);
	for (std::size_t i = 1; i < table.size(); ++i)
	{
		const float d = std::abs(table[i] - value);
		if (d < best_dist)
		{
			best_dist = d;
			best = static_cast<int>(i);
		}
	}
	return best;
}

int window_mode_index(const graphics_settings& g)
{
	if (g.mode != window_mode::borderless_fullscreen)
	{
		return 0;
	}
	return g.aspect == aspect_mode::stretch ? 2 : 1;
}

std::string local_time_string()
{
	const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	std::tm broken{};
	localtime_s(&broken, &now);
	char buffer[32] = {};
	std::snprintf(buffer, sizeof buffer, "%04d-%02d-%02d  %02d:%02d:%02d", broken.tm_year + 1900,
	              broken.tm_mon + 1, broken.tm_mday, broken.tm_hour, broken.tm_min, broken.tm_sec);
	return buffer;
}

// the wall lanterns in the 16:9 settings backdrop (1920x1080), in SOURCE-IMAGE pixels; the glow follows the
// image through the cover fit. (Estimated from the art; tweak if a glow sits off a flame.)
struct lantern
{
	int image_x = 0;
	int image_y = 0;
	double phase = 0.0;
};
constexpr std::array<lantern, 3> lanterns{{
	{300, 220, 0.0},
	{1090, 430, 1.7},
	{1300, 470, 3.1},
}};

constexpr int glow_texture_size = 128;
constexpr color flame_color{255, 240, 180, 255};
constexpr double glow_min_intensity = 0.35;
constexpr double glow_max_intensity = 0.7;
constexpr double glow_image_radius = 210.0;
constexpr double glow_radius_jitter = 0.12;

} // namespace

settings_screen::settings_screen(screen_context& context, bool start_in_scale_preview,
                                 std::string_view start_category)
	: screen(context)
{
	graphics_settings& g = m_context.graphics;

	// --- graphics controls (mirror settings_dialog) ---
	m_resolutions = m_context.target.supported_resolutions();
	const std::pair<int, int> current{g.output_width, g.output_height};
	if (current.first >= 640 && current.second >= 480 &&
	    std::find(m_resolutions.begin(), m_resolutions.end(), current) == m_resolutions.end())
	{
		m_resolutions.push_back(current);
		std::sort(m_resolutions.begin(), m_resolutions.end());
	}
	std::vector<std::string> resolution_labels;
	int res_index = 0;
	for (std::size_t i = 0; i < m_resolutions.size(); ++i)
	{
		resolution_labels.push_back(resolution_label(m_resolutions[i].first, m_resolutions[i].second));
		if (m_resolutions[i] == current)
		{
			res_index = static_cast<int>(i);
		}
	}
	m_resolution.set_options(std::move(resolution_labels));
	m_resolution.set_selected(res_index);
	m_resolution.set_visible_count(8);

	m_window_mode.set_options({"Windowed", "Borderless letterbox", "Borderless widescreen"});
	m_window_mode.set_selected(window_mode_index(g));
	m_shadow.set_options({"Off", "Crisp", "Crisp + soft tip", "Soft"});
	m_shadow.set_selected(static_cast<int>(g.shadow));
	m_fps_cap.set_options({"Uncapped", "30 FPS", "60 FPS", "120 FPS", "144 FPS", "240 FPS"});
	m_fps_cap.set_selected(nearest_index_int(fps_cap_presets, g.fps_cap));
	m_bar_scale.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
	m_bar_scale.set_value(g.action_bar_scale);
	m_ui_scale.set_options({"50%", "75%", "100%", "125%", "150%", "175%", "200%"});
	m_ui_scale.set_visible_count(5);
	m_ui_scale.set_selected(nearest_index_float(ui_scale_presets, g.ui_scale));
	m_cursor_scale.set_range(min_cursor_scale, max_cursor_scale, cursor_scale_step);
	m_cursor_scale.set_value(g.cursor_scale);
	m_vsync.set_value(g.vsync);
	m_antialiasing.set_value(g.antialiasing);

	// the preview's two track bars mirror the action-bar and UI scales (same ranges/steps as their controls)
	m_preview_bar.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
	m_preview_bar.set_value(g.action_bar_scale);
	m_preview_ui.set_range(min_ui_scale, max_ui_scale, ui_scale_step);
	m_preview_ui.set_value(g.ui_scale);

	// --- game controls ---
	m_show_values.set_value(m_context.game.show_stat_values);
	m_stat_format.set_options({"Numeric", "Current/Max", "Percentage"});
	m_stat_format.set_selected(static_cast<int>(m_context.game.stat_format));
	m_show_exp_value.set_value(m_context.game.show_exp_value);
	m_exp_format.set_options({"Percentage", "Next level", "Current / Next"});
	m_exp_format.set_selected(static_cast<int>(m_context.game.exp_format));
	m_fps.set_options({"None", "FPS", "FPS, Average", "FPS, Average, 1%", "FPS, 1%", "Average, 1%", "Average",
	                   "1%"});
	m_fps.set_selected(static_cast<int>(m_context.game.fps));
	m_fps.set_visible_count(8);
	m_show_minimap.set_value(m_context.game.show_minimap);

	// --- sound controls (mirror the in-game Sound tab) ---
	m_master_volume.set_range(volume_slider_min, volume_slider_max, volume_slider_step);
	m_master_volume.set_value(volume_fraction(m_context.sound.master_volume));
	m_master_mute.set_value(m_context.sound.master_muted);
	for (int channel = 0; channel < sound_channel_count; ++channel)
	{
		m_channel_volume[channel].set_range(volume_slider_min, volume_slider_max, volume_slider_step);
		m_channel_volume[channel].set_value(volume_fraction(m_context.sound.channel_volume[channel]));
		m_channel_mute[channel].set_value(m_context.sound.channel_muted[channel]);
	}

#ifdef DEF_CLAUDE_TESTING
	m_debug_perf.set_value(m_context.game.debug_perf);
	m_debug_grid.set_value(m_context.game.debug_grid);
	m_debug_path.set_value(m_context.game.debug_path);
	m_debug_tints.set_value(m_context.game.debug_tints);
	m_debug_overview.set_value(m_context.game.debug_overview);
	m_debug_free_cam.set_value(m_context.game.debug_free_cam);
	m_debug_run.set_value(m_context.game.run_toggle);
	m_debug_shadow.set_options({"Off", "Crisp", "Crisp + soft tip", "Soft"});
	m_debug_shadow.set_selected(static_cast<int>(g.shadow));
	m_debug_zoom.set_options({"1.0x", "1.25x", "1.5x", "1.75x", "2.0x"});
	m_debug_zoom.set_selected(nearest_index_float(camera_zoom_presets, m_context.game.debug_camera_zoom));
	m_debug_minimap.set_options({"Full map", "Mid", "Zoomed in"});
	m_debug_minimap.set_selected(std::clamp(m_context.game.debug_minimap_zoom, 0, 2));
#endif

	m_glow = make_glow(m_context.target, glow_texture_size);
	m_glow_size = glow_texture_size;
	int out_w = 0, out_h = 0;
	m_context.target.get_output_size(out_w, out_h);
	build_effects(out_w, out_h);

#ifdef DEF_CLAUDE_TESTING
	// capture hooks: open straight into the scale preview (the track bars were synced to the live
	// scales above) or onto a named category, so pages can be screenshotted unattended
	m_preview_mode = start_in_scale_preview;
	if (start_category == "sound")
	{
		m_selected = category::sound;
	}
#else
	static_cast<void>(start_in_scale_preview);
	static_cast<void>(start_category);
#endif
}

std::string_view settings_screen::category_label(category cat) const
{
	switch (cat)
	{
	case category::graphics: return "Graphics";
	case category::game: return "Game";
	case category::sound: return lang::get("settings.tab_sound");
	case category::system: return "System";
	case category::debug: return "Debug";
	default: return "";
	}
}

std::vector<settings_screen::category> settings_screen::active_categories() const
{
	std::vector<category> cats{category::graphics, category::game, category::sound, category::system};
#ifdef DEF_CLAUDE_TESTING
	cats.push_back(category::debug);
#endif
	return cats;
}

std::vector<settings_screen::setting_row> settings_screen::category_rows(category cat)
{
	std::vector<setting_row> rows;
	switch (cat)
	{
	case category::graphics:
		rows.push_back({"VSync", &m_vsync, nullptr, nullptr, -1});
		rows.push_back({"Anti-aliasing", &m_antialiasing, nullptr, nullptr, -1});
		rows.push_back({"Shadows", nullptr, &m_shadow, nullptr, -1});
		rows.push_back({"FPS cap", nullptr, &m_fps_cap, nullptr, -1});
		rows.push_back({"Action-bar size", nullptr, nullptr, &m_bar_scale, -1, true});
		rows.push_back({"UI scale", nullptr, &m_ui_scale, nullptr, -1, true});
		rows.push_back({"Cursor size", nullptr, nullptr, &m_cursor_scale, -1});
		rows.push_back({"Resolution", nullptr, &m_resolution, nullptr, -1});
		rows.push_back({"Display mode", nullptr, &m_window_mode, nullptr, -1});
		break;
	case category::game:
		rows.push_back({"Show stat values", &m_show_values, nullptr, nullptr, -1});
		rows.push_back({"Value format", nullptr, &m_stat_format, nullptr, -1});
		rows.push_back({"Show exp value", &m_show_exp_value, nullptr, nullptr, -1});
		rows.push_back({"Exp value format", nullptr, &m_exp_format, nullptr, -1});
		rows.push_back({"FPS read-out", nullptr, &m_fps, nullptr, -1});
		rows.push_back({"Show minimap", &m_show_minimap, nullptr, nullptr, -1});
		break;
	case category::sound:
	{
		// [mute checkbox] [label] [slider] per row; every row (master included) carries a mute box in
		// the leftmost column, so the whole page reads as one grid. Master's mute is the global gate.
		const int mute_col = m_context.ui_widgets[ui_widgets::content_box]
		                         .get_frame(ui_widgets::checkbox_box)
		                         .logical_width() +
		                     checkbox_label_gap;
		rows.push_back({.label = lang::get("settings.sound_master"), .sld = &m_master_volume,
		                .mute = &m_master_mute, .label_indent = mute_col});
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			rows.push_back({.label = lang::get(channel_label_ids[static_cast<std::size_t>(channel)]),
			                .sld = &m_channel_volume[channel], .mute = &m_channel_mute[channel],
			                .label_indent = mute_col});
		}
		break;
	}
	case category::system:
		rows.push_back({"Local time", nullptr, nullptr, nullptr, info_local_time});
		rows.push_back({"Server time", nullptr, nullptr, nullptr, info_server_time});
		rows.push_back({"Ping", nullptr, nullptr, nullptr, info_ping});
		rows.push_back({"Renderer", nullptr, nullptr, nullptr, info_renderer});
		rows.push_back({"Resolution", nullptr, nullptr, nullptr, info_resolution});
		rows.push_back({"Window", nullptr, nullptr, nullptr, info_window});
		break;
	case category::debug:
#ifdef DEF_CLAUDE_TESTING
		rows.push_back({"Performance overlay", &m_debug_perf, nullptr, nullptr, -1});
		rows.push_back({"Tile grid", &m_debug_grid, nullptr, nullptr, -1});
		rows.push_back({"Path overlay", &m_debug_path, nullptr, nullptr, -1});
		rows.push_back({"Tile tints", &m_debug_tints, nullptr, nullptr, -1});
		rows.push_back({"Map overview", &m_debug_overview, nullptr, nullptr, -1});
		rows.push_back({"Free camera", &m_debug_free_cam, nullptr, nullptr, -1});
		rows.push_back({"Run", &m_debug_run, nullptr, nullptr, -1});
		rows.push_back({"Shadows", nullptr, &m_debug_shadow, nullptr, -1});
		rows.push_back({"Camera zoom", nullptr, &m_debug_zoom, nullptr, -1});
		rows.push_back({"Minimap zoom", nullptr, &m_debug_minimap, nullptr, -1});
#endif
		break;
	default:
		break;
	}
	return rows;
}

int settings_screen::sound_channel_of(const setting_row& row) const
{
	for (int channel = 0; channel < sound_channel_count; ++channel)
	{
		if (row.sld == &m_channel_volume[channel] || row.mute == &m_channel_mute[channel])
		{
			return channel;
		}
	}
	return -1;
}

void settings_screen::commit_display()
{
	graphics_settings& g = m_context.graphics;
	const auto [w, h] = m_resolutions[static_cast<std::size_t>(m_resolution.selected())];
	g.output_width = w;
	g.output_height = h;
	clamp_output_resolution(g.output_width, g.output_height);
	const int wm = m_window_mode.selected();
	g.mode = (wm == 0) ? window_mode::windowed : window_mode::borderless_fullscreen;
	g.aspect = (wm == 1) ? aspect_mode::letterbox : aspect_mode::stretch;
	if (m_context.apply_display_settings)
	{
		m_context.apply_display_settings();
	}
	m_context.target.apply_settings(g);
	if (m_context.persist_graphics_settings)
	{
		m_context.persist_graphics_settings();
	}
}

void settings_screen::apply_change(const setting_row& row)
{
	graphics_settings& g = m_context.graphics;
	game_settings& gm = m_context.game;
	const auto persist_g = [&]() {
		if (m_context.persist_graphics_settings)
		{
			m_context.persist_graphics_settings();
		}
	};
	const auto persist_game = [&]() {
		if (m_context.persist_game_settings)
		{
			m_context.persist_game_settings();
		}
	};
	const auto apply_graphics = [&]() {
		m_context.target.apply_settings(g);
		persist_g();
	};
	const auto apply_sound = [&]() {
		// live-apply into the mixer (playing voices adopt the new mix immediately), then persist
		if (m_context.apply_audio_settings)
		{
			m_context.apply_audio_settings();
		}
		if (m_context.persist_sound_settings)
		{
			m_context.persist_sound_settings();
		}
	};

	if (row.tog == &m_vsync) { g.vsync = m_vsync.value(); apply_graphics(); }
	else if (row.tog == &m_antialiasing) { g.antialiasing = m_antialiasing.value(); apply_graphics(); }
	else if (row.drop == &m_shadow) { g.shadow = static_cast<shadow_mode>(m_shadow.selected()); apply_graphics(); }
	else if (row.drop == &m_fps_cap)
	{
		g.fps_cap = fps_cap_presets[static_cast<std::size_t>(m_fps_cap.selected())];
		apply_graphics();
	}
	else if (row.sld == &m_bar_scale) { g.action_bar_scale = m_bar_scale.value(); persist_g(); }
	else if (row.sld == &m_cursor_scale) { g.cursor_scale = m_cursor_scale.value(); persist_g(); }
	else if (row.drop == &m_ui_scale)
	{
		g.ui_scale = ui_scale_presets[static_cast<std::size_t>(m_ui_scale.selected())];
		if (m_context.apply_ui_scale)
		{
			m_context.apply_ui_scale();
		}
		apply_graphics();
	}
	else if (row.drop == &m_resolution || row.drop == &m_window_mode) { commit_display(); }
	else if (row.tog == &m_show_values) { gm.show_stat_values = m_show_values.value(); persist_game(); }
	else if (row.drop == &m_stat_format)
	{
		gm.stat_format = static_cast<stat_value_format>(m_stat_format.selected());
		persist_game();
	}
	else if (row.tog == &m_show_exp_value) { gm.show_exp_value = m_show_exp_value.value(); persist_game(); }
	else if (row.drop == &m_exp_format)
	{
		gm.exp_format = static_cast<exp_value_format>(m_exp_format.selected());
		persist_game();
	}
	else if (row.drop == &m_fps) { gm.fps = static_cast<fps_display>(m_fps.selected()); persist_game(); }
	else if (row.tog == &m_show_minimap) { gm.show_minimap = m_show_minimap.value(); persist_game(); }
	else if (row.sld == &m_master_volume || row.mute == &m_master_mute)
	{
		// the master row hosts both its slider and the global-mute checkbox; applying both is
		// idempotent, so whichever fired the settings end up matching the widgets
		m_context.sound.master_volume = volume_percent(m_master_volume.value());
		m_context.sound.master_muted = m_master_mute.value();
		apply_sound();
	}
	else if (const int channel = sound_channel_of(row); channel >= 0)
	{
		// a channel row hosts both its slider and its inline mute; applying both is idempotent, so
		// whichever control fired, the settings end up matching the widgets
		if (row.sld != nullptr)
		{
			m_context.sound.channel_volume[channel] = volume_percent(row.sld->value());
		}
		if (row.mute != nullptr)
		{
			m_context.sound.channel_muted[channel] = row.mute->value();
		}
		apply_sound();
	}
#ifdef DEF_CLAUDE_TESTING
	else if (row.tog == &m_debug_perf) { gm.debug_perf = m_debug_perf.value(); }
	else if (row.tog == &m_debug_grid) { gm.debug_grid = m_debug_grid.value(); }
	else if (row.tog == &m_debug_path) { gm.debug_path = m_debug_path.value(); }
	else if (row.tog == &m_debug_tints) { gm.debug_tints = m_debug_tints.value(); }
	else if (row.tog == &m_debug_overview) { gm.debug_overview = m_debug_overview.value(); }
	else if (row.tog == &m_debug_free_cam) { gm.debug_free_cam = m_debug_free_cam.value(); }
	else if (row.tog == &m_debug_run) { gm.run_toggle = m_debug_run.value(); }
	else if (row.drop == &m_debug_shadow)
	{
		g.shadow = static_cast<shadow_mode>(m_debug_shadow.selected());
		apply_graphics();
	}
	else if (row.drop == &m_debug_zoom)
	{
		gm.debug_camera_zoom = camera_zoom_presets[static_cast<std::size_t>(m_debug_zoom.selected())];
	}
	else if (row.drop == &m_debug_minimap) { gm.debug_minimap_zoom = m_debug_minimap.selected(); }
#endif
}

//-----------------------------------------------------------------------------
// row layout / render / events
//-----------------------------------------------------------------------------

void settings_screen::layout_rows(const rect& area, const std::vector<setting_row>& rows)
{
	const int label_col = area.width * label_col_frac_num / label_col_frac_den;
	const int control_w = std::min(control_max_w, area.width - label_col);
	const int preview_btn_w = m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_s_normal)
	                              .logical_width();
	int y = area.y + row_pad;
	for (const setting_row& row : rows)
	{
		// a scale row leaves room after its control for the inline "Preview" button
		const int cw = row.has_preview ? control_w - preview_btn_w - preview_btn_gap : control_w;
		const int control_y = y + (row_h - control_h) / 2;
		if (row.tog != nullptr)
		{
			row.tog->set_bounds(rect{area.x, y, area.width, row_h});
		}
		else if (row.drop != nullptr)
		{
			row.drop->set_bounds(rect{area.x + label_col, control_y, cw, control_h});
		}
		else if (row.sld != nullptr)
		{
			row.sld->set_bounds(rect{area.x + label_col, control_y, cw, control_h});
		}
		if (row.mute != nullptr)
		{
			// the inline mute checkbox owns only its leading column, leaving the slider's hits alone
			row.mute->set_bounds(rect{area.x, y, row.label_indent, row_h});
		}
		y += row_h;
	}
}

void settings_screen::render_rows(renderer& target, const rect& area, const std::vector<setting_row>& rows)
{
	sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
	font& body = m_context.font_regular;
	const int label_col = area.width * label_col_frac_num / label_col_frac_den;
	int y = area.y + row_pad;
	for (const setting_row& row : rows)
	{
		if (row.tog != nullptr)
		{
			row.tog->render(target, kit, body, row.label);
		}
		else if (row.drop != nullptr || row.sld != nullptr)
		{
			if (row.mute != nullptr)
			{
				row.mute->render(target, kit, body, {}); // the bare inline box; the label follows it
			}
			const int label_y = y + (row_h - body.get_line_height()) / 2;
			body.draw_text_shadowed(target, row.label, area.x + row.label_indent, label_y,
			                        ui_colors::gold_label, ui_colors::text_shadow);
			if (row.drop != nullptr)
			{
				row.drop->render_closed(target, kit, body);
			}
			else
			{
				row.sld->render(target, kit, body);
			}
			if (row.has_preview)
			{
				const rect b = preview_btn_rect(row);
				const bool hover = b.contains(m_context.mouse_x, m_context.mouse_y);
				draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_label, b,
				                "Preview", ui_widgets::kit_btn_s_normal, hover, false);
			}
		}
		else if (row.info_id >= 0)
		{
			const int label_y = y + (row_h - body.get_line_height()) / 2;
			body.draw_text_shadowed(target, row.label, area.x, label_y, ui_colors::gold_label,
			                        ui_colors::text_shadow);
			std::string value;
			switch (row.info_id)
			{
			case info_local_time: value = local_time_string(); break;
			case info_server_time: value = m_context.session.has_server_time ? "(in-world)" : "Not connected"; break;
			case info_ping: value = "-"; break; // only meaningful in-world; the front-end is not connected
			case info_renderer: value = std::string(m_context.target.get_backend_name()); break;
			case info_resolution:
				value = std::to_string(m_context.graphics.output_width) + " x " +
				        std::to_string(m_context.graphics.output_height);
				break;
			case info_window:
				value = m_context.graphics.mode == window_mode::windowed ? "Windowed" : "Borderless";
				break;
			default: break;
			}
			body.draw_text(target, value, area.x + label_col, label_y, ui_colors::panel_body);
		}
		y += row_h;
	}
}

void settings_screen::render_popups(renderer& target, const std::vector<setting_row>& rows)
{
	sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
	font& body = m_context.font_regular;
	for (const setting_row& row : rows)
	{
		if (row.drop != nullptr)
		{
			row.drop->render_popup(target, kit, body);
		}
	}
}

bool settings_screen::any_popup_open(const std::vector<setting_row>& rows) const
{
	for (const setting_row& row : rows)
	{
		if (row.drop != nullptr && row.drop->is_open())
		{
			return true;
		}
	}
	return false;
}

bool settings_screen::route_rows(const event& incoming, const std::vector<setting_row>& rows)
{
	// an open dropdown's list is drawn on top (and may open upward over the rows above it): give it the event
	// exclusively so a control it overlaps can never steal the click (the same rule as the in-game window)
	for (const setting_row& row : rows)
	{
		if (row.drop != nullptr && row.drop->is_open())
		{
			bool changed = false;
			if (row.drop->handle_event(incoming, changed) && changed)
			{
				apply_change(row);
			}
			return true;
		}
	}
	for (const setting_row& row : rows)
	{
		bool changed = false;
		if (row.tog != nullptr && row.tog->handle_event(incoming, changed))
		{
			if (changed) apply_change(row);
			return true;
		}
		if (row.mute != nullptr && row.mute->handle_event(incoming, changed))
		{
			if (changed) apply_change(row);
			return true;
		}
		if (row.drop != nullptr && row.drop->handle_event(incoming, changed))
		{
			if (changed) apply_change(row);
			return true;
		}
		if (row.sld != nullptr && row.sld->handle_event(incoming, changed))
		{
			if (changed) apply_change(row);
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// chrome geometry
//-----------------------------------------------------------------------------

rect settings_screen::back_button_rect() const
{
	const hb::shared::sprite_sheet::sprite_frame f =
		m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
	const int ui_w = m_context.target.ui_width();
	return rect{(ui_w - f.logical_width()) / 2, content_bottom + 16, f.logical_width(), f.logical_height()};
}

rect settings_screen::sidebar_item_rect(std::size_t index) const
{
	return rect{side_margin, content_top + static_cast<int>(index) * (row_h + 2), sidebar_w, row_h};
}

rect settings_screen::panel_rect() const
{
	const int ui_w = m_context.target.ui_width();
	const int panel_x = side_margin + sidebar_w + panel_gap;
	return rect{panel_x, content_top, ui_w - side_margin - panel_x, content_bottom - content_top};
}

rect settings_screen::preview_btn_rect(const setting_row& row) const
{
	if (!row.has_preview)
	{
		return rect{0, 0, 0, 0};
	}
	const rect ctrl = (row.sld != nullptr) ? row.sld->bounds() : row.drop->bounds();
	if (ctrl.width <= 0)
	{
		return rect{0, 0, 0, 0};
	}
	const hb::shared::sprite_sheet::sprite_frame f =
		m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_s_normal);
	return rect{ctrl.x + ctrl.width + preview_btn_gap, ctrl.y + (ctrl.height - f.logical_height()) / 2,
	            f.logical_width(), f.logical_height()};
}

//-----------------------------------------------------------------------------
// the full-screen scale preview
//-----------------------------------------------------------------------------

namespace
{
constexpr int preview_dialog_w = 340; // a representative dialog native size (the in-game windows' footprint)
constexpr int preview_dialog_h = 260;
constexpr int preview_dialog_cy = 242; // the dialog's centre y, between the track-bar strip and the action bar
} // namespace

rect settings_screen::preview_bar_rect() const
{
	const int ui_w = m_context.target.ui_width();
	const float s = effective_action_bar_scale(m_context.graphics.action_bar_scale);
	const hb::shared::sprite_sheet::sprite_frame hud =
		m_context.ui_widgets[ui_widgets::hud].get_frame(ui_widgets::hud_background);
	const int hw = hud.logical_width() > 0 ? hud.logical_width() : 640;
	const int hh = hud.logical_height() > 0 ? hud.logical_height() : 82;
	const int w = static_cast<int>(static_cast<float>(hw) * s);
	const int h = static_cast<int>(static_cast<float>(hh) * s);
	return rect{ui_w / 2 - w / 2, view_height - h, w, h}; // bottom-anchored + centred, like the in-game HUD
}

rect settings_screen::preview_dialog_rect() const
{
	const int ui_w = m_context.target.ui_width();
	const float s = effective_ui_scale(m_context.graphics.ui_scale);
	const int w = static_cast<int>(static_cast<float>(preview_dialog_w) * s);
	const int h = static_cast<int>(static_cast<float>(preview_dialog_h) * s);
	return rect{ui_w / 2 - w / 2, preview_dialog_cy - h / 2, w, h};
}

rect settings_screen::preview_done_rect() const
{
	const hb::shared::sprite_sheet::sprite_frame f =
		m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
	const int ui_w = m_context.target.ui_width();
	return rect{ui_w - side_margin - f.logical_width(), title_y + 2, f.logical_width(), f.logical_height()};
}

rect settings_screen::preview_slider_rect(int index) const
{
	// the two track bars sit side by side in a strip near the top, centred on the window
	const int ui_w = m_context.target.ui_width();
	constexpr int label_w = 122;
	constexpr int slider_w = 210;
	constexpr int slot_gap = 40;
	const int slot = label_w + slider_w;
	const int total = 2 * slot + slot_gap;
	const int start = (ui_w - total) / 2;
	const int x = start + index * (slot + slot_gap) + label_w;
	return rect{x, title_y + 28, slider_w, control_h};
}

void settings_screen::render_preview(renderer& target)
{
	sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
	font& body = m_context.font_regular;
	const int ui_w = m_context.target.ui_width();
	const int line_h = body.get_line_height();

	body.draw_text_shadowed(target, "Set the action-bar and UI sizes with the track bars - shown at in-game size",
	                        side_margin, title_y, ui_colors::gold_label, ui_colors::text_shadow);
	draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_label, preview_done_rect(),
	                lang::get("settings.back"), ui_widgets::kit_btn_l_normal, m_done_hover != 0, false);

	// the sample dialog at ui_scale, drawn at its native size and scaled about its centre - exactly the way
	// the in-game dialog windows scale, so this is their true size
	{
		const float s = effective_ui_scale(m_context.graphics.ui_scale);
		const rect native{ui_w / 2 - preview_dialog_w / 2, preview_dialog_cy - preview_dialog_h / 2,
		                  preview_dialog_w, preview_dialog_h};
		target.push_scale_about(s, ui_w / 2, preview_dialog_cy);
		draw_content_box(target, kit, native,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .bottom_ornament = true});
		draw_content_box_title(target, kit, native, m_context.font_medieval, "Window");
		for (int i = 0; i < 3; ++i)
		{
			const int ry = native.y + 64 + i * 34;
			body.draw_text(target, "Example setting", native.x + 28, ry, ui_colors::gold_label);
			target.fill_rect(rect{native.x + 200, ry - 3, 130, 20}, color{30, 28, 34, 235});
		}
		target.pop_scale();
	}

	// the action bar at action_bar_scale - the wooden bar plus the portrait + status inset, at the in-game
	// bottom-centre footprint (hud_background is drawn first, then the inset pieces positioned within it)
	const rect b = preview_bar_rect();
	sprite& hud = m_context.ui_widgets[ui_widgets::hud];
	const float bs = b.width / 640.0f; // HUD-local -> preview-bar scale (the HUD is authored 640 wide)
	hud.draw_scaled(target, ui_widgets::hud_background, b);
	const auto inset = [&](int local_x, int local_y, std::size_t frame) {
		const hb::shared::sprite_sheet::sprite_frame f = hud.get_frame(frame);
		hud.draw_scaled(target, frame,
		                rect{b.x + static_cast<int>(local_x * bs), b.y + static_cast<int>(local_y * bs),
		                     static_cast<int>(f.logical_width() * bs), static_cast<int>(f.logical_height() * bs)});
	};
	inset(29, 12, ui_widgets::hud_portrait_frame);
	inset(257, 21, ui_widgets::hud_status_area);

	// label the action bar (the sample window already carries its own "Window" title plate)
	body.draw_text_shadowed(target, "Action bar", b.x, b.y - line_h - 2, ui_colors::gold_title,
	                        ui_colors::text_shadow);

	// the two track bars in a dim strip near the top (kept on top so they stay legible over the scene)
	target.fill_rect(rect{0, title_y + 22, ui_w, control_h + 12}, color{14, 16, 22, 210});
	m_preview_bar.set_bounds(preview_slider_rect(0));
	m_preview_ui.set_bounds(preview_slider_rect(1));
	const auto track = [&](slider& s, std::string_view text) {
		const rect bnd = s.bounds();
		body.draw_text_shadowed(target, text, bnd.x - 122, bnd.y + (control_h - line_h) / 2,
		                        ui_colors::gold_label, ui_colors::text_shadow);
		s.render(target, kit, body);
	};
	track(m_preview_bar, "Action bar size");
	track(m_preview_ui, "UI scale");
}

void settings_screen::layout_current()
{
	const rect p = panel_rect();
	const rect inner{p.x + panel_inset, p.y + panel_inset, p.width - 2 * panel_inset, p.height - 2 * panel_inset};
	layout_rows(inner, category_rows(m_selected));
}

//-----------------------------------------------------------------------------
// events
//-----------------------------------------------------------------------------

void settings_screen::handle_event(const event& incoming)
{
	if (m_preview_mode)
	{
		// the two track bars adjust the scales live, syncing the settings-page slider / dropdown
		m_preview_bar.set_bounds(preview_slider_rect(0));
		m_preview_ui.set_bounds(preview_slider_rect(1));
		bool changed = false;
		if (m_preview_bar.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_context.graphics.action_bar_scale = m_preview_bar.value();
				m_bar_scale.set_value(m_preview_bar.value());
				if (m_context.persist_graphics_settings)
				{
					m_context.persist_graphics_settings();
				}
			}
			return;
		}
		if (m_preview_ui.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_context.graphics.ui_scale = m_preview_ui.value();
				m_ui_scale.set_selected(nearest_index_float(ui_scale_presets, m_preview_ui.value()));
				if (m_context.apply_ui_scale)
				{
					m_context.apply_ui_scale(); // re-bake the dialog fonts so the sample window stays crisp
				}
				m_context.target.apply_settings(m_context.graphics);
				if (m_context.persist_graphics_settings)
				{
					m_context.persist_graphics_settings();
				}
			}
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			m_preview_mode = false;
			return;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_done_hover = preview_done_rect().contains(incoming.x, incoming.y) ? 1 : 0;
			return;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    preview_done_rect().contains(incoming.x, incoming.y))
		{
			m_context.audio.play_ui_click();
			m_preview_mode = false;
			return;
		}
		return; // swallow everything else while previewing
	}

	layout_current();

	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		go_back();
		return;
	}

	// route the selected category's controls first (an open list must win over the nav / Back behind it)
	const std::vector<setting_row> rows = category_rows(m_selected);
	if (route_rows(incoming, rows))
	{
		return;
	}
	if (any_popup_open(rows))
	{
		return; // a list is open: a click-away just closed it; swallow the rest
	}

	// an inline "Preview" button (the scale rows) opens the full-screen scale preview
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		for (const setting_row& row : rows)
		{
			if (row.has_preview && preview_btn_rect(row).contains(incoming.x, incoming.y))
			{
				m_context.audio.play_ui_click();
				m_preview_mode = true;
				m_preview_bar.set_value(m_context.graphics.action_bar_scale); // sync the track bars to current
				m_preview_ui.set_value(m_context.graphics.ui_scale);
				return;
			}
		}
	}

	if (incoming.type == event_type::mouse_move)
	{
		m_back_hover = back_button_rect().contains(incoming.x, incoming.y) ? 1 : 0;
		return;
	}
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		if (back_button_rect().contains(incoming.x, incoming.y))
		{
			m_context.audio.play_ui_click();
			go_back();
			return;
		}
		const std::vector<category> cats = active_categories();
		for (std::size_t i = 0; i < cats.size(); ++i)
		{
			if (sidebar_item_rect(i).contains(incoming.x, incoming.y))
			{
				m_selected = cats[i];
				return;
			}
		}
	}
}

void settings_screen::go_back()
{
	m_context.manager.set_screen<main_menu_screen>();
}

//-----------------------------------------------------------------------------
// update + effects
//-----------------------------------------------------------------------------

void settings_screen::update(double step_seconds)
{
	m_elapsed += step_seconds;
	if (m_dust)
	{
		m_dust->update(step_seconds);
	}
}

void settings_screen::build_effects(int out_w, int out_h)
{
	if (out_w <= 0 || out_h <= 0)
	{
		return;
	}
	const float scale = static_cast<float>(out_h) / static_cast<float>(view_height);
	const float area_ratio =
		static_cast<float>(out_w) * static_cast<float>(out_h) / (640.0f * static_cast<float>(view_height));
	particle_config dust;
	dust.bounds = rect{0, 0, out_w, out_h};
	dust.count = static_cast<int>(40.0f * area_ratio + 0.5f);
	dust.drift_x = -34.0f * scale;
	dust.swirl_amplitude = 12.0f * scale;
	dust.swirl_frequency = 0.014f / scale;
	dust.size_min = 1.1f * scale;
	dust.size_max = 2.8f * scale;
	dust.edge_fade = 70.0f * scale;
	dust.trail_spacing = 2.5f * scale;
	m_dust = std::make_unique<particle_system>(m_context.target, dust);
	m_fx_out_w = out_w;
	m_fx_out_h = out_h;
}

//-----------------------------------------------------------------------------
// render
//-----------------------------------------------------------------------------

void settings_screen::render(renderer& target)
{
	layout_current();
	target.clear(background_color);

	sprite& backdrop = m_context.ui_screens[ui_screens::settings];
	backdrop.draw_screen_cover(target, 0);

	int out_w = 0, out_h = 0;
	target.get_output_size(out_w, out_h);
	if (out_w != m_fx_out_w || out_h != m_fx_out_h)
	{
		build_effects(out_w, out_h);
	}
	const hb::shared::sprite_sheet::sprite_frame bg = backdrop.get_frame(0);
	const cover_fit fit = compute_cover_fit(bg.width, bg.height, out_w, out_h);

	// lantern glows + dust + a dim veil all draw in OUTPUT space (full window), behind the UI
	target.begin_overlay();
	if (m_glow)
	{
		for (const lantern& light : lanterns)
		{
			const double f = flicker(m_elapsed, light.phase);
			const double intensity = glow_min_intensity + (glow_max_intensity - glow_min_intensity) * f;
			const double radius =
				glow_image_radius * fit.scale() * (1.0 - glow_radius_jitter + 2.0 * glow_radius_jitter * f);
			const float center_x = fit.to_output_x(static_cast<float>(light.image_x));
			const float center_y = fit.to_output_y(static_cast<float>(light.image_y));
			const color tint{flame_color.r, flame_color.g, flame_color.b,
			                 static_cast<std::uint8_t>(intensity * 255.0 + 0.5)};
			target.draw_tinted_scaled_additive(*m_glow, rect{0, 0, m_glow_size, m_glow_size},
			                                   static_cast<float>(center_x - radius),
			                                   static_cast<float>(center_y - radius),
			                                   static_cast<float>(2.0 * radius), static_cast<float>(2.0 * radius),
			                                   tint);
		}
	}
	if (m_dust)
	{
		m_dust->render(target);
	}
	target.end_overlay();
	// the dim veil over the whole window so the panel / preview reads clearly over the lit wall
	target.fill_output(color{6, 8, 12, scrim_opacity});

	if (m_preview_mode)
	{
		render_preview(target);
	}
	else
	{
		render_content(target);
	}
}

void settings_screen::render_content(renderer& target)
{
	sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
	font& body = m_context.font_regular;
	const int ui_w = m_context.target.ui_width();

	// the title plate, centred at the top, and the Back button at the bottom
	draw_standalone_title_plate(target, kit, m_context.font_medieval, lang::get("settings.title"), ui_w / 2,
	                            title_y + content_box_label_height(kit), 0);
	draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_label, back_button_rect(),
	                lang::get("settings.back"), ui_widgets::kit_btn_l_normal, m_back_hover != 0, false);

	// the left category nav: the selected entry lit with a gold edge
	const std::vector<category> cats = active_categories();
	for (std::size_t i = 0; i < cats.size(); ++i)
	{
		const rect item = sidebar_item_rect(i);
		const bool on = cats[i] == m_selected;
		target.fill_rect(item, on ? color{60, 52, 40, 220} : color{24, 22, 28, 170});
		target.fill_rect(rect{item.x, item.y, 3, item.height}, on ? ui_colors::gold_label : color{50, 46, 54, 180});
		body.draw_text_shadowed(target, category_label(cats[i]), item.x + 12,
		                        item.y + (item.height - body.get_line_height()) / 2,
		                        on ? ui_colors::gold_title : ui_colors::panel_body, ui_colors::text_shadow);
	}

	// the wide panel with the selected category's rows
	const rect panel = panel_rect();
	draw_content_box(target, kit, panel,
	                 content_box_style{.thick_frame = true, .header = 0, .show_label = false,
	                                   .bottom_ornament = false});
	const rect inner{panel.x + panel_inset, panel.y + panel_inset, panel.width - 2 * panel_inset,
	                 panel.height - 2 * panel_inset};
	const std::vector<setting_row> rows = category_rows(m_selected);
	render_rows(target, inner, rows);
	render_popups(target, rows); // dropdown lists last, on top of the panel
}

} // namespace hb::client
