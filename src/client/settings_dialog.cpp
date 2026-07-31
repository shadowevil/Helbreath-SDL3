#include "settings_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h"
#include "font.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <format>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
namespace
{

constexpr int row_h = 28;
constexpr int control_h = 20;
constexpr int label_col = 128;   // left column for a dropdown's label
constexpr int control_max_w = 176;
constexpr int row_pad = 6;       // top padding before the first row
constexpr int apply_w = 53;      // kit_btn_m width
constexpr int apply_h = 18;
constexpr int footer_pad = 6;    // padding around the Apply button in the fixed footer band
// the System-tab session buttons: Switch Character (kit_btn_xl, wide enough for the long label) then Logout
// (kit_btn_l), anchored bottom-LEFT of the footer
constexpr int switch_btn_w = 118; // kit_btn_xl width
constexpr int switch_btn_h = 18;
constexpr int logout_btn_w = 74;  // kit_btn_l width
constexpr int logout_btn_h = 17;
constexpr int session_btn_gap = 8; // gap between the two System buttons

constexpr std::array<int, 6> fps_cap_presets = {0, 30, 60, 120, 144, 240};

// a human label for a resolution, e.g. "1920 x 1080 (16:9)" - the aspect tag names the common ratios and
// falls back to the reduced w:h for anything unusual.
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

// the UI-scale dropdown presets (the action-bar and cursor scales use sliders instead); 100% = native
constexpr std::array<float, 7> ui_scale_presets = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};

// the volume sliders run the full 0..100% in 5% steps (the slider widget's readout shows value*100;
// the volume_fraction / volume_percent mapping lives in sound_settings.h)
constexpr float volume_slider_min = 0.0f;
constexpr float volume_slider_max = 1.0f;
constexpr float volume_slider_step = 0.05f;
// per-channel label ids (lang.json), indexed by sound_channel
constexpr std::array<std::string_view, sound_channel_count> channel_label_ids = {
	"settings.sound_ambiance", "settings.sound_effect", "settings.sound_music", "settings.sound_ui"};
// gap between the inline mute checkbox and the channel label (matches the toggle's own label gap)
constexpr int checkbox_label_gap = 8;

// the width of the sound rows' leading mute-checkbox column: box art + gap. Every sound-row label
// (master included, though it has no checkbox) indents past it so the column reads as a grid.
[[nodiscard]] int mute_column_width(screen_context& ctx)
{
	const auto box_frame = ctx.ui_widgets[ui_widgets::content_box].get_frame(ui_widgets::checkbox_box);
	return box_frame.logical_width() + checkbox_label_gap;
}

#ifdef DEF_CLAUDE_TESTING
// the dev Debug-tab camera-zoom dropdown presets (the quarter steps the 'z' key cycles through)
constexpr std::array<float, 5> camera_zoom_presets = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
#endif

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

// the window-mode dropdown folds the aspect into the fullscreen choices (aspect only affects fullscreen):
// 0 windowed, 1 borderless letterbox, 2 borderless widescreen (stretch). Windowed is always 4:3.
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

} // namespace

