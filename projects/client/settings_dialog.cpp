#include "settings_dialog.h"

#include "asset_ids.h"
#include "content_box.h"
#include "font.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <format>
#include <string>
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

struct res_preset
{
	int width;
	int height;
};
constexpr std::array<res_preset, 6> resolution_presets = {{
	{640, 480}, {800, 600}, {1024, 768}, {1280, 960}, {1600, 1200}, {1920, 1440}}};
constexpr std::array<int, 6> fps_cap_presets = {0, 30, 60, 120, 144, 240};
constexpr std::array<float, 3> bar_scale_presets = {0.5f, 0.75f, 1.0f};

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

int nearest_index_float(const std::array<float, 3>& table, float value)
{
	for (std::size_t i = 0; i < table.size(); ++i)
	{
		if (std::abs(table[i] - value) < 0.01f)
		{
			return static_cast<int>(i);
		}
	}
	return 1; // 75% (the default)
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
	: closable_dialog("settings", "Settings", dialog_tier::normal)
{
	set_size(360, 300);
	center_in(640, 480);

	std::vector<std::string> resolution_labels;
	for (const res_preset& preset : resolution_presets)
	{
		resolution_labels.push_back(std::to_string(preset.width) + " x " + std::to_string(preset.height));
	}
	m_resolution.set_options(std::move(resolution_labels));
	int res_index = 3;
	for (std::size_t i = 0; i < resolution_presets.size(); ++i)
	{
		if (resolution_presets[i].width == ctx.graphics.output_width &&
		    resolution_presets[i].height == ctx.graphics.output_height)
		{
			res_index = static_cast<int>(i);
		}
	}
	m_resolution.set_selected(res_index);

	m_window_mode.set_options({"Windowed", "Borderless Fullscreen"});
	m_window_mode.set_selected(ctx.graphics.mode == window_mode::windowed ? 0 : 1);

	m_filter.set_options({"Sharp Bilinear", "Integer (crisp)"});
	m_filter.set_selected(ctx.graphics.filter == scaling_filter::sharp_bilinear ? 0 : 1);

	m_aspect.set_options({"Letterbox 4:3", "Stretch (wide)"});
	m_aspect.set_selected(ctx.graphics.aspect == aspect_mode::letterbox ? 0 : 1);

	m_shadow.set_options({"Off", "Crisp", "Crisp + soft tip", "Soft"});
	m_shadow.set_selected(static_cast<int>(ctx.graphics.shadow));

	m_fps_cap.set_options({"Uncapped", "30 FPS", "60 FPS", "120 FPS", "144 FPS", "240 FPS"});
	m_fps_cap.set_selected(nearest_index_int(fps_cap_presets, ctx.graphics.fps_cap));

	m_bar_scale.set_options({"50%", "75%", "100%"});
	m_bar_scale.set_selected(nearest_index_float(bar_scale_presets, ctx.graphics.action_bar_scale));
	m_ui_scale.set_options({"50%", "75%", "100%"});
	m_ui_scale.set_selected(nearest_index_float(bar_scale_presets, ctx.graphics.ui_scale));

	m_vsync.set_value(ctx.graphics.vsync);
	m_antialiasing.set_value(ctx.graphics.antialiasing);

	m_stat_bars.set_options({"Numbers", "Percentage", "Both"});
	m_stat_bars.set_selected(static_cast<int>(ctx.game.stat_bars));
	m_show_fps.set_value(ctx.game.show_fps);
	m_fps_current.set_value(ctx.game.fps_show_current);
	m_fps_average.set_value(ctx.game.fps_show_average);
	m_fps_one_percent.set_value(ctx.game.fps_show_one_percent);
	m_debug_perf.set_value(ctx.game.debug_perf);

	m_committed_res = m_resolution.selected();
	m_committed_mode = m_window_mode.selected();
}

std::vector<std::string> settings_dialog::tab_labels() const
{
	std::vector<std::string> labels = {"System", "Graphics", "Game"};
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
	case page_graphics: return row_pad + 10 * row_h + row_pad; // +1 row for UI Scale; Apply lives in the footer
	case page_game: return row_pad + 5 * row_h;
	case page_debug: return row_pad + 1 * row_h;
	default: return 0;
	}
}

bool settings_dialog::resolution_pending() const
{
	return m_resolution.selected() != m_committed_res || m_window_mode.selected() != m_committed_mode;
}

rect settings_dialog::apply_button_rect(const rect& footer) const
{
	return rect{footer.x + footer.width - apply_w, footer.y + (footer.height - apply_h) / 2, apply_w, apply_h};
}

