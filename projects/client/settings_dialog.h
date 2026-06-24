#pragma once

#include "dialog.h"
#include "ui_controls.h"

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

// The first concrete dialog: a closable, movable Settings window with three bottom-tabbed pages -
// System (read-outs: local + server time, engine info), Graphics (resolution, window mode, vsync, fps
// cap, filter, aspect, shadows, anti-aliasing, action-bar scale), and Game (stat-bar display + the FPS
// read-out toggles). Cheap settings live-apply (apply to the renderer + persist on change); resolution
// and window mode stage behind an Apply button that commits + persists them.
class settings_dialog : public closable_dialog
{
public:
	explicit settings_dialog(screen_context& ctx);

protected:
	[[nodiscard]] std::vector<std::string> tab_labels() const override;
	[[nodiscard]] int page_content_height(int page) const override;
	void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
	void render_page(renderer& target, int page, const rect& area, screen_context& ctx) override;
	bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
	void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
	[[nodiscard]] bool page_has_open_popup(int page) const override;
	[[nodiscard]] int page_footer_height(int page) const override;
	void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
	bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
	                              screen_context& ctx) override;

private:
	enum page : int
	{
		page_system = 0,
		page_graphics = 1,
		page_game = 2,
		page_debug = 3, // dev-only (DEF_CLAUDE_TESTING); only present in the tab list in debug builds
	};

	void layout_graphics(const rect& area, int top_y);
	void layout_game(const rect& area, int top_y);
	void apply_graphics_live(screen_context& ctx); // push live values to the renderer + persist
	void commit_resolution(screen_context& ctx);   // apply the staged resolution / mode + open confirm-revert
	void reset_display_controls(screen_context& ctx); // re-sync the resolution/mode dropdowns to ctx.graphics
	// true when the resolution or window-mode dropdown differs from the committed value (Apply is pending)
	[[nodiscard]] bool resolution_pending() const;
	[[nodiscard]] rect apply_button_rect(const rect& footer) const;

	// graphics controls
	dropdown m_resolution;
	dropdown m_window_mode;
	dropdown m_filter;
	dropdown m_shadow;
	dropdown m_fps_cap;
	slider m_bar_scale;
	dropdown m_ui_scale;   // scales the in-game dialog windows; staged behind Apply + keep/revert
	slider m_cursor_scale; // scales the mouse cursor sprite
	toggle m_vsync;
	toggle m_antialiasing;
	bool m_apply_hover = false;
	int m_committed_res = 0;  // the resolution/window-mode/ui-scale currently in force (Apply pending = differs)
	int m_committed_mode = 0;
	int m_committed_ui_scale = 0;
	// the display's detected resolutions (width,height) backing m_resolution, built once when the dialog opens
	std::vector<std::pair<int, int>> m_resolutions;

	// game controls
	dropdown m_stat_bars;
	toggle m_show_fps;
	toggle m_fps_current;
	toggle m_fps_average;
	toggle m_fps_one_percent;

	// debug page (dev-only): toggles the on-screen performance overlay
	toggle m_debug_perf;

	int m_top_y = 0; // the scrolled content top from the last layout (shared by render + events)
};

} // namespace hb::client