settings_dialog::settings_dialog(screen_context& ctx)
	: closable_dialog(dialog_id::settings, "Settings", dialog_tier::normal)
{
	set_size(360, 340); // tall enough for the Debug tab's ten rows (and less scrolling on Graphics)
	// centre on the whole window (ui_width wide), not the 4:3 sub-view; the UI logical height is fixed at 480
	center_in(ctx.target.ui_width(), 480);

	// the resolution list is detected from the display; always include the current output so it stays
	// selectable even if the adapter did not enumerate that exact size
	m_resolutions = ctx.target.supported_resolutions();
	const std::pair<int, int> current{ctx.graphics.output_width, ctx.graphics.output_height};
	if (current.first >= 640 && current.second >= 480 &&
	    std::find(m_resolutions.begin(), m_resolutions.end(), current) == m_resolutions.end())
	{
		m_resolutions.push_back(current);
		std::sort(m_resolutions.begin(), m_resolutions.end());
	}
	std::vector<std::string> resolution_labels;
	std::string detected;
	for (const auto& [w, h] : m_resolutions)
	{
		resolution_labels.push_back(resolution_label(w, h));
		detected += (detected.empty() ? "" : ", ") + std::to_string(w) + "x" + std::to_string(h);
	}
	m_resolution.set_options(std::move(resolution_labels));
	int res_index = 0;
	for (std::size_t i = 0; i < m_resolutions.size(); ++i)
	{
		if (m_resolutions[i] == current)
		{
			res_index = static_cast<int>(i);
		}
	}
	m_resolution.set_selected(res_index);
	m_resolution.set_visible_count(8); // the detected list is long - show a compact window and scroll the rest
	hb::log::info("settings: {} display resolutions detected ({})", m_resolutions.size(), detected);

	m_window_mode.set_options({"Windowed", "Borderless letterbox", "Borderless widescreen"});
	m_window_mode.set_selected(window_mode_index(ctx.graphics));


	m_shadow.set_options({"Off", "Crisp", "Crisp + soft tip", "Soft"});
	m_shadow.set_selected(static_cast<int>(ctx.graphics.shadow));

	m_fps_cap.set_options({"Uncapped", "30 FPS", "60 FPS", "120 FPS", "144 FPS", "240 FPS"});
	m_fps_cap.set_selected(nearest_index_int(fps_cap_presets, ctx.graphics.fps_cap));

	m_bar_scale.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
	m_bar_scale.set_value(ctx.graphics.action_bar_scale);
	// staged behind Apply (re-bakes fonts) like the resolution
	m_ui_scale.set_options({"50%", "75%", "100%", "125%", "150%", "175%", "200%"});
	m_ui_scale.set_visible_count(5); // scroll if the list is taller than this
	m_ui_scale.set_selected(nearest_index_float(ui_scale_presets, ctx.graphics.ui_scale));
	m_committed_ui_scale = m_ui_scale.selected();
	m_cursor_scale.set_range(min_cursor_scale, max_cursor_scale, cursor_scale_step);
	m_cursor_scale.set_value(ctx.graphics.cursor_scale);

	m_vsync.set_value(ctx.graphics.vsync);
	m_antialiasing.set_value(ctx.graphics.antialiasing);
	m_tree_sway.set_value(ctx.graphics.tree_sway);
	m_light_screen_blend.set_value(ctx.graphics.light_screen_blend);

	m_show_values.set_value(ctx.game.show_stat_values);
	m_stat_format.set_options({"Numeric", "Current/Max", "Percentage"});
	m_stat_format.set_selected(static_cast<int>(ctx.game.stat_format));
	m_show_exp_value.set_value(ctx.game.show_exp_value);
	m_exp_format.set_options({"Percentage", "Next level", "Current / Next"});
	m_exp_format.set_selected(static_cast<int>(ctx.game.exp_format));
	// the FPS read-out: one option per combination of the three lines, in the dropdown's listed order
	m_fps.set_options({"None", "FPS", "FPS, Average", "FPS, Average, 1%", "FPS, 1%", "Average, 1%", "Average",
	                   "1%"});
	m_fps.set_selected(static_cast<int>(ctx.game.fps));
	m_fps.set_visible_count(8); // show all eight at once
	m_show_minimap.set_value(ctx.game.show_minimap);
	m_ground_names.set_options({"While holding Alt", "Toggle with Alt"});
	m_ground_names.set_selected(static_cast<int>(ctx.game.ground_names));
	m_dont_warn_drop.set_value(!ctx.game.warn_before_dropping);
	m_dont_warn_sell.set_value(ctx.game.shop_skip_sell_confirm);

	// sound: a volume slider + mute checkbox per row (master's mute is the global gate), seeded from
	// the live mixer settings
	m_master_volume.set_range(volume_slider_min, volume_slider_max, volume_slider_step);
	m_master_volume.set_value(volume_fraction(ctx.sound.master_volume));
	m_master_mute.set_value(ctx.sound.master_muted);
	for (int channel = 0; channel < sound_channel_count; ++channel)
	{
		m_channel_volume[channel].set_range(volume_slider_min, volume_slider_max, volume_slider_step);
		m_channel_volume[channel].set_value(volume_fraction(ctx.sound.channel_volume[channel]));
		m_channel_mute[channel].set_value(ctx.sound.channel_muted[channel]);
	}

#ifdef DEF_CLAUDE_TESTING
	m_debug_perf.set_value(ctx.game.debug_perf);
	m_debug_grid.set_value(ctx.game.debug_grid);
	m_debug_path.set_value(ctx.game.debug_path);
	m_debug_tints.set_value(ctx.game.debug_tints);
	m_debug_object_ids.set_value(ctx.game.debug_object_ids);
	m_debug_overview.set_value(ctx.game.debug_overview);
	m_debug_free_cam.set_value(ctx.game.debug_free_cam);
	m_debug_run.set_value(ctx.game.run_toggle);
	m_debug_shadow.set_options({"Off", "Crisp", "Crisp + soft tip", "Soft"});
	m_debug_shadow.set_selected(static_cast<int>(ctx.graphics.shadow));
	m_debug_zoom.set_options({"1.0x", "1.25x", "1.5x", "1.75x", "2.0x"});
	m_debug_zoom.set_selected(nearest_index_float(camera_zoom_presets, ctx.game.debug_camera_zoom));
	m_debug_minimap.set_options({"Full map", "Mid", "Zoomed in"});
	m_debug_minimap.set_selected(std::clamp(ctx.game.debug_minimap_zoom, 0, 2));
	// the sky is server-owned now; what remains here is diagnostics - the overlay read-out, and the
	// lighting rework's A/B gate
	m_debug_light_overlay.set_value(ctx.game.debug_light_overlay);
	m_debug_depth_overlay.set_value(ctx.game.debug_depth_overlay);
	m_debug_depth_lit.set_value(ctx.game.debug_depth_lit);
	m_debug_overexpose.set_value(ctx.game.debug_overexpose);
	m_debug_cloud_occlusion.set_value(ctx.game.debug_cloud_occlusion);
	m_debug_legacy_ambient.set_value(ctx.game.debug_legacy_ambient);
#endif

	m_committed_res = m_resolution.selected();
	m_committed_mode = m_window_mode.selected();
}

void settings_dialog::set_session_actions(std::function<void()> on_switch_character, std::function<void()> on_logout)
{
	m_on_switch_character = std::move(on_switch_character);
	m_on_logout = std::move(on_logout);
}

std::vector<std::string> settings_dialog::tab_labels() const
{
	std::vector<std::string> labels = {"System", "Graphics", "Game", std::string(lang::get("settings.tab_sound"))};
#ifdef DEF_CLAUDE_TESTING
	labels.emplace_back("Debug"); // dev-only tab for the on-screen diagnostic overlays
#endif
	return labels;
}

int settings_dialog::page_content_height(int page) const
{
	switch (page)
	{
	case page_system: return row_pad + 6 * row_h;
	// this row count MUST track layout_graphics - the scroll view is sized from it, so a row added there
	// without a bump here is simply unreachable
	// VSync, Anti-aliasing, Tree sway, Blended light, Shadows, FPS cap, Action-bar size, UI scale,
	// Cursor size, Resolution, Display mode
	case page_graphics: return row_pad + 11 * row_h + row_pad; // Apply lives in the footer (aspect folded in)
	// stat-value, exp-value, FPS, Show-minimap, ground-names, drop-warn, sell-warn
	case page_game: return row_pad + 7 * row_h;
	// one row for the master slider + one [mute + label + slider] row per channel
	case page_sound: return row_pad + (1 + sound_channel_count) * row_h;
	case page_debug: return row_pad + 17 * row_h; // 14 toggles + 3 dropdowns (the sky is server-owned)
	default: return 0;
	}
}

