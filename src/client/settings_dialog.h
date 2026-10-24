#pragma once

#include "content_box.h" // kit_button (the footer buttons)
#include "dialog.h"
#include "rich_text.h"         // the category list's wrapped labels, laid out once
#include "settings_catalog.h"  // the shared declaration of what settings exist, in what order
#include "settings_controls.h" // the shared control bank: one control per catalog row, bound to the config
#include "settings_hotkeys_page.h" // the Hotkeys page (HB-0633)
#include "sound_settings.h"    // sound_channel_count (the per-channel volume/mute control arrays)
#include "ui_controls.h"
#include "ui_layout.h"         // two_pane + row_list: the category list beside the page

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// The in-game Settings window (HB-0610): a fixed-width category list (System, Graphics, Interface, Gameplay,
	// Sound, dev Debug) beside the chosen category's page. Fixed size, measured once from the content. Cheap settings
	// live-apply and persist on change; the display rows stage behind an Apply bar at the foot of the Graphics page.
	class settings_dialog : public closable_dialog
	{
	public:
		explicit settings_dialog(screen_context& ctx);

		// the in-game System-page footer's Switch Character / Logout; left unset, that footer is not shown
		void set_session_actions(std::function<void()> on_switch_character, std::function<void()> on_logout);
		// where the Hotkeys page's refusals and confirmations go (the in-game status feed)
		void set_notice_sink(settings_hotkeys_page::notice_sink sink) { m_hotkeys.set_notice_sink(std::move(sink)); }
		void clear_hover() override;

	protected:
		// times the hover dwell before a hint is allowed to show, and eases the page's scroll
		void update(double step_seconds) override;
		// the hover hint, drawn at the cursor so it sits above the window and any open list, like an item tooltip
		void render_cursor_overlay(renderer& target, screen_context& ctx) override;
		// 0: the window never scrolls as a whole; the page pane owns its own scroll
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		// a binding being captured takes the keyboard, Escape and the next press
		[[nodiscard]] bool page_is_capturing() const override { return m_hotkeys.capturing(); }
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		[[nodiscard]] bool page_has_open_popup(int page) const override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// --- the category list ---
		[[nodiscard]] settings_catalog::category active_category() const;
		// the category a list item stands for (items follow active_categories(), in order)
		[[nodiscard]] static settings_catalog::category category_of(std::size_t index);
		void select_index(std::size_t index);
		// lays every category label out once, wrapped to the list's fixed width (`list_w`, the pane's box), and builds
		// the list's rows from them
		void build_category_list(int list_w, screen_context& ctx);
		void render_category_list(renderer& target, screen_context& ctx);

		// --- measuring the fixed size, once (layout never measures) ---
		void measure(screen_context& ctx);
		// the one width every dropdown and slider shares: the widest option or read-out, so no field is wider than
		// its content needs
		[[nodiscard]] int measure_control_width(screen_context& ctx);
		// the narrowest page that seats a row: indent, label, hint badge, gap, control
		[[nodiscard]] int row_need_width(const bound_setting& row, int indent, screen_context& ctx) const;
		[[nodiscard]] int page_need_width(settings_catalog::category which, screen_context& ctx) const;
		[[nodiscard]] int footer_need_width(screen_context& ctx) const;
		// The window is sized from at most this many rows of a page; every row past them scrolls in the page pane, so a
		// new setting never grows the window (user, 2026-10-24: "use scroll bars where needed"). 12 is the Graphics page
		// as it stood before HB-0742, the window's size since HB-0610.
		static constexpr std::size_t window_sizing_rows = 12;
		static constexpr std::size_t every_row = std::numeric_limits<std::size_t>::max();
		// a page's rows from its top padding to its last row (what the page pane scrolls), or to its row_limit-th
		[[nodiscard]] int page_height(settings_catalog::category which, std::size_t row_limit = every_row) const;
		// what one category asks of the window's content height: its first window_sizing_rows rows, plus its footer
		[[nodiscard]] int page_need_height(settings_catalog::category which) const;

		// an open list draws over the page, so it takes the event EXCLUSIVELY; true when one was open
		bool route_open_dropdown(const event& incoming, screen_context& ctx);
		bool handle_list_event(const event& incoming, screen_context& ctx);
		bool handle_sound_event(const event& incoming, screen_context& ctx); // live-applies and persists
		bool handle_rows_event(const event& incoming, screen_context& ctx);
		bool handle_footer_event(const event& incoming, screen_context& ctx);
		bool handle_system_footer_event(const event& incoming, screen_context& ctx);
		bool handle_apply_event(const event& incoming, screen_context& ctx);

		// --- catalog binding (the shared bank); this window adds layout, staging and the Sound page ---
		[[nodiscard]] const std::vector<bound_setting>& active_rows() const; // the bank's cached rows, no allocation
		// Positions the page's rows as a stack, inserting a heading band wherever the section changes.
		void layout_rows(const std::vector<bound_setting>& rows, screen_context& ctx);
		// Draws them: the section headings, each row's label, and its control.
		void render_rows(renderer& target, const std::vector<bound_setting>& rows, screen_context& ctx);
		// a row in the shared painter's shape, and the faces this window draws rows in
		[[nodiscard]] static settings_row_view view_of(const bound_setting& row, sprite& button_sheet);
		[[nodiscard]] settings_row_fonts row_fonts(screen_context& ctx) const;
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
		void layout_sound(screen_context& ctx);
		// one generated Sound row in the painter's shape: 0 = master, then the channels in sound_channel order
		[[nodiscard]] settings_row_view sound_view(std::size_t index);
		// the Sound page's generated volume rows' height: its catalog toggles start below it
		[[nodiscard]] int sound_volume_rows_height() const;
		// the sound rows' rightmost column for the enabled tick: the checkbox + gap
		[[nodiscard]] static int mute_column_width();
		// push the mixer into the sound engine + persist (the generated Sound page names its own applies)
		void apply_sound_live(screen_context& ctx);

		void render_page(renderer& target, screen_context& ctx);
		void render_system_page(renderer& target, screen_context& ctx);
		void render_graphics_page(renderer& target, screen_context& ctx);
		void render_sound_page(renderer& target, screen_context& ctx);
#ifdef DEF_CLAUDE_TESTING
		void render_debug_page(renderer& target, screen_context& ctx);
#endif
		// a System read-out's value; the server time and ping are resolved once per frame by the caller
		[[nodiscard]] static std::string info_value(settings_catalog::setting_id which, screen_context& ctx,
		                                            const std::string& server_time, const std::string& ping);
		[[nodiscard]] static std::string server_time_text(screen_context& ctx); // UTC, extrapolated from the sync
		[[nodiscard]] static std::string server_time_value(screen_context& ctx);
		[[nodiscard]] static std::string ping_value(screen_context& ctx);

		// --- the staged display change and the page footers (inside the page pane, below its scroll) ---
		// the footer band the active page shows now: Apply while a display change is pending, the session buttons
		[[nodiscard]] int footer_height() const;
		void render_footer(renderer& target, screen_context& ctx);
		void render_system_footer(renderer& target, screen_context& ctx);
		void render_apply_footer(renderer& target, const rect& footer, screen_context& ctx);
		void commit_resolution(screen_context& ctx);   // apply the staged resolution / mode + open confirm-revert
		void reset_display_controls(screen_context& ctx); // re-sync the resolution/mode dropdowns to ctx.graphics
		// true when a staged display dropdown differs from the committed value (Apply is pending)
		[[nodiscard]] bool resolution_pending() const;
		// true when the System session actions are wired (in-game): drives the System footer's visibility
		[[nodiscard]] bool has_session_actions() const { return m_on_switch_character && m_on_logout; }
		// seats the footer's kit buttons (Apply bottom-right; Switch Character then Logout bottom-left), each centred
		// on its own frame height, so render, events and widget discovery agree
		void place_footer_buttons(const rect& footer);

		// --- row layout metrics: compact, so a page carries no slack (HB-0610) ---------------------------
		static constexpr int row_h = 24;
		static constexpr int control_h = 20;
		static constexpr int row_pad = 4;            // top padding before a page's first row
		static constexpr int label_control_gap = 12; // the least air between a label (and its badge) and its control
		static constexpr int slider_min_track_w = 64; // the slider rail never narrower than this
		static constexpr section_metrics dialog_sections{.heading_h = 20, .gap_above = 10, .rule_gap = 3, .indent = 10};
		static constexpr int page_pad_x = 6;         // the page's rows, in from the pane's viewport

		// --- the split: the list is EXACTLY a quarter of the inner content width (user, 2026-10-15) --------
		static constexpr int list_percent = 25; // of two_pane::percent_whole
		static constexpr int pane_gutter = 6;
		static constexpr int pane_inset = 2;          // a pane's viewport, in from its 1px border
		static constexpr int list_pad_y = 4;          // above the first category row
		static constexpr int list_text_pad_x = 8;     // a category label, in from its row's edges
		static constexpr int list_row_pad_y = 5;      // above and below a (possibly wrapped) category label
		// the rule and "Test build" note over the dev-only Debug entry
		static constexpr section_metrics list_note_metrics{.heading_h = 16, .gap_above = 10, .rule_gap = 2, .indent = 0};

		// --- footer metrics (inside the page pane) -----------------------------------------------------------
		// the buttons are sized from their kit frames (kit_button): Apply button_width::m, Switch Character button_width::xl (it
		// fits the long label), Logout button_width::l
		static constexpr int footer_pad = 6;    // padding around the footer's buttons
		static constexpr int session_btn_gap = 8; // gap between the two System buttons
		static constexpr int apply_prompt_gap = 12; // the prompt to the Apply button

		// the split; measure() replaces the percentage with the list's exact width in px
		static constexpr two_pane_style pane_style{.split_percent = list_percent, .left_width = 0, .gutter = pane_gutter,
		                                            .viewport_inset = pane_inset};

#ifdef DEF_CLAUDE_TESTING
		// --- widget discovery (HB-0158): one id per control, derived from its lang key so it stays stable ---
		static constexpr std::string_view row_label_prefix = "settings.row_";     // a catalog row's label key
		static constexpr std::string_view sound_label_prefix = "settings.sound_"; // a Sound row's label key
		static constexpr std::string_view category_label_prefix = "settings.tab_"; // a category's label key
		static constexpr std::string_view category_id_prefix = "cat_";           // the front-end screen's ids too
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
		void report_categories(std::vector<agent_widget>& out) const;
		void report_row(std::vector<agent_widget>& out, const bound_setting& row, const rect& viewport) const;
		void report_sound_rows(std::vector<agent_widget>& out, const rect& viewport) const;
		void report_footer(std::vector<agent_widget>& out) const;
#endif

		static constexpr std::size_t master_rows = 1;             // the Sound page's master row, above the channels
		// the volume sliders run 0..100% in 5% steps (the percent mapping lives in sound_settings.h)
		static constexpr float volume_slider_min = 0.0f;
		static constexpr float volume_slider_max = 1.0f;
		static constexpr float volume_slider_step = 0.05f;
		// per-channel label ids (lang.json), indexed by sound_channel
		static constexpr std::array<std::string_view, sound_channel_count> channel_label_ids = {
			"settings.sound_ambiance", "settings.sound_effect", "settings.sound_music", "settings.sound_ui"};
		// their hover hints, as on the front-end page
		static constexpr std::string_view master_hint_id = "settings.hint_sound_master";
		static constexpr std::array<std::string_view, sound_channel_count> channel_hint_ids = {
			"settings.hint_sound_ambiance", "settings.hint_sound_effect", "settings.hint_sound_music",
			"settings.hint_sound_ui"};
		static constexpr std::size_t sound_rows = master_rows + sound_channel_count;

		// a staged display change auto-reverts after this long without a Keep, so it can never lock the player out
		static constexpr double resolution_confirm_timeout_seconds = 15.0;

		// the rows ALSO flipped from outside (the Mini map and Toggle run hotkeys, the drop-confirm modal, the sell "Skip" tick)
		static constexpr std::array<settings_catalog::setting_id, 4> live_game_ids = {
			settings_catalog::setting_id::show_minimap, settings_catalog::setting_id::run_toggle,
			settings_catalog::setting_id::dont_warn_drop, settings_catalog::setting_id::dont_warn_sell};

		// the rows this window STAGES behind Apply (a disruptive display change lands behind a keep-or-revert
		// confirm); this surface's policy, not the setting's, so not a catalog flag. All four sit on Graphics, the
		// one page with the Apply bar; the UI scale applies live on Interface, as on the front-end page.
		static constexpr auto staged_display_ids = std::to_array<settings_catalog::setting_id>(
			{settings_catalog::setting_id::resolution, settings_catalog::setting_id::window_mode,
		     settings_catalog::setting_id::aspect_ratio, settings_catalog::setting_id::refresh_rate});
		// every catalog row's control, built and seeded from the config in the constructor
		settings_control_bank m_controls;
		// the values behind the refresh-rate row's options, in the same order (entry 0 = 0 = "Unlimited")
		std::vector<int> m_refresh_rates;
		kit_button m_apply{ui_widgets::button_width::m};
		int m_footer_band_h = 0; // the taller footer button plus its pad, from the frames (measure)
		// System session actions (in-game only), wired via set_session_actions
		std::function<void()> m_on_switch_character;
		std::function<void()> m_on_logout;
		kit_button m_switch{ui_widgets::button_width::xl};
		kit_button m_logout{ui_widgets::button_width::l};
		// the staged rows' picks currently IN FORCE, in staged_display_ids order (Apply pending = one differs)
		std::array<int, staged_display_ids.size()> m_committed{};
		// the display's detected resolutions (width,height) backing the resolution row, built once at open
		std::vector<std::pair<int, int>> m_resolutions;

		// sound rows, indexed by sound_channel: master's tick is the GLOBAL gate; every change applies live
		slider m_master_volume;
		toggle m_master_enabled;
		std::array<slider, sound_channel_count> m_channel_volume;
		std::array<toggle, sound_channel_count> m_channel_enabled;

		// the list beside the page; its items follow active_categories(), the selected item is the page shown
		two_pane m_panes;
		row_list m_categories;
		std::vector<rich_text::block> m_category_labels; // each label wrapped to the list's width, once
		std::size_t m_category = 0;
		// measured once: the shared dropdown/slider width, and the window's content size
		int m_control_w = 0;
		int m_content_w = 0;
		int m_content_h = 0;

		rect m_page_area{}; // the page's row column inside the pane (scrollbar room kept), from the last layout
		int m_top_y = 0;    // the scrolled page top from the last layout (shared by render + events)
		int m_rows_top = 0; // where the catalog rows start: the page top, or under the Sound page's volume rows
		// the hint under the cursor: resolved in render_rows, timed in update, drawn once the dwell passes
		hover_dwell m_hover;
		// the shared row painter: headings, labels, hint markers, controls; label widths measured once per bake
		settings_row_painter m_rows{settings_row_style{.sections = dialog_sections, .row_h = row_h,
		                                               .control_h = control_h, .row_pad = row_pad,
		                                               .heading_ink = section_ink::plain,
		                                               .shadowed_labels = false}};
		// the Sound page's generated volume rows: the same painter style, its own label cache
		settings_row_painter m_sound_rows{m_rows.style()};
		// HB-0633: the Hotkeys page, in the same row style
		settings_hotkeys_page m_hotkeys{m_rows.style()};
	};

} // namespace hb::client
