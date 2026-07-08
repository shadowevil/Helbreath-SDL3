#pragma once

#include "screen.h"
#include "sound_settings.h" // sound_channel_count (the per-channel volume/mute control arrays)
#include "ui_controls.h"

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

class particle_system;
class texture;

// A full-screen front-end Settings page (reached from the main menu) holding every setting the in-game
// Settings window carries - Graphics, Game, System read-outs, and a dev-only Debug group - over the
// widescreen castle-wall backdrop. A left category list selects which group fills the wide right panel.
// Controls live-apply and persist exactly like the in-game window.
//
// NOTE: the control set + apply logic mirror settings_dialog; they should share a settings-controls
// component (tracked follow-up) so the wiring lives in one place.
class settings_screen final : public screen
{
public:
	// start_in_scale_preview opens the full-screen scale preview straight away; start_category opens on a
	// named category ("sound"). Both are DEF_CLAUDE_TESTING capture hooks so pages can be screenshotted
	// unattended; they have no effect in release builds.
	explicit settings_screen(screen_context& context, bool start_in_scale_preview = false,
	                         std::string_view start_category = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;
	// fill the window so the page uses the full widescreen width; all horizontal placement anchors to
	// renderer::ui_width() (4:3 stays 640-centred), per the window-resolution UI rules.
	[[nodiscard]] bool fills_ui() const override { return true; }

private:
	enum class category : std::uint8_t
	{
		graphics,
		game,
		sound,
		system,
		debug
	};

	// One positioned row: a label plus exactly one control, OR a System read-out (info_id >= 0). The control
	// pointers reference this screen's own members, so a row is just a light reference into them.
	struct setting_row
	{
		std::string_view label;
		toggle* tog = nullptr;
		dropdown* drop = nullptr;
		slider* sld = nullptr;
		int info_id = -1;            // >= 0 -> a System read-out (resolved live at render); else a control row
		bool has_preview = false;   // draw a small "Preview" button after the control (the scale rows)
		// an optional inline mute checkbox drawn at the row's LEFT, before the label (the sound rows:
		// [mute] [label] [slider]); label_indent shifts the label past that checkbox column so the
		// whole category reads as a grid (the master row indents without a checkbox).
		toggle* mute = nullptr;
		int label_indent = 0;
	};

	[[nodiscard]] std::vector<setting_row> category_rows(category cat);
	[[nodiscard]] std::string_view category_label(category cat) const;
	[[nodiscard]] std::vector<category> active_categories() const; // omits Debug in release builds

	// Positions each control row inside `area` as a stack (label left, control right). Called before both
	// render and event handling so the hit rects match the drawn art.
	void layout_rows(const rect& area, const std::vector<setting_row>& rows);
	void render_rows(renderer& target, const rect& area, const std::vector<setting_row>& rows);
	void render_popups(renderer& target, const std::vector<setting_row>& rows);
	// Routes an event to the rows' controls (an open dropdown first, exclusively), applying + persisting any
	// change. Returns whether a control consumed it.
	bool route_rows(const event& incoming, const std::vector<setting_row>& rows);
	[[nodiscard]] bool any_popup_open(const std::vector<setting_row>& rows) const;
	void apply_change(const setting_row& row); // push a changed control's value into settings + persist
	void commit_display();                     // resolution + window-mode apply live together
	// the sound channel a row's control belongs to (an index into the m_channel_* arrays), or -1
	[[nodiscard]] int sound_channel_of(const setting_row& row) const;

	void layout_current(); // position the selected category's controls (before render + events)
	void render_content(renderer& target);

	// chrome geometry within the centred 4:3 UI band (anchored to ui_width())
	[[nodiscard]] rect back_button_rect() const;
	[[nodiscard]] rect sidebar_item_rect(std::size_t index) const;
	[[nodiscard]] bool graphics_selected() const { return m_selected == category::graphics; }
	[[nodiscard]] rect panel_rect() const; // the wide right panel holding the selected category's rows
	// the small "Preview" button drawn just after a scale row's control (from the control's laid-out bounds)
	[[nodiscard]] rect preview_btn_rect(const setting_row& row) const;

	// The full-screen action-bar / UI-scale PREVIEW: opened by a row's Preview button, it shows the action
	// bar and a sample dialog at their CURRENT scales over the dimmed scene - exactly the size they appear
	// in-game - so the scale can be gauged. Two track bars adjust them live (setting the scale and syncing
	// the settings-page slider / dropdown). m_preview_mode toggles this view; Done / Escape returns.
	[[nodiscard]] rect preview_bar_rect() const;        // the action bar, full-window, at action_bar_scale
	[[nodiscard]] rect preview_dialog_rect() const;     // the sample dialog, full-window, at ui_scale
	[[nodiscard]] rect preview_done_rect() const;       // the Done button that closes the preview
	[[nodiscard]] rect preview_slider_rect(int index) const; // 0 = action-bar track bar, 1 = UI-scale track bar
	void render_preview(renderer& target);

	void go_back();
	void build_effects(int out_w, int out_h);

	category m_selected = category::graphics;
	double m_elapsed = 0.0;
	bool m_preview_mode = false; // showing the full-screen scale preview instead of the settings controls
	slider m_preview_bar;        // the action-bar-size track bar shown in the preview
	slider m_preview_ui;         // the UI-scale track bar shown in the preview
	int m_done_hover = 0;

	// --- controls (mirror settings_dialog) ---
	dropdown m_resolution;
	dropdown m_window_mode;
	dropdown m_shadow;
	dropdown m_fps_cap;
	slider m_bar_scale;
	dropdown m_ui_scale;
	slider m_cursor_scale;
	toggle m_vsync;
	toggle m_antialiasing;
	std::vector<std::pair<int, int>> m_resolutions;

	toggle m_show_values;
	dropdown m_stat_format;
	toggle m_show_exp_value;
	dropdown m_exp_format;
	dropdown m_fps;
	toggle m_show_minimap;

	// sound: a volume slider + mute checkbox per row (master's mute is the global gate; the four
	// channel mutes are indexed by sound_channel) - mirrors the in-game Settings window's Sound tab
	slider m_master_volume;
	toggle m_master_mute;
	slider m_channel_volume[sound_channel_count];
	toggle m_channel_mute[sound_channel_count];

#ifdef DEF_CLAUDE_TESTING
	toggle m_debug_perf;
	toggle m_debug_grid;
	toggle m_debug_path;
	toggle m_debug_tints;
	toggle m_debug_overview;
	toggle m_debug_free_cam;
	toggle m_debug_run;
	dropdown m_debug_shadow;
	dropdown m_debug_zoom;
	dropdown m_debug_minimap;
#endif

	std::unique_ptr<texture> m_glow; // lantern glow sprite (front-end ambience)
	std::unique_ptr<particle_system> m_dust;
	int m_glow_size = 0;
	int m_fx_out_w = 0;
	int m_fx_out_h = 0;
	int m_back_hover = 0;
};

} // namespace hb::client