bool settings_dialog::resolution_pending() const
{
	return m_resolution.selected() != m_committed_res || m_window_mode.selected() != m_committed_mode ||
	       m_ui_scale.selected() != m_committed_ui_scale;
}

rect settings_dialog::apply_button_rect(const rect& footer) const
{
	return rect{footer.x + footer.width - apply_w, footer.y + (footer.height - apply_h) / 2, apply_w, apply_h};
}

void settings_dialog::system_footer_buttons(const rect& footer, rect& switch_rect, rect& logout_rect) const
{
	// Switch Character then Logout, anchored bottom-left; each vertically centred on its own height
	const int sx = footer.x;
	switch_rect = rect{sx, footer.y + (footer.height - switch_btn_h) / 2, switch_btn_w, switch_btn_h};
	logout_rect = rect{sx + switch_btn_w + session_btn_gap, footer.y + (footer.height - logout_btn_h) / 2,
	                   logout_btn_w, logout_btn_h};
}

int settings_dialog::page_footer_height(int page) const
{
	// the Graphics footer only takes space (and shows the Apply button) while a change is pending
	if (page == page_graphics && resolution_pending())
	{
		return apply_h + footer_pad * 2;
	}
	// the System footer carries the in-game Switch Character / Logout buttons (only when those actions are wired)
	if (page == page_system && has_session_actions())
	{
		return switch_btn_h + footer_pad * 2;
	}
	return 0;
}

void settings_dialog::apply_graphics_live(screen_context& ctx)
{
	ctx.target.apply_settings(ctx.graphics);
	if (ctx.persist_graphics_settings)
	{
		ctx.persist_graphics_settings();
	}
}

void settings_dialog::apply_sound_live(screen_context& ctx)
{
	// live-apply: currently-playing voices adopt the new mix immediately, then persist the choice
	if (ctx.apply_audio_settings)
	{
		ctx.apply_audio_settings();
	}
	if (ctx.persist_sound_settings)
	{
		ctx.persist_sound_settings();
	}
}

void settings_dialog::reset_display_controls(screen_context& ctx)
{
	int res_index = m_resolution.selected();
	const std::pair<int, int> current{ctx.graphics.output_width, ctx.graphics.output_height};
	for (std::size_t i = 0; i < m_resolutions.size(); ++i)
	{
		if (m_resolutions[i] == current)
		{
			res_index = static_cast<int>(i);
		}
	}
	m_resolution.set_selected(res_index);
	m_window_mode.set_selected(window_mode_index(ctx.graphics));
	m_ui_scale.set_selected(nearest_index_float(ui_scale_presets, ctx.graphics.ui_scale));
	m_committed_res = m_resolution.selected();
	m_committed_mode = m_window_mode.selected();
	m_committed_ui_scale = m_ui_scale.selected();
}

void settings_dialog::commit_resolution(screen_context& ctx)
{
	const graphics_settings previous = ctx.graphics; // for the revert
	const auto [res_w, res_h] = m_resolutions[static_cast<std::size_t>(m_resolution.selected())];
	ctx.graphics.output_width = res_w;
	ctx.graphics.output_height = res_h;
	clamp_output_resolution(ctx.graphics.output_width, ctx.graphics.output_height);
	// window mode folds in the aspect: 0 windowed, 1 borderless letterbox, 2 borderless widescreen. Windowed
	// FILLS its window (so a widescreen windowed size actually goes widescreen); only borderless letterbox
	// keeps the world 4:3.
	const int wm = m_window_mode.selected();
	ctx.graphics.mode = (wm == 0) ? window_mode::windowed : window_mode::borderless_fullscreen;
	ctx.graphics.aspect = (wm == 1) ? aspect_mode::letterbox : aspect_mode::stretch;
	ctx.graphics.ui_scale = ui_scale_presets[static_cast<std::size_t>(m_ui_scale.selected())];
	if (ctx.apply_display_settings)
	{
		ctx.apply_display_settings(); // resize / re-mode the real window now
	}
	if (ctx.apply_ui_scale)
	{
		ctx.apply_ui_scale(); // re-bake the dialog fonts at the staged UI scale
	}
	apply_graphics_live(ctx); // re-apply presentation + persist (now includes ui_scale)
	m_committed_res = m_resolution.selected();
	m_committed_mode = m_window_mode.selected();
	m_committed_ui_scale = m_ui_scale.selected();

	// gate it behind a blocking confirm that auto-reverts after 15s if the user does nothing (so a broken
	// resolution can never lock them out). ctx is the session-lived screen_context; `this` stays alive
	// because the modal blocks closing the Settings window beneath it.
	auto on_keep = []() {}; // the applied settings stay (already persisted)
	auto on_revert = [this, &ctx, previous]() {
		ctx.graphics.output_width = previous.output_width;
		ctx.graphics.output_height = previous.output_height;
		ctx.graphics.mode = previous.mode;
		ctx.graphics.ui_scale = previous.ui_scale;
		if (ctx.apply_display_settings)
		{
			ctx.apply_display_settings();
		}
		if (ctx.apply_ui_scale)
		{
			ctx.apply_ui_scale();
		}
		ctx.target.apply_settings(ctx.graphics);
		if (ctx.persist_graphics_settings)
		{
			ctx.persist_graphics_settings();
		}
		reset_display_controls(ctx);
	};
	auto confirm = std::make_unique<confirm_dialog>(dialog_id::settings_confirm, "Display changed",
	                                                "Keep these display settings?", 15.0, std::move(on_keep),
	                                                std::move(on_revert));
	confirm->center_in(ctx.target.ui_width(), 480); // centre on the whole window (its ctor centred in 640)
	spawn(std::move(confirm));
}

