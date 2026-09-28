#pragma once

#include "screen.h"
#include "settings_catalog.h"  // the shared declaration of what settings exist, in what order
#include "settings_controls.h" // the shared control bank: one control per catalog row, bound to the config
#include "sound_settings.h"    // sound_channel_count (the per-channel volume/mute control arrays)
#include "ui_controls.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	class font;
	class particle_system;
	class texture;

	// A full-screen front-end Settings page (reached from the main menu) holding every setting the in-game
	// Settings window carries - Graphics, Game, System read-outs, and a dev-only Debug group - over the
	// widescreen castle-wall backdrop. A left category list selects which group fills the wide right panel.
	// Controls live-apply and persist exactly like the in-game window.
	//
	// The controls themselves come from the shared bank (settings_controls.h): one per catalog row, seeded
	// and written back through the row's OWN read/write pair, so this screen no longer carries a member per
	// setting, a switch to find it, or a handler that knows which field it means. What stays here is LAYOUT -
	// this page's wide two-column rows, its section bands, its inline "Preview" buttons - plus the Sound
	// rows, which are generated per channel rather than catalog-declared.
	//
	// The one real behavioural difference from the in-game window: a display change applies HERE THE MOMENT
	// IT IS PICKED (commit_display), where the in-game window stages the same rows behind an Apply button and
	// a keep-or-revert confirm. That is surface POLICY, not a property of the setting, which is why the
	// catalog carries no staging flag - this surface simply never holds a staged set.
	class settings_screen final : public screen
	{
	public:
		explicit settings_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif
		// fill the window so the page uses the full widescreen width; all horizontal placement anchors to
		// renderer::ui_width() (4:3 stays 640-centred), per the window-resolution UI rules.
		[[nodiscard]] bool fills_ui() const override { return true; }

	private:
		// The category set is the CATALOG's, not a private list - that private list is precisely how this
		// screen came to be missing rows the in-game window had. See settings_catalog.h.
		using category = settings_catalog::category;

		// One row as THIS PAGE lays it out: the resolved label plus exactly one control, or a System read-out
		// (a live value with no control at all). `def` is the catalog row it stands for and the control
		// pointers are the bank's; both are null/absent for the generated Sound rows, whose controls are this
		// screen's own members and whose labels are runtime lookups.
		struct setting_row
		{
			const settings_catalog::entry* def = nullptr;
			std::string_view label; // resolved TEXT, not an id (a Sound row has no id to resolve)
			toggle* tog = nullptr;
			dropdown* drop = nullptr;
			slider* sld = nullptr;
			bool has_preview = false;   // draw a small "Preview" button after the control (the scale rows)
			// an optional inline mute checkbox drawn at the row's LEFT, before the label (the sound rows:
			// [mute] [label] [slider]). The checkbox renders its own bare box in the label column, so the
			// label needs no extra indent of its own.
			toggle* mute = nullptr;
			// lang.json id of the heading this row opens, or empty to continue the previous group. Sound's
			// generated rows carry none - they are one group.
			std::string_view section;
			// lang.json id of the row's hover hint, or empty for no hint (System's self-explanatory read-outs)
			std::string_view hint;

			// this row in the bank's shape, for control_value / store_control
			[[nodiscard]] bound_setting bound() const { return bound_setting{def, tog, drop, sld}; }
			// a System read-out: no control, just a live value drawn beside the label
			[[nodiscard]] bool is_info() const
			{
				return def != nullptr && def->control == settings_catalog::kind::info;
			}
		};

		// The selected category's rows, in catalog order, each paired with the bank's control. Sound is
		// generated per channel (its labels are runtime lang lookups, so they cannot live in the table).
		[[nodiscard]] std::vector<setting_row> category_rows(category cat);
		// The live settings a binding reads and writes through, plus the display lists the resolution and
		// refresh-rate rows are built from (this screen owns those two lists).
		[[nodiscard]] settings_catalog::settings_bundle values() const;

		// Positions each control row inside `area` as a stack (label left, control right), inserting a heading
		// band wherever the section changes. Called before both render and event handling so the hit rects match
		// the drawn art; it also resolves which label the cursor rests on, for the hover hint.
		void layout_rows(const rect& area, const std::vector<setting_row>& rows);
		void render_rows(renderer& target, const rect& area, const std::vector<setting_row>& rows);
		void render_popups(renderer& target, const std::vector<setting_row>& rows);
		// the hover hint for the label under the cursor, drawn last so it sits above the panel and any open list
		void render_hint(renderer& target);
		// Routes an event to the rows' controls (an open dropdown first, exclusively), applying + persisting any
		// change. Returns whether a control consumed it.
		bool route_rows(const event& incoming, const std::vector<setting_row>& rows);
		[[nodiscard]] bool any_popup_open(const std::vector<setting_row>& rows) const;
		void apply_change(const setting_row& row); // push a changed control's value into settings + persist
		// The four display rows apply TOGETHER and IMMEDIATELY - no staging, no keep-or-revert confirm (that
		// is the in-game window's policy; see the class comment). A display mode is a (size, mode, aspect,
		// rate) pick, so committing one without the others would ask the display for a combination the player
		// never chose.
		void commit_display();
		static constexpr auto display_ids = std::to_array<settings_catalog::setting_id>(
			{settings_catalog::setting_id::resolution, settings_catalog::setting_id::window_mode,
		     settings_catalog::setting_id::aspect_ratio, settings_catalog::setting_id::refresh_rate});
		[[nodiscard]] static bool is_display_row(settings_catalog::setting_id which);
		// the current pick of one of the dropdowns, for the two rows whose availability follows another's
		[[nodiscard]] int selection_of(settings_catalog::setting_id which) const;
		// Re-seed one settings row from the live config after the PREVIEW's track bar moved that field, then run
		// the row's declared applies. The cross-control link between the preview and the scale rows: by id, so
		// the preview never holds a pointer to a control it does not own.
		void sync_preview_row(settings_catalog::setting_id which);
		// the sound channel a row's control belongs to (an index into the m_channel_* arrays), or -1
		[[nodiscard]] int sound_channel_of(const setting_row& row) const;

		void layout_current(); // position the selected category's controls (before render + events)
		void render_content(renderer& target);
		// The stacked height of a category's rows including its section heading bands - the scroll extent.
		[[nodiscard]] static int rows_height(const std::vector<setting_row>& rows);
		// The panel's inner content rect (the panel minus its border inset), before the scrollbar is taken out.
		[[nodiscard]] rect panel_inner_rect() const;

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

#ifdef DEF_CLAUDE_TESTING
		// Draws the whole baked COLOUR emoji set (emoji_store::baked_codepoints, authored in
		// general.hba: data/emoji.json) in the empty space under the category nav, with the monochrome
		// icon set beside it. A colour atlas can only be checked by LOOKING at it - a wrong channel
		// order, a lost premultiply or a stale bake density all still produce a texture, just the wrong
		// one - and this is the cheapest place in the client to look. The set runs to dozens of glyphs,
		// so it draws wrapped at the shipped size and the per-size rows sample only its head.
		// Only on the Debug category, and only ever in a testing build.
		void render_emoji_probe(renderer& target);
#endif

		void go_back();
		void build_effects(int out_w, int out_h);

		category m_selected = category::graphics;
		// the panel scrolls: Graphics already overflows the panel, and a category is free to grow past it.
		// The shared scroll_view supplies the clip, the wheel/drag handling and the scrollbar art.
		scroll_view m_scroll;
		double m_elapsed = 0.0;
		bool m_preview_mode = false; // showing the full-screen scale preview instead of the settings controls
		slider m_preview_bar;        // the action-bar-size track bar shown in the preview
		slider m_preview_ui;         // the UI-scale track bar shown in the preview
		int m_done_hover = 0;

		// every catalog row's control, built and seeded from the config in the constructor (the in-game
		// window holds its own bank of the same rows)
		settings_control_bank m_controls;
		// the display's detected resolutions (width,height) backing the resolution row, and the values behind
		// the refresh-rate row's options in the same order (entry 0 = 0 = "Unlimited"). Both built once, in
		// the constructor, BEFORE the controls - a row's option text and initial pick come from them.
		std::vector<std::pair<int, int>> m_resolutions;
		std::vector<int> m_refresh_rates;

		// sound: a volume slider + mute checkbox per row (master's mute is the global gate; the four
		// channel mutes are indexed by sound_channel) - mirrors the in-game Settings window's Sound tab.
		// Generated per channel rather than catalog-declared, so unlike every other row these stay ours.
		slider m_master_volume;
		toggle m_master_enabled;
		std::array<slider, sound_channel_count> m_channel_volume;
		std::array<toggle, sound_channel_count> m_channel_enabled;

		std::unique_ptr<texture> m_glow; // lantern glow sprite (front-end ambience)
		std::unique_ptr<particle_system> m_dust;
		int m_glow_size = 0;
		int m_fx_out_w = 0;
		int m_fx_out_h = 0;
		int m_back_hover = 0;
		// The hint the cursor is currently over and how long it has rested there - resolved during layout
		// (which runs before both render and events), timed in update, drawn by render_hint once it passes.
		hover_dwell m_hover;
	};

} // namespace hb::client
