#pragma once

#include "dialog.h"
#include "settings_catalog.h"  // the shared declaration of what settings exist, in what order
#include "settings_controls.h" // the shared control bank: one control per catalog row, bound to the config
#include "sound_settings.h"    // sound_channel_count (the per-channel volume/mute control arrays)
#include "ui_controls.h"

#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// The in-game Settings window: catalog-driven tabs (System, Graphics, Game, Sound, dev Debug). Cheap settings
	// live-apply and persist on change; the display rows stage behind an Apply button.
	class settings_dialog : public closable_dialog
	{
	public:
		explicit settings_dialog(screen_context& ctx);

		// the in-game System-tab footer's Switch Character / Logout; left unset, that footer is not shown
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
		// times the hover dwell before a hint is allowed to show (and runs the base's own update)
		void update(double step_seconds) override;
		// the hover hint, drawn at the cursor so it sits above the window and any open list, like an item tooltip
		void render_cursor_overlay(renderer& target, screen_context& ctx) override;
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
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// an open list draws over the page, so it takes the event EXCLUSIVELY; true when one was open
		bool route_open_dropdown(const event& incoming, screen_context& ctx);
		bool handle_sound_event(const event& incoming, screen_context& ctx); // live-applies and persists
		bool handle_system_footer_event(const event& incoming, const rect& footer, screen_context& ctx);
		// Feeds an event to whichever control a row carries. Returns consumed; sets `changed` when the value moved.
		[[nodiscard]] static bool handle_row_event(const bound_setting& row, const event& incoming, bool& changed);

		// --- catalog binding (the shared bank); this window adds layout, staging and the Sound page ---
		// the page's rows, in catalog order, each paired with its control
		[[nodiscard]] std::vector<bound_setting> rows_for(int page) const;
		// The catalog category a tab index maps to (tabs are built from active_categories()).
		[[nodiscard]] static settings_catalog::category category_of(int page);
		// Positions a page's rows as a stack, inserting a heading band wherever the section changes.
		void layout_rows(const rect& area, int top_y, const std::vector<bound_setting>& rows, screen_context& ctx);
		// Draws them: the section headings, each row's label, and its control.
		void render_rows(renderer& target, const rect& area, const std::vector<bound_setting>& rows,
		                 screen_context& ctx);
		// the live settings plus this window's display lists (resolution and refresh-rate rows)
		[[nodiscard]] settings_catalog::settings_bundle values(screen_context& ctx) const;
		// re-seed rows from the live config, for the fields ALSO changed from outside this window
		void mirror_live(screen_context& ctx, std::span<const settings_catalog::setting_id> which);
		// The current pick of one of the staged display dropdowns (compared against the committed pick).
		[[nodiscard]] int selection_of(settings_catalog::setting_id which) const;
		// Record the staged dropdowns' current picks as the committed ones (Apply stops pending).
		void capture_committed();
		[[nodiscard]] static bool is_staged(settings_catalog::setting_id which); // one of staged_display_ids

		// --- the Sound page and the per-page renderers ---
		void layout_sound(const rect& area, int top_y);
		// the Sound page's generated volume rows' height: its catalog toggles start below it
		[[nodiscard]] static int sound_volume_rows_height();
		// the sound rows' rightmost column for the enabled tick: the checkbox + gap
		[[nodiscard]] static int mute_column_width();
		// push the mixer into the sound engine + persist (the generated Sound page names its own applies)
		void apply_sound_live(screen_context& ctx);

		// one renderer per page
		void render_system_page(renderer& target, const rect& area, screen_context& ctx);
		void render_graphics_page(renderer& target, const rect& area, screen_context& ctx);
		void render_game_page(renderer& target, const rect& area, screen_context& ctx);
		void render_sound_page(renderer& target, const rect& area, screen_context& ctx);
#ifdef DEF_CLAUDE_TESTING
		void render_debug_page(renderer& target, const rect& area, screen_context& ctx);
#endif
		// a System read-out's value; the server time and ping are resolved once per frame by the caller
		[[nodiscard]] static std::string info_value(settings_catalog::setting_id which, screen_context& ctx,
		                                            const std::string& server_time, const std::string& ping);
		[[nodiscard]] static std::string server_time_text(screen_context& ctx); // UTC, extrapolated from the sync

		// --- the staged display change and the footers ---
		void render_system_footer(renderer& target, const rect& footer, screen_context& ctx);
		void commit_resolution(screen_context& ctx);   // apply the staged resolution / mode + open confirm-revert
		void reset_display_controls(screen_context& ctx); // re-sync the resolution/mode dropdowns to ctx.graphics
		// true when the resolution or window-mode dropdown differs from the committed value (Apply is pending)
		[[nodiscard]] bool resolution_pending() const;
		[[nodiscard]] rect apply_button_rect(const rect& footer) const;
		// true when the System-tab session actions are wired (in-game): drives the System footer's visibility
		[[nodiscard]] bool has_session_actions() const { return m_on_switch_character && m_on_logout; }
		// the bottom-left Switch Character / Logout rects in the System footer (render + events agree)
		void system_footer_buttons(const rect& footer, rect& switch_rect, rect& logout_rect) const;

		// --- row layout metrics (layout_rows / render_rows / page_content_height / layout_sound) -------
		static constexpr int row_h = 28;
		static constexpr int control_h = 20;
		static constexpr int label_col = 128;   // left column for a dropdown's label
		static constexpr int control_max_w = 176;
		static constexpr int row_pad = 6;       // top padding before the first row
		// this window's section bands; the front-end page's are looser (taller rows), so each keeps its own
		static constexpr section_metrics dialog_sections{.heading_h = 24, .gap_above = 16, .rule_gap = 3, .indent = 12};

		// --- footer metrics (page_footer_height / render_page_footer / handle_page_footer_event) -------
		static constexpr int apply_w = 53;      // kit_btn_m width
		static constexpr int apply_h = 18;
		static constexpr int footer_pad = 6;    // padding around the Apply button in the fixed footer band
		// the System-tab session buttons, anchored bottom-LEFT of the footer
		static constexpr int switch_btn_w = 118; // kit_btn_xl width: fits the long label
		static constexpr int switch_btn_h = 18;
		static constexpr int logout_btn_w = 74;  // kit_btn_l width
		static constexpr int logout_btn_h = 17;
		static constexpr int session_btn_gap = 8; // gap between the two System buttons

		static constexpr color footer_separator_color{90, 78, 60, 180};
		static constexpr int footer_separator_thickness = 1;

		// panel size: the width grows with the tab strip; the height fits the Debug tab without scrolling
		static constexpr int content_min_width = 360; // the Graphics rows' own comfortable width
		static constexpr int tab_side_inset = 8;      // dialog.cpp tab_left_inset, mirrored on the right
		static constexpr int panel_height = 340;

#ifdef DEF_CLAUDE_TESTING
		// --- widget discovery (HB-0158): one id per control, derived from its lang key so it stays stable ---
		static constexpr std::string_view row_label_prefix = "settings.row_";     // a catalog row's label key
		static constexpr std::string_view sound_label_prefix = "settings.sound_"; // a Sound row's label key
		static constexpr std::string_view sound_id_prefix = "sound_";
		static constexpr std::string_view volume_id_suffix = "_volume";
		static constexpr std::string_view enabled_id_suffix = "_enabled"; // checked = plays
		[[nodiscard]] static std::string widget_id_from(std::string_view lang_key, std::string_view strip_prefix,
		                                                std::string_view add_prefix, std::string_view add_suffix);
		static void report_toggle(std::vector<agent_widget>& out, std::string id, std::string_view label,
		                          const toggle& control, const rect& viewport);
		static void report_dropdown(std::vector<agent_widget>& out, std::string id, std::string_view label,
		                            const dropdown& control, const rect& viewport);
		static void report_slider(std::vector<agent_widget>& out, std::string id, std::string_view label,
		                          const slider& control, const rect& viewport);
		static void report_segmented(std::vector<agent_widget>& out, const std::string& id,
		                             const segmented_control& control, const rect& viewport);
		void report_row(std::vector<agent_widget>& out, const bound_setting& row, const rect& viewport) const;
		void report_sound_rows(std::vector<agent_widget>& out, const rect& viewport) const;
		void report_footer(std::vector<agent_widget>& out, screen_context& ctx);
#endif

		static constexpr int master_rows = 1;             // the Sound page's master row, above the channels
		// the volume sliders run 0..100% in 5% steps (the percent mapping lives in sound_settings.h)
		static constexpr float volume_slider_min = 0.0f;
		static constexpr float volume_slider_max = 1.0f;
		static constexpr float volume_slider_step = 0.05f;
		// per-channel label ids (lang.json), indexed by sound_channel
		static constexpr std::array<std::string_view, sound_channel_count> channel_label_ids = {
			"settings.sound_ambiance", "settings.sound_effect", "settings.sound_music", "settings.sound_ui"};

		// a staged display change auto-reverts after this long without a Keep, so it can never lock the player out
		static constexpr double resolution_confirm_timeout_seconds = 15.0;

		// the Game rows ALSO flipped from outside (Ctrl+M, the drop-confirm modal, the sell "Skip" tick)
		static constexpr std::array<settings_catalog::setting_id, 3> live_game_ids = {
			settings_catalog::setting_id::show_minimap, settings_catalog::setting_id::dont_warn_drop,
			settings_catalog::setting_id::dont_warn_sell};

		// the rows this window STAGES behind Apply (a disruptive display change lands behind a keep-or-revert
		// confirm); this surface's policy, not the setting's, so not a catalog flag
		static constexpr auto staged_display_ids = std::to_array<settings_catalog::setting_id>(
			{settings_catalog::setting_id::resolution, settings_catalog::setting_id::window_mode,
		     settings_catalog::setting_id::aspect_ratio, settings_catalog::setting_id::refresh_rate,
		     settings_catalog::setting_id::ui_scale});
		// every catalog row's control, built and seeded from the config in the constructor
		settings_control_bank m_controls;
		// the values behind the refresh-rate row's options, in the same order (entry 0 = 0 = "Unlimited")
		std::vector<int> m_refresh_rates;
		bool m_apply_hover = false;
		// System-tab session actions (in-game only), wired via set_session_actions
		std::function<void()> m_on_switch_character;
		std::function<void()> m_on_logout;
		bool m_switch_hover = false;
		bool m_logout_hover = false;
		// the staged rows' picks currently IN FORCE, in staged_display_ids order (Apply pending = one differs)
		std::array<int, staged_display_ids.size()> m_committed{};
		// the display's detected resolutions (width,height) backing the resolution row, built once at open
		std::vector<std::pair<int, int>> m_resolutions;

		// sound rows, indexed by sound_channel: master's tick is the GLOBAL gate; every change applies live
		slider m_master_volume;
		toggle m_master_enabled;
		std::array<slider, sound_channel_count> m_channel_volume;
		std::array<toggle, sound_channel_count> m_channel_enabled;

		int m_top_y = 0; // the scrolled content top from the last layout (shared by render + events)
		// the hint under the cursor: resolved in render_rows, timed in update, drawn once the dwell passes
		hover_dwell m_hover;
	};

} // namespace hb::client