void settings_dialog::layout_graphics(const rect& area, int top_y)
{
	int y = top_y + row_pad;
	const int control_w = std::min(control_max_w, area.width - label_col);
	const auto place_toggle = [&](toggle& control) {
		control.set_bounds(rect{area.x, y, area.width, row_h});
		y += row_h;
	};
	const auto place_dropdown = [&](dropdown& control) {
		control.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
		y += row_h;
	};
	const auto place_slider = [&](slider& control) {
		control.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
		y += row_h;
	};
	place_toggle(m_vsync);
	place_toggle(m_antialiasing);
	place_toggle(m_tree_sway);
	place_toggle(m_light_screen_blend);
	place_dropdown(m_shadow);
	place_dropdown(m_fps_cap);
	place_slider(m_bar_scale);
	place_dropdown(m_ui_scale);
	place_slider(m_cursor_scale);
	place_dropdown(m_resolution);
	place_dropdown(m_window_mode);
}

void settings_dialog::layout_game(const rect& area, int top_y)
{
	int y = top_y + row_pad;
	const int control_w = std::min(control_max_w, area.width - label_col);
	// row 0: the "Show values" toggle on the left, the value-format dropdown next to it on the right
	m_show_values.set_bounds(rect{area.x, y, label_col, row_h});
	m_stat_format.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
	y += row_h;
	// row 1: the "Show exp value" toggle + its format dropdown, same two-column layout as row 0
	m_show_exp_value.set_bounds(rect{area.x, y, label_col, row_h});
	m_exp_format.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
	y += row_h;
	// row 2: the FPS read-out dropdown (labelled in the left column)
	m_fps.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
	y += row_h;
	// row 3: the "Show minimap" toggle (also flipped by Ctrl+M)
	m_show_minimap.set_bounds(rect{area.x, y, label_col, row_h});
	y += row_h;
	// row 4: the ground-item name-label mode dropdown (labelled in the left column)
	m_ground_names.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
	y += row_h;
	// row 5: the "Don't warn me before dropping items" toggle (full-width clickable row for the long label)
	m_dont_warn_drop.set_bounds(rect{area.x, y, area.width, row_h});
	y += row_h;
	// row 6: the "Don't warn me before selling items" toggle (same full-width row; un-tick re-enables the warning)
	m_dont_warn_sell.set_bounds(rect{area.x, y, area.width, row_h});
	y += row_h;
}

void settings_dialog::layout_sound(const rect& area, int top_y, screen_context& ctx)
{
	// one row per entry: [mute checkbox] [label] [slider]. All sliders share the label_col column and
	// every row (master included) carries a mute in the leftmost column, so everything aligns.
	int y = top_y + row_pad;
	const int mute_col = mute_column_width(ctx);
	const int control_w = std::min(control_max_w, area.width - label_col);
	const auto place_slider = [&](slider& control) {
		control.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
	};
	// the master row's mute is the GLOBAL gate, laid out in the same leftmost column as the channels
	m_master_mute.set_bounds(rect{area.x, y, mute_col, row_h});
	place_slider(m_master_volume);
	y += row_h;
	for (int channel = 0; channel < sound_channel_count; ++channel)
	{
		// the checkbox owns only its own column of the row, so the slider keeps its full hit area
		m_channel_mute[channel].set_bounds(rect{area.x, y, mute_col, row_h});
		place_slider(m_channel_volume[channel]);
		y += row_h;
	}
}

#ifdef DEF_CLAUDE_TESTING
void settings_dialog::layout_debug(const rect& area, int top_y)
{
	int y = top_y + row_pad;
	const int control_w = std::min(control_max_w, area.width - label_col);
	const auto place_toggle = [&](toggle& control) {
		control.set_bounds(rect{area.x, y, area.width, row_h});
		y += row_h;
	};
	const auto place_dropdown = [&](dropdown& control) {
		control.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2, control_w, control_h});
		y += row_h;
	};
	place_toggle(m_debug_perf);
	place_toggle(m_debug_grid);
	place_toggle(m_debug_path);
	place_toggle(m_debug_tints);
	place_toggle(m_debug_object_ids);
	place_toggle(m_debug_overview);
	place_toggle(m_debug_free_cam);
	place_toggle(m_debug_run);
	place_dropdown(m_debug_shadow);
	place_dropdown(m_debug_zoom);
	place_dropdown(m_debug_minimap);
	place_toggle(m_debug_light_overlay);
	place_toggle(m_debug_depth_overlay);
	place_toggle(m_debug_depth_lit);
	place_toggle(m_debug_overexpose);
	place_toggle(m_debug_cloud_occlusion);
	place_toggle(m_debug_legacy_ambient);
}
#endif

void settings_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
{
	static_cast<void>(ctx);
	m_top_y = top_y;
	if (page == page_graphics)
	{
		layout_graphics(area, top_y);
	}
	else if (page == page_game)
	{
		layout_game(area, top_y);
	}
	else if (page == page_sound)
	{
		layout_sound(area, top_y, ctx);
	}
#ifdef DEF_CLAUDE_TESTING
	else if (page == page_debug)
	{
		layout_debug(area, top_y);
	}
#endif
}

