#pragma once

#include "dialog.h"
#include "sound_settings.h" // sound_channel_count (the per-channel volume/mute control arrays)
#include "ui_controls.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

// The first concrete dialog: a closable, movable Settings window with bottom-tabbed pages - System
// (read-outs: local + server time, engine info), Graphics (resolution, window mode, vsync, fps cap,
// filter, aspect, shadows, anti-aliasing, action-bar scale), Game (the HUD stat-value toggle + format
// and the FPS read-out), and a dev-only Debug tab (the on-screen diagnostic toggles + view controls).
// Cheap settings live-apply (apply to the renderer + persist on change); resolution and window mode
// stage behind an Apply button that commits + persists them.
class settings_dialog : public closable_dialog
{
public:
	explicit settings_dialog(screen_context& ctx);

	// Wire the System-tab session actions (in-game only). on_switch_character drops the world link and returns
	// to character select; on_logout returns to the main menu. When left unset (any non-game reuse of this
	// dialog) the System-tab footer with these buttons is not shown.
	void set_session_actions(std::function<void()> on_switch_character, std::function<void()> on_logout);

	// page indices, public so callers can open straight to a page via select_tab (like shop_dialog's)
	enum page : int
	{
		page_system = 0,
		page_graphics = 1,
		page_game = 2,
		page_sound = 3,
		page_debug = 4, // dev-only (DEF_CLAUDE_TESTING); only present in the tab list in debug builds - KEEP LAST
	};

protected:
	[[nodiscard]] std::vector<std::string> tab_labels() const override;
	[[nodiscard]] int page_content_height(int page) const override;
	void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
	void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
	bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
	void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
	[[nodiscard]] bool page_has_open_popup(int page) const override;
	[[nodiscard]] int page_footer_height(int page) const override;
	void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
	bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
	                              screen_context& ctx) override;

private:
	// When a dropdown's list is open it is drawn ON TOP of the page (and may open upward over the rows above
	// it); route the event to the open dropdown EXCLUSIVELY so a control it overlaps can never steal the click.
	// Returns true when a dropdown was open (the popup owns the event); false when none is open.
	bool route_open_dropdown(const event& incoming, screen_context& ctx);

	void layout_graphics(const rect& area, int top_y);
	void layout_game(const rect& area, int top_y);
	void layout_sound(const rect& area, int top_y, screen_context& ctx);
#ifdef DEF_CLAUDE_TESTING
	void layout_debug(const rect& area, int top_y);
#endif
	void apply_graphics_live(screen_context& ctx); // push live values to the renderer + persist
	void apply_sound_live(screen_context& ctx);    // push live values into the sound engine + persist
	void commit_resolution(screen_context& ctx);   // apply the staged resolution / mode + open confirm-revert
	void reset_display_controls(screen_context& ctx); // re-sync the resolution/mode dropdowns to ctx.graphics
	// true when the resolution or window-mode dropdown differs from the committed value (Apply is pending)
	[[nodiscard]] bool resolution_pending() const;
	[[nodiscard]] rect apply_button_rect(const rect& footer) const;
	// true when the System-tab session actions are wired (in-game): drives the System footer's visibility
	[[nodiscard]] bool has_session_actions() const { return m_on_switch_character && m_on_logout; }
	// The bottom-left Switch Character / Logout button rects within the System-tab footer (render + events agree)
	void system_footer_buttons(const rect& footer, rect& switch_rect, rect& logout_rect) const;

	// graphics controls
	dropdown m_resolution;
	dropdown m_window_mode;
	dropdown m_shadow;
	dropdown m_fps_cap;
	slider m_bar_scale;
	dropdown m_ui_scale;   // scales the in-game dialog windows; staged behind Apply + keep/revert
	slider m_cursor_scale; // scales the mouse cursor sprite
	toggle m_vsync;
	toggle m_antialiasing;
	toggle m_tree_sway; // the trees' cosmetic canopy sway (some players find ambient motion disorienting)
	toggle m_light_screen_blend; // screen-merged light pools; off = the classic max merge, for a night A/B
	bool m_apply_hover = false;
	// System-tab session actions (in-game only): the bottom-left Switch Character / Logout buttons. Wired via
	// set_session_actions; when unset the System-tab footer is hidden. The rects are measured in the footer pass.
	std::function<void()> m_on_switch_character;
	std::function<void()> m_on_logout;
	bool m_switch_hover = false;
	bool m_logout_hover = false;
	int m_committed_res = 0;  // the resolution/window-mode/ui-scale currently in force (Apply pending = differs)
	int m_committed_mode = 0;
	int m_committed_ui_scale = 0;
	// the display's detected resolutions (width,height) backing m_resolution, built once when the dialog opens
	std::vector<std::pair<int, int>> m_resolutions;

	// game controls: a toggle for the HUD vital-bar value text + its format dropdown, the same pair for the
	// exp-bar value text, and the single FPS read-out dropdown (eight combinations of current / average / 1% low).
	toggle m_show_values;
	dropdown m_stat_format;
	toggle m_show_exp_value;
	dropdown m_exp_format;
	dropdown m_fps;
	toggle m_show_minimap;
	dropdown m_ground_names;    // how Alt reveals ground-item name labels (hold vs toggle)
	toggle m_dont_warn_drop;   // "Don't warn me before dropping items" (stores the inverse of warn_before_dropping)
	toggle m_dont_warn_sell;   // "Don't warn me before selling items" (mirrors shop_skip_sell_confirm directly)

	// sound controls: every row is [mute checkbox] [label] [volume slider]. Master's mute is the
	// GLOBAL gate (silences the whole mix); the four channel rows (ambiance / effect / music / ui,
	// indexed by sound_channel) each carry their own. Every change applies live
	// (ctx.apply_audio_settings) and persists to client.json's "audio".
	slider m_master_volume;
	toggle m_master_mute;
	slider m_channel_volume[sound_channel_count];
	toggle m_channel_mute[sound_channel_count];

#ifdef DEF_CLAUDE_TESTING
	// debug page (dev-only): the on-screen diagnostic toggles plus the view controls, mirroring the
	// keyboard shortcuts (g/p/h/v/c/ctrl+r/o/z/+-). The screen reads the same live state, so the tab and
	// the keys stay a single source of truth.
	toggle m_debug_perf;
	toggle m_debug_grid;
	toggle m_debug_path;
	toggle m_debug_tints;
	toggle m_debug_object_ids;
	toggle m_debug_overview;
	toggle m_debug_free_cam;
	toggle m_debug_run;
	dropdown m_debug_shadow;
	dropdown m_debug_zoom;
	dropdown m_debug_minimap;
	// the in-world light overlay readout toggle (the sun/shadow diagnostics). The sky itself is
	// SERVER-owned now - the old time/wobble sliders and cloud/weather dropdowns are gone.
	toggle m_debug_light_overlay;
	toggle m_debug_depth_overlay;
	toggle m_debug_depth_lit;
	toggle m_debug_overexpose;
	toggle m_debug_cloud_occlusion;
	// the lighting rework's A/B gate. Dev diagnostics live in THIS dialog only, never in the
	// out-of-game settings_screen: that screen carries the player-facing rows (including the "Blended
	// light" graphics setting) and has never carried the light-overlay toggle either. Inert until the
	// inversion it switches between actually exists - the row moves the flag and nothing reads it yet.
	toggle m_debug_legacy_ambient;
#endif

	int m_top_y = 0; // the scrolled content top from the last layout (shared by render + events)
};

} // namespace hb::client
