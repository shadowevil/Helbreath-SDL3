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
		// times the hover dwell before a hint is allowed to show (and runs the base's own update)
		void update(double step_seconds) override;
		// the hover hint for the label under the cursor. Drawn here (at the cursor) rather than with the page so
		// it sits above the window and any open dropdown list, exactly like an item tooltip.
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
		// When a dropdown's list is open it is drawn ON TOP of the page (and may open upward over the rows above
		// it); route the event to the open dropdown EXCLUSIVELY so a control it overlaps can never steal the click.
		// Returns true when a dropdown was open (the popup owns the event); false when none is open.
		bool route_open_dropdown(const event& incoming, screen_context& ctx);
		// Feeds an event to whichever control a row carries. Returns consumed; sets `changed` when the value moved.
		[[nodiscard]] static bool handle_row_event(const bound_setting& row, const event& incoming, bool& changed);

		// --- catalog binding -------------------------------------------------------------------------
		// The controls come from the shared bank (settings_controls.h): one per catalog row, seeded and
		// written back through the row's OWN read/write pair, so this window no longer carries a member per
		// setting, a switch to find it, or a handler that knows which field it means. What stays here is
		// layout plus the two things the table does not describe: the display rows this window stages
		// behind its Apply button, and the Sound page, which is generated per channel rather than declared.
		// The page's rows, in catalog order, each paired with its control.
		[[nodiscard]] std::vector<bound_setting> rows_for(int page) const;
		// The catalog category a tab index maps to (tabs are built from active_categories()).
		[[nodiscard]] static settings_catalog::category category_of(int page);
		// Positions a page's rows as a stack, inserting a heading band wherever the section changes.
		void layout_rows(const rect& area, int top_y, const std::vector<bound_setting>& rows);
		// Draws them: the section headings, each row's label, and its control.
		void render_rows(renderer& target, const rect& area, const std::vector<bound_setting>& rows,
		                 screen_context& ctx);
		// The live settings a binding reads and writes through, plus the display lists the resolution and
		// refresh-rate rows are built from (this window owns those two lists).
		[[nodiscard]] settings_catalog::settings_bundle values(screen_context& ctx) const;
		// Re-seed the given rows from the live config - for the fields that are ALSO changed from outside
		// this window (the Game page's three, and every dev row, which the keyboard shortcuts drive).
		void mirror_live(screen_context& ctx, std::span<const settings_catalog::setting_id> which);
		// The current pick of one of the staged display dropdowns (compared against the committed pick).
		[[nodiscard]] int selection_of(settings_catalog::setting_id which) const;
		// Record the staged dropdowns' current picks as the committed ones (Apply stops pending).
		void capture_committed();

		// --- row layout metrics (layout_rows / render_rows / page_content_height / layout_sound) -------
		static constexpr int row_h = 28;
		static constexpr int control_h = 20;
		static constexpr int label_col = 128;   // left column for a dropdown's label
		static constexpr int control_max_w = 176;
		static constexpr int row_pad = 6;       // top padding before the first row
		// This window's section bands (the shared walk in settings_controls.h draws them). The front-end
		// Settings page's are LOOSER - its rows are taller, so its headings were given more air - and matching
		// the two would move every row on one page or the other, so each surface keeps its own numbers.
		static constexpr section_metrics dialog_sections{.heading_h = 24, .gap_above = 16, .rule_gap = 3, .indent = 12};

		// --- footer metrics (page_footer_height / render_page_footer / handle_page_footer_event) -------
		static constexpr int apply_w = 53;      // kit_btn_m width
		static constexpr int apply_h = 18;
		static constexpr int footer_pad = 6;    // padding around the Apply button in the fixed footer band
		// the System-tab session buttons: Switch Character (kit_btn_xl, wide enough for the long label) then Logout
		// (kit_btn_l), anchored bottom-LEFT of the footer
		static constexpr int switch_btn_w = 118; // kit_btn_xl width
		static constexpr int switch_btn_h = 18;
		static constexpr int logout_btn_w = 74;  // kit_btn_l width
		static constexpr int logout_btn_h = 17;
		static constexpr int session_btn_gap = 8; // gap between the two System buttons

		static constexpr int ui_view_height = 480; // the UI view is always 480 tall (renderer: ui_width() x 480)

		// The Graphics rows this window STAGES behind its Apply button instead of applying them where they
		// are picked: a display change is disruptive, so these five commit together and land behind a
		// keep-or-revert confirm. Staging is THIS surface's policy, not the setting's - the front-end
		// Settings page applies the same rows immediately - which is why it is not a flag on the catalog row.
		static constexpr auto staged_display_ids = std::to_array<settings_catalog::setting_id>(
			{settings_catalog::setting_id::resolution, settings_catalog::setting_id::window_mode,
		     settings_catalog::setting_id::aspect_ratio, settings_catalog::setting_id::refresh_rate,
		     settings_catalog::setting_id::ui_scale});
		[[nodiscard]] static bool is_staged(settings_catalog::setting_id which);

		void layout_sound(const rect& area, int top_y, screen_context& ctx);
		// the width of the sound rows' leading mute-checkbox column: box art + gap. Every sound-row label
		// (master included, though it has no checkbox) indents past it so the column reads as a grid.
		[[nodiscard]] static int mute_column_width(screen_context& ctx);
		// push the live mixer values into the sound engine + persist them. The Sound page is generated per
		// channel rather than catalog-declared, so it names its own applies instead of reading them off a row.
		void apply_sound_live(screen_context& ctx);
		void commit_resolution(screen_context& ctx);   // apply the staged resolution / mode + open confirm-revert
		void reset_display_controls(screen_context& ctx); // re-sync the resolution/mode dropdowns to ctx.graphics
		// true when the resolution or window-mode dropdown differs from the committed value (Apply is pending)
		[[nodiscard]] bool resolution_pending() const;
		[[nodiscard]] rect apply_button_rect(const rect& footer) const;
		// true when the System-tab session actions are wired (in-game): drives the System footer's visibility
		[[nodiscard]] bool has_session_actions() const { return m_on_switch_character && m_on_logout; }
		// The bottom-left Switch Character / Logout button rects within the System-tab footer (render + events agree)
		void system_footer_buttons(const rect& footer, rect& switch_rect, rect& logout_rect) const;

		// every catalog row's control, built and seeded from the config in the constructor
		settings_control_bank m_controls;
		// the values behind the refresh-rate row's options, in the same order (entry 0 = 0 = "Unlimited")
		std::vector<int> m_refresh_rates;
		bool m_apply_hover = false;
		// System-tab session actions (in-game only): the bottom-left Switch Character / Logout buttons. Wired via
		// set_session_actions; when unset the System-tab footer is hidden. The rects are measured in the footer pass.
		std::function<void()> m_on_switch_character;
		std::function<void()> m_on_logout;
		bool m_switch_hover = false;
		bool m_logout_hover = false;
		// the staged rows' picks currently IN FORCE, in staged_display_ids order (Apply pending = one differs)
		std::array<int, staged_display_ids.size()> m_committed{};
		// the display's detected resolutions (width,height) backing the resolution row, built once when the
		// dialog opens
		std::vector<std::pair<int, int>> m_resolutions;

		// sound controls: every row is [mute checkbox] [label] [volume slider]. Master's mute is the
		// GLOBAL gate (silences the whole mix); the four channel rows (ambiance / effect / music / ui,
		// indexed by sound_channel) each carry their own. Every change applies live
		// (ctx.apply_audio_settings) and persists to client.json's "audio".
		slider m_master_volume;
		toggle m_master_enabled;
		std::array<slider, sound_channel_count> m_channel_volume;
		std::array<toggle, sound_channel_count> m_channel_enabled;

		int m_top_y = 0; // the scrolled content top from the last layout (shared by render + events)
		// The hint the cursor is over and how long it has rested there - resolved while the rows render,
		// timed in update, drawn by render_cursor_overlay once the dwell passes.
		hover_dwell m_hover;
	};

} // namespace hb::client