void settings_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
{
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	font& body = ctx.dialog_font_regular;

	const auto dropdown_label = [&](dropdown& control, std::string_view label) {
		const rect box = control.bounds();
		const int label_y = box.y + (control_h - body.get_line_height()) / 2;
		body.draw_text(target, label, area.x, label_y, ui_colors::gold_label);
		control.render_closed(target, kit, body);
	};
	const auto slider_label = [&](slider& control, std::string_view label) {
		const rect box = control.bounds();
		const int label_y = box.y + (control_h - body.get_line_height()) / 2;
		body.draw_text(target, label, area.x, label_y, ui_colors::gold_label);
		control.render(target, kit, body);
	};

	if (page == page_system)
	{
		int y = m_top_y + row_pad;
		const auto info_row = [&](std::string_view label, std::string_view value) {
			body.draw_text(target, label, area.x, y, ui_colors::gold_label);
			body.draw_text(target, value, area.x + label_col, y, ui_colors::panel_body);
			y += row_h;
		};
		info_row("Local time", local_time_string());
		// server time: extrapolated from the last in-world sync (the world-server probe updates the
		// session); shown in UTC since the server's clock is absolute. Ping is the last round-trip.
		std::string server_time = "Not connected";
		std::string ping = "-";
		if (ctx.session.has_server_time)
		{
			const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
			                         std::chrono::steady_clock::now() - ctx.session.server_synced_at)
			                         .count();
			const std::time_t when = static_cast<std::time_t>(ctx.session.server_unix_seconds) + elapsed;
			std::tm utc{};
			gmtime_s(&utc, &when); // the server epoch is absolute; show it in UTC
			char buffer[32] = {};
			std::snprintf(buffer, sizeof buffer, "%02d:%02d:%02d UTC", utc.tm_hour, utc.tm_min, utc.tm_sec);
			server_time = buffer;
		}
		if (ctx.session.has_server_ping)
		{
			ping = std::format("{:.0f} ms", ctx.session.server_ping_ms);
		}
		info_row("Server time", server_time);
		info_row("Ping", ping);
		info_row("Renderer", ctx.target.get_backend_name());
		info_row("Resolution", std::to_string(ctx.graphics.output_width) + " x " +
		                            std::to_string(ctx.graphics.output_height));
		info_row("Window", ctx.graphics.mode == window_mode::windowed ? "Windowed" : "Borderless");
	}
	else if (page == page_graphics)
	{
		m_vsync.render(target, kit, body, "VSync");
		m_antialiasing.render(target, kit, body, "Anti-aliasing");
		m_tree_sway.render(target, kit, body, "Tree sway");
		m_light_screen_blend.render(target, kit, body, "Blended light");
		dropdown_label(m_shadow, "Shadows");
		dropdown_label(m_fps_cap, "FPS cap");
		slider_label(m_bar_scale, "Action-bar size");
		dropdown_label(m_ui_scale, "UI Scale");
		slider_label(m_cursor_scale, "Cursor size");
		// fullscreen fills the desktop at its native resolution, so the resolution choice only applies
		// windowed - gray it out otherwise
		m_resolution.set_enabled(m_window_mode.selected() == 0);
		dropdown_label(m_resolution, "Resolution");
		dropdown_label(m_window_mode, "Display mode");
	}
	else if (page == page_game)
	{
		// "Show values" toggle with the value-format dropdown beside it on the same row, the matching exp-value
		// row, then the FPS row
		m_show_values.render(target, kit, body, "Show values");
		m_stat_format.render_closed(target, kit, body);
		m_show_exp_value.render(target, kit, body, "Show exp value");
		m_exp_format.render_closed(target, kit, body);
		dropdown_label(m_fps, "FPS");
		m_show_minimap.set_value(ctx.game.show_minimap); // mirror live state (Ctrl+M flips it too)
		m_show_minimap.render(target, kit, body, "Show minimap");
		dropdown_label(m_ground_names, "Ground item names");
		m_dont_warn_drop.set_value(!ctx.game.warn_before_dropping); // mirror live state (the drop-confirm modal flips it)
		m_dont_warn_drop.render(target, kit, body, "Don't warn me before dropping items");
		m_dont_warn_sell.set_value(ctx.game.shop_skip_sell_confirm); // mirror live state (the sell "Skip" tick flips it)
		m_dont_warn_sell.render(target, kit, body, "Don't warn me before selling items");
	}
	else if (page == page_sound)
	{
		// [mute checkbox] [label] [slider] rows; every row carries a mute box (master's is the global
		// gate), and the labels indent past the checkbox column so they + the sliders read as a grid
		const int label_x = area.x + mute_column_width(ctx);
		const auto volume_row = [&](slider& control, std::string_view label) {
			const rect box = control.bounds();
			const int label_y = box.y + (control_h - body.get_line_height()) / 2;
			body.draw_text(target, label, label_x, label_y, ui_colors::gold_label);
			control.render(target, kit, body);
		};
		m_master_mute.render(target, kit, body, {}); // the global-mute box; the Master label follows
		volume_row(m_master_volume, lang::get("settings.sound_master"));
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			m_channel_mute[channel].render(target, kit, body, {}); // the bare box; the channel label follows
			volume_row(m_channel_volume[channel], lang::get(channel_label_ids[channel]));
		}
	}