int settings_dialog::page_footer_height(int page) const
{
	// the Graphics footer only takes space (and shows the Apply button) while a change is pending
	if (page == page_graphics && resolution_pending())
	{
		return apply_h + footer_pad * 2;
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

void settings_dialog::reset_display_controls(screen_context& ctx)
{
	int res_index = m_resolution.selected();
	for (std::size_t i = 0; i < resolution_presets.size(); ++i)
	{
		if (resolution_presets[i].width == ctx.graphics.output_width &&
		    resolution_presets[i].height == ctx.graphics.output_height)
		{
			res_index = static_cast<int>(i);
		}
	}
	m_resolution.set_selected(res_index);
	m_window_mode.set_selected(ctx.graphics.mode == window_mode::windowed ? 0 : 1);
	m_committed_res = m_resolution.selected();
	m_committed_mode = m_window_mode.selected();
}

void settings_dialog::commit_resolution(screen_context& ctx)
{
	const graphics_settings previous = ctx.graphics; // for the revert
	const res_preset preset = resolution_presets[static_cast<std::size_t>(m_resolution.selected())];
	ctx.graphics.output_width = preset.width;
	ctx.graphics.output_height = preset.height;
	clamp_output_resolution(ctx.graphics.output_width, ctx.graphics.output_height);
	ctx.graphics.mode = (m_window_mode.selected() == 0) ? window_mode::windowed
	                                                     : window_mode::borderless_fullscreen;
	if (ctx.apply_display_settings)
	{
		ctx.apply_display_settings(); // resize / re-mode the real window now
	}
	apply_graphics_live(ctx); // re-apply presentation + persist
	m_committed_res = m_resolution.selected();
	m_committed_mode = m_window_mode.selected();

	// gate it behind a blocking confirm that auto-reverts after 15s if the user does nothing (so a broken
	// resolution can never lock them out). ctx is the session-lived screen_context; `this` stays alive
	// because the modal blocks closing the Settings window beneath it.
	auto on_keep = []() {}; // the applied settings stay (already persisted)
	auto on_revert = [this, &ctx, previous]() {
		ctx.graphics.output_width = previous.output_width;
		ctx.graphics.output_height = previous.output_height;
		ctx.graphics.mode = previous.mode;
		if (ctx.apply_display_settings)
		{
			ctx.apply_display_settings();
		}
		ctx.target.apply_settings(ctx.graphics);
		if (ctx.persist_graphics_settings)
		{
			ctx.persist_graphics_settings();
		}
		reset_display_controls(ctx);
	};
	spawn(std::make_unique<confirm_dialog>("settings_confirm", "Display changed",
	                                       "Keep these display settings?", 15.0, std::move(on_keep),
	                                       std::move(on_revert)));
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
	place_toggle(m_vsync);
	place_toggle(m_antialiasing);
	place_dropdown(m_shadow);
	place_dropdown(m_filter);
	place_dropdown(m_aspect);
	place_dropdown(m_fps_cap);
	place_dropdown(m_bar_scale);
	place_dropdown(m_ui_scale);
	place_dropdown(m_resolution);
	place_dropdown(m_window_mode);
}

void settings_dialog::layout_game(const rect& area, int top_y)
{
	int y = top_y + row_pad;
	m_stat_bars.set_bounds(rect{area.x + label_col, y + (row_h - control_h) / 2,
	                            std::min(control_max_w, area.width - label_col), control_h});
	y += row_h;
	const auto place_toggle = [&](toggle& control) {
		control.set_bounds(rect{area.x, y, area.width, row_h});
		y += row_h;
	};
	place_toggle(m_show_fps);
	place_toggle(m_fps_current);
	place_toggle(m_fps_average);
	place_toggle(m_fps_one_percent);
}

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
	else if (page == page_debug)
	{
		m_debug_perf.set_bounds(rect{area.x, top_y + row_pad, area.width, row_h});
	}
}

void settings_dialog::render_page(renderer& target, int page, const rect& area, screen_context& ctx)
{
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	font& body = ctx.dialog_font_regular;

	const auto dropdown_label = [&](dropdown& control, std::string_view label) {
		const rect box = control.bounds();
		const int label_y = box.y + (control_h - body.get_line_height()) / 2;
		body.draw_text(target, label, area.x, label_y, ui_colors::gold_label);
		control.render_closed(target, kit, body);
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
		dropdown_label(m_shadow, "Shadows");
		dropdown_label(m_filter, "Scaling filter");
		dropdown_label(m_aspect, "Aspect");
		dropdown_label(m_fps_cap, "FPS cap");
		dropdown_label(m_bar_scale, "Action-bar size");
		dropdown_label(m_ui_scale, "UI Scale");
		dropdown_label(m_resolution, "Resolution");
		dropdown_label(m_window_mode, "Window mode");
	}
	else if (page == page_game)
	{
		dropdown_label(m_stat_bars, "Stat bars");
		m_show_fps.render(target, kit, body, "Show FPS");
		m_fps_current.render(target, kit, body, "   FPS (1 second)");
		m_fps_average.render(target, kit, body, "   FPS (average)");
		m_fps_one_percent.render(target, kit, body, "   FPS (1% lows)");
	}
	else if (page == page_debug)
	{
		m_debug_perf.render(target, kit, body, "Performance overlay (draw cost + tiles)");
	}
}

void settings_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
{
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
	font& body = ctx.dialog_font_regular;
	if (page == page_graphics)
	{
		m_shadow.render_popup(target, kit, body);
		m_filter.render_popup(target, kit, body);
		m_aspect.render_popup(target, kit, body);
		m_fps_cap.render_popup(target, kit, body);
		m_bar_scale.render_popup(target, kit, body);
		m_ui_scale.render_popup(target, kit, body);
		m_resolution.render_popup(target, kit, body);
		m_window_mode.render_popup(target, kit, body);
	}
	else if (page == page_game)
	{
		m_stat_bars.render_popup(target, kit, body);
	}
}

bool settings_dialog::page_has_open_popup(int page) const
{
	if (page == page_graphics)
	{
		return m_shadow.is_open() || m_filter.is_open() || m_aspect.is_open() || m_fps_cap.is_open() ||
		       m_bar_scale.is_open() || m_ui_scale.is_open() || m_resolution.is_open() ||
		       m_window_mode.is_open();
	}
	if (page == page_game)
	{
		return m_stat_bars.is_open();
	}
	return false;
}

bool settings_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
{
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
		if (m_shadow.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.shadow = static_cast<shadow_mode>(m_shadow.selected());
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_filter.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.filter = (m_filter.selected() == 0) ? scaling_filter::sharp_bilinear
				                                                  : scaling_filter::integer_perfect;
				apply_graphics_live(ctx);
			}
			return true;
		}
		if (m_aspect.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.graphics.aspect =
					(m_aspect.selected() == 0) ? aspect_mode::letterbox : aspect_mode::stretch;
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
				ctx.graphics.action_bar_scale =
					bar_scale_presets[static_cast<std::size_t>(m_bar_scale.selected())];
				if (ctx.persist_graphics_settings)
				{
					ctx.persist_graphics_settings();
				}
			}
			return true;
		}
		if (m_ui_scale.handle_event(incoming, changed))
		{
			if (changed)
			{
				// the value is read live at draw time by the dialog manager (like action_bar_scale); also
				// re-bake the dialog fonts at the new scale so the scaled text stays crisp, then persist.
				ctx.graphics.ui_scale = bar_scale_presets[static_cast<std::size_t>(m_ui_scale.selected())];
				if (ctx.apply_ui_scale)
				{
					ctx.apply_ui_scale();
				}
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
		if (m_stat_bars.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.stat_bars = static_cast<stat_display>(m_stat_bars.selected());
				if (ctx.persist_game_settings)
				{
					ctx.persist_game_settings();
				}
			}
			return true;
		}
		const auto game_toggle = [&](toggle& control, bool& field) {
			if (control.handle_event(incoming, changed))
			{
				if (changed)
				{
					field = control.value();
					if (ctx.persist_game_settings)
					{
						ctx.persist_game_settings();
					}
				}
				return true;
			}
			return false;
		};
		if (game_toggle(m_show_fps, ctx.game.show_fps))
		{
			return true;
		}
		if (game_toggle(m_fps_current, ctx.game.fps_show_current))
		{
			return true;
		}
		if (game_toggle(m_fps_average, ctx.game.fps_show_average))
		{
			return true;
		}
		if (game_toggle(m_fps_one_percent, ctx.game.fps_show_one_percent))
		{
			return true;
		}
		return false;
	}
	if (page == page_debug)
	{
		if (m_debug_perf.handle_event(incoming, changed))
		{
			if (changed)
			{
				ctx.game.debug_perf = m_debug_perf.value();
			}
			return true;
		}
		return false;
	}
	return false;
}

void settings_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
{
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
		commit_resolution(ctx);
		m_apply_hover = false;
		return true;
	}
	return false;
}

} // namespace hb::client