#ifdef DEF_CLAUDE_TESTING
	else if (page == page_debug)
	{
		// mirror the live state into the controls each frame so the keyboard shortcuts (which drive the
		// same fields) and the tab never disagree
		m_debug_perf.set_value(ctx.game.debug_perf);
		m_debug_grid.set_value(ctx.game.debug_grid);
		m_debug_path.set_value(ctx.game.debug_path);
		m_debug_tints.set_value(ctx.game.debug_tints);
		m_debug_object_ids.set_value(ctx.game.debug_object_ids);
		m_debug_overview.set_value(ctx.game.debug_overview);
		m_debug_free_cam.set_value(ctx.game.debug_free_cam);
		m_debug_run.set_value(ctx.game.run_toggle);
		m_debug_shadow.set_selected(static_cast<int>(ctx.graphics.shadow));
		m_debug_zoom.set_selected(nearest_index_float(camera_zoom_presets, ctx.game.debug_camera_zoom));
		m_debug_minimap.set_selected(std::clamp(ctx.game.debug_minimap_zoom, 0, 2));

		m_debug_light_overlay.set_value(ctx.game.debug_light_overlay);
		m_debug_depth_overlay.set_value(ctx.game.debug_depth_overlay);
		m_debug_depth_lit.set_value(ctx.game.debug_depth_lit);
		m_debug_overexpose.set_value(ctx.game.debug_overexpose);
		m_debug_cloud_occlusion.set_value(ctx.game.debug_cloud_occlusion);
		m_debug_legacy_ambient.set_value(ctx.game.debug_legacy_ambient);

		m_debug_perf.render(target, kit, body, "Performance overlay (draw cost + tiles)");
		m_debug_grid.render(target, kit, body, "Tile grid");
		m_debug_path.render(target, kit, body, "Path overlay");
		m_debug_tints.render(target, kit, body, "Tile tints");
		m_debug_object_ids.render(target, kit, body, "Object ids");
		m_debug_overview.render(target, kit, body, "Map overview");
		m_debug_free_cam.render(target, kit, body, "Free camera");
		m_debug_run.render(target, kit, body, "Run");
		dropdown_label(m_debug_shadow, "Shadows");
		dropdown_label(m_debug_zoom, "Camera zoom");
		dropdown_label(m_debug_minimap, "Minimap zoom");
		m_debug_light_overlay.render(target, kit, body, "Light overlay (sun position + shadow ray)");
		m_debug_depth_overlay.render(target, kit, body, "Depth stamp (red = row, green = column)");
		m_debug_depth_lit.render(target, kit, body, "Depth-aware light (off = pre-shader wash)");
		m_debug_overexpose.render(target, kit, body, "Over-expose layer (off = no cores/shafts)");
		m_debug_cloud_occlusion.render(target, kit, body, "Cloud occlusion (off = tinted shade)");
		m_debug_legacy_ambient.render(target, kit, body, "Legacy ambient (pre-inversion light layer)");
	}
#endif
}

void settings_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
{
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	font& body = ctx.dialog_font_regular;
	if (page == page_graphics)
	{
		m_shadow.render_popup(target, kit, body);
		m_fps_cap.render_popup(target, kit, body);
		m_ui_scale.render_popup(target, kit, body);
		m_resolution.render_popup(target, kit, body);
		m_window_mode.render_popup(target, kit, body);
	}
	else if (page == page_game)
	{
		m_stat_format.render_popup(target, kit, body);
		m_exp_format.render_popup(target, kit, body);
		m_fps.render_popup(target, kit, body);
		m_ground_names.render_popup(target, kit, body);
	}
#ifdef DEF_CLAUDE_TESTING
	else if (page == page_debug)
	{
		m_debug_shadow.render_popup(target, kit, body);
		m_debug_zoom.render_popup(target, kit, body);
		m_debug_minimap.render_popup(target, kit, body);
	}
#endif
}

bool settings_dialog::page_has_open_popup(int page) const
{
	if (page == page_graphics)
	{
		return m_shadow.is_open() || m_fps_cap.is_open() || m_ui_scale.is_open() ||
		       m_resolution.is_open() || m_window_mode.is_open();
	}
	if (page == page_game)
	{
		return m_stat_format.is_open() || m_exp_format.is_open() || m_fps.is_open() || m_ground_names.is_open();
	}
#ifdef DEF_CLAUDE_TESTING
	if (page == page_debug)
	{
		return m_debug_shadow.is_open() || m_debug_zoom.is_open() || m_debug_minimap.is_open();
	}
#endif
	return false;
}

bool settings_dialog::route_open_dropdown(const event& incoming, screen_context& ctx)
{
	const auto persist_game = [&]() {
		if (ctx.persist_game_settings)
		{
			ctx.persist_game_settings();
		}
	};
	bool changed = false;
	// graphics dropdowns: the cheap three live-apply + persist on a pick; ui_scale/resolution/window_mode
	// stage behind the Apply button, so a pick just records the selection (committed later).
	if (m_shadow.is_open())
	{
		if (m_shadow.handle_event(incoming, changed) && changed)
		{
			ctx.graphics.shadow = static_cast<shadow_mode>(m_shadow.selected());
			apply_graphics_live(ctx);
		}
		return true;
	}
	if (m_fps_cap.is_open())
	{
		if (m_fps_cap.handle_event(incoming, changed) && changed)
		{
			ctx.graphics.fps_cap = fps_cap_presets[static_cast<std::size_t>(m_fps_cap.selected())];
			apply_graphics_live(ctx);
		}
		return true;
	}
	if (m_ui_scale.is_open())
	{
		m_ui_scale.handle_event(incoming, changed); // staged; committed by the Apply button
		return true;
	}
	if (m_resolution.is_open())
	{
		m_resolution.handle_event(incoming, changed); // staged
		return true;
	}
	if (m_window_mode.is_open())
	{
		m_window_mode.handle_event(incoming, changed); // staged
		return true;
	}
	if (m_stat_format.is_open())
	{
		if (m_stat_format.handle_event(incoming, changed) && changed)
		{
			ctx.game.stat_format = static_cast<stat_value_format>(m_stat_format.selected());
			persist_game();
		}
		return true;
	}
	if (m_exp_format.is_open())
	{
		if (m_exp_format.handle_event(incoming, changed) && changed)
		{
			ctx.game.exp_format = static_cast<exp_value_format>(m_exp_format.selected());
			persist_game();
		}
		return true;
	}
	if (m_fps.is_open())
	{
		if (m_fps.handle_event(incoming, changed) && changed)
		{
			ctx.game.fps = static_cast<fps_display>(m_fps.selected());
			persist_game();
		}
		return true;
	}
	if (m_ground_names.is_open())
	{
		if (m_ground_names.handle_event(incoming, changed) && changed)
		{
			ctx.game.ground_names = static_cast<ground_names_mode>(m_ground_names.selected());
			persist_game();
		}
		return true;
	}
#ifdef DEF_CLAUDE_TESTING
	if (m_debug_shadow.is_open())
	{
		if (m_debug_shadow.handle_event(incoming, changed) && changed)
		{
			ctx.graphics.shadow = static_cast<shadow_mode>(m_debug_shadow.selected());
			apply_graphics_live(ctx);
		}
		return true;
	}
	if (m_debug_zoom.is_open())
	{
		if (m_debug_zoom.handle_event(incoming, changed) && changed)
		{
			ctx.game.debug_camera_zoom = camera_zoom_presets[static_cast<std::size_t>(m_debug_zoom.selected())];
		}
		return true;
	}
	if (m_debug_minimap.is_open())
	{
		if (m_debug_minimap.handle_event(incoming, changed) && changed)
		{
			ctx.game.debug_minimap_zoom = m_debug_minimap.selected();
		}
		return true;
	}
#endif
	return false;
}

bool settings_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
{
	// An open dropdown's list is drawn on top of the page and may open UPWARD over the rows above it. Give the
	// open dropdown the event first and exclusively (select on its list, close on a click anywhere else) so a
	// control it overlaps can never steal the click. Only one dropdown is ever open at a time.
	if (route_open_dropdown(incoming, ctx))
	{
		return true;
	}
	bool changed = false;
	if (page == page_graphics)
	{
		if (m_vsync.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.vsync = m_vsync.value();
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_antialiasing.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.antialiasing = m_antialiasing.value();
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_tree_sway.handle_event(incoming, changed))
		{
			if (changed)
			{
				// nothing renderer-side to re-apply - the world draw reads the flag every frame -
				// but apply_graphics_live also persists the choice to client.json
				ctx.graphics.tree_sway = m_tree_sway.value();
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_light_screen_blend.handle_event(incoming, changed))
		{
			if (changed)
			{
				// same shape as the tree sway above: the light pass reads the flag while it merges the
				// pools, so there is nothing renderer-side to re-apply - apply_graphics_live is here to
				// persist the choice to client.json
				ctx.graphics.light_screen_blend = m_light_screen_blend.value();
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_shadow.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.shadow = static_cast<shadow_mode>(m_shadow.selected());
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_fps_cap.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.fps_cap = fps_cap_presets[static_cast<std::size_t>(m_fps_cap.selected())];
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_bar_scale.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.action_bar_scale = m_bar_scale.value();
				if (ctx.persist_graphics_settings)
				{
					ctx.persist_graphics_settings();
				}
			}
			return true;
		}
		if (m_ui_scale.handle_event(incoming, changed))
		{
			// staged like the resolution: the Apply button commits it (re-baking the dialog fonts) behind a
			// keep-or-revert confirm, so a too-small UI can always be backed out of
			return true;
		}
		if (m_cursor_scale.handle_event(incoming, changed))
		{
			if (changed)
			{
				// read live at draw time by the cursor draw (helbreath_game); just persist
				ctx.graphics.cursor_scale = m_cursor_scale.value();
				if (ctx.persist_graphics_settings)
				{
					ctx.persist_graphics_settings();
				}
			}
			return true;
		}
		if (m_resolution.handle_event(incoming, changed) || m_window_mode.handle_event(incoming, changed))
		{
			return true; // staged; committed by the Apply button in the footer
		}
		return false;
	}
	if (page == page_game)
	{
		const auto persist = [&]() {
			if (ctx.persist_game_settings)
			{
				ctx.persist_game_settings();
			}
		};
		if (m_show_values.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.show_stat_values = m_show_values.value();
				persist();
			}
			return true;
		}
		if (m_stat_format.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.stat_format = static_cast<stat_value_format>(m_stat_format.selected());
				persist();
			}
			return true;
		}
		if (m_show_exp_value.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.show_exp_value = m_show_exp_value.value();
				persist();
			}
			return true;
		}
		if (m_exp_format.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.exp_format = static_cast<exp_value_format>(m_exp_format.selected());
				persist();
			}
			return true;
		}
		if (m_fps.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.fps = static_cast<fps_display>(m_fps.selected());
				persist();
			}
			return true;
		}
		if (m_show_minimap.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.show_minimap = m_show_minimap.value(); // the in-game screen reconciles the window
				persist();
			}
			return true;
		}
		if (m_ground_names.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.ground_names = static_cast<ground_names_mode>(m_ground_names.selected());
				persist();
			}
			return true;
		}
		if (m_dont_warn_drop.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.warn_before_dropping = !m_dont_warn_drop.value(); // checkbox = "don't warn"
				persist();
			}
			return true;
		}
		if (m_dont_warn_sell.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.shop_skip_sell_confirm = m_dont_warn_sell.value(); // checkbox = "don't warn" = skip
				persist();
			}
			return true;
		}
		return false;
	}
	if (page == page_sound)
	{
		// every control live-applies to the mixer and persists on change (the plain live path - no
		// staged Apply; a bad volume is trivially reversible, unlike a display-mode change)
		if (m_master_volume.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.sound.master_volume = volume_percent(m_master_volume.value());
				apply_sound_live(ctx);
			}
			return true;
		}
		if (m_master_mute.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.sound.master_muted = m_master_mute.value(); // the global mute gate
				apply_sound_live(ctx);
			}
			return true;
		}
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			if (m_channel_volume[channel].handle_event(incoming, changed))
			{
				if (changed)
				{
					ctx.sound.channel_volume[channel] = volume_percent(m_channel_volume[channel].value());
					apply_sound_live(ctx);
				}
				return true;
			}
			if (m_channel_mute[channel].handle_event(incoming, changed))
			{
				if (changed)
				{
					ctx.sound.channel_muted[channel] = m_channel_mute[channel].value();
					apply_sound_live(ctx);
				}
				return true;
			}
		}
		return false;
	}
#ifdef DEF_CLAUDE_TESTING
	if (page == page_debug)
	{
		// the diagnostic toggles + view controls are session-only dev state - flip the live field, never
		// persisted (debug view-state must not leak into client.json). Shadows is the exception: it is a
		// real graphics setting, so it live-applies + persists like the Graphics-tab copy.
		const auto debug_toggle = [&](toggle& control, bool& field) {
			if (control.handle_event(incoming, changed))
			{
				if (changed)
				{
					field = control.value();
				}
				return true;
			}
			return false;
		};
		if (debug_toggle(m_debug_perf, ctx.game.debug_perf)) return true;
		if (debug_toggle(m_debug_grid, ctx.game.debug_grid)) return true;
		if (debug_toggle(m_debug_path, ctx.game.debug_path)) return true;
		if (debug_toggle(m_debug_tints, ctx.game.debug_tints)) return true;
		if (debug_toggle(m_debug_object_ids, ctx.game.debug_object_ids)) return true;
		if (debug_toggle(m_debug_overview, ctx.game.debug_overview)) return true;
		if (debug_toggle(m_debug_free_cam, ctx.game.debug_free_cam)) return true;
		if (debug_toggle(m_debug_run, ctx.game.run_toggle)) return true;
		if (m_debug_shadow.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.shadow = static_cast<shadow_mode>(m_debug_shadow.selected());
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_debug_zoom.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.debug_camera_zoom = camera_zoom_presets[static_cast<std::size_t>(m_debug_zoom.selected())];
			}
			return true;
		}
		if (m_debug_minimap.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.debug_minimap_zoom = m_debug_minimap.selected();
			}
			return true;
		}
		// the light diagnostics (the sky itself is server-owned; no steering here): the overlay
		// read-out, then the lighting rework's A/B gate - which moves its flag and nothing more until
		// the render branch that reads it exists
		if (debug_toggle(m_debug_light_overlay, ctx.game.debug_light_overlay)) return true;
		if (debug_toggle(m_debug_depth_overlay, ctx.game.debug_depth_overlay)) return true;
		if (debug_toggle(m_debug_depth_lit, ctx.game.debug_depth_lit)) return true;
		if (debug_toggle(m_debug_overexpose, ctx.game.debug_overexpose)) return true;
		if (debug_toggle(m_debug_cloud_occlusion, ctx.game.debug_cloud_occlusion)) return true;
		if (debug_toggle(m_debug_legacy_ambient, ctx.game.debug_legacy_ambient)) return true;
		return false;
	}
#endif
	return false;
}

void settings_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
{
	if (page == page_system && has_session_actions())
	{
		// a subtle separator, then the bottom-left Switch Character / Logout buttons (the in-game session actions)
		target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, color{90, 78, 60, 180});
		rect switch_rect{};
		rect logout_rect{};
		system_footer_buttons(footer, switch_rect, logout_rect);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_font_label, switch_rect, lang::get("world.switch_character"),
		                ui_widgets::kit_btn_xl_normal, m_switch_hover, false);
		draw_kit_button(target, buttons, ctx.dialog_font_label, logout_rect, lang::get("world.logout"),
		                ui_widgets::kit_btn_l_normal, m_logout_hover, false);
		return;
	}
	if (page != page_graphics || !resolution_pending())
	{
		return;
	}
	// a subtle separator above the fixed footer, a hint, then the Apply button
	target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, color{90, 78, 60, 180});
	font& body = ctx.dialog_font_regular;
	const int hint_y = footer.y + (footer.height - body.get_line_height()) / 2;
	body.draw_text(target, "Apply display change?", footer.x, hint_y, ui_colors::gold_label);
	draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label, apply_button_rect(footer),
	                "Apply", ui_widgets::kit_btn_m_normal, m_apply_hover, false);
}

bool settings_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer,
                                               screen_context& ctx)
{
	if (page == page_system && has_session_actions())
	{
		rect switch_rect{};
		rect logout_rect{};
		system_footer_buttons(footer, switch_rect, logout_rect);
		if (incoming.type == event_type::mouse_move)
		{
			m_switch_hover = switch_rect.contains(incoming.x, incoming.y);
			m_logout_hover = logout_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (switch_rect.contains(incoming.x, incoming.y) && m_on_switch_character)
			{
				ctx.audio.play_ui_click();
				m_on_switch_character();
				return true;
			}
			if (logout_rect.contains(incoming.x, incoming.y) && m_on_logout)
			{
				ctx.audio.play_ui_click();
				m_on_logout();
				return true;
			}
		}
		return false;
	}
	if (page != page_graphics || !resolution_pending())
	{
		return false;
	}
	const rect apply = apply_button_rect(footer);
	if (incoming.type == event_type::mouse_move)
	{
		m_apply_hover = apply.contains(incoming.x, incoming.y);
		return false;
	}
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
	    apply.contains(incoming.x, incoming.y))
	{
		ctx.audio.play_ui_click();
		commit_resolution(ctx);
		m_apply_hover = false;
		return true;
	}
	return false;
}

} // namespace hb::client
