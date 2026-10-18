#pragma once

#include "content_box.h"       // kit_button
#include "screen.h"
#include "settings_catalog.h"  // the shared declaration of what settings exist, in what order
#include "settings_controls.h" // the shared control bank: one control per catalog row, bound to the config
#include "sound_settings.h"    // sound_channel_count (the per-channel volume/mute control arrays)
#include "ui_colors.h"
#include "ui_controls.h"
#include "ui_effects.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <optional>
#include <vector>

namespace hb::client
{

	class font;
	class particle_system;
	class texture;

	// The front-end Settings page: the in-game window's settings laid out as a category list and a wide panel,
	// controls from the shared bank. A display change applies the moment it is picked (this surface's policy).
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
		// fill the window: every horizontal placement anchors to renderer::ui_width() (4:3 stays 640-centred)
		[[nodiscard]] bool fills_ui() const override { return true; }

	private:
		// the CATALOG's category set, not a private list (settings_catalog.h)
		using category = settings_catalog::category;

		// One row as THIS PAGE lays it out: the resolved label plus exactly one control, or a System read-out.
		// A generated Sound row has no `def`; its controls are this screen's own members.
		struct setting_row
		{
			const settings_catalog::entry* def = nullptr;
			std::string_view label; // resolved TEXT, not an id (a Sound row has no id to resolve)
			toggle* tog = nullptr;
			dropdown* drop = nullptr;
			slider* sld = nullptr;
			segmented_control* seg = nullptr;
			bool has_preview = false; // draw a small "Preview" button beside the control (the scale rows)
			// the sound rows' on/off tick, drawn at the row's right edge after the slider
			toggle* mute = nullptr;
			// lang.json id of the heading this row opens, or empty to continue the previous group
			std::string_view section;
			// lang.json id of the row's hover hint, or empty for no hint (System's self-explanatory read-outs)
			std::string_view hint;

			// this row in the bank's shape, for control_value / store_control
			[[nodiscard]] bound_setting bound() const { return bound_setting{def, tog, drop, sld, seg}; }
			// a System read-out: no control, just a live value drawn beside the label
			[[nodiscard]] bool is_info() const
			{
				return def != nullptr && def->control == settings_catalog::kind::info;
			}
		};

		static constexpr color background_color = ui_colors::screen_backdrop;
		static constexpr float round_to_nearest = 0.5f;
		static constexpr color scrim_color = ui_colors::settings_scrim;
		static constexpr int no_sound_channel = -1;

		// Chrome bands within the 480-tall UI view (horizontal placement anchors to ui_width()).
		static constexpr int title_y = 20;
		static constexpr int content_top = 74;
		static constexpr int content_bottom = 428;
		static constexpr int side_margin = 28;
		static constexpr int panel_gap = 14;  // between the nav list and the panel
		static constexpr int sidebar_w = 150; // the nav column width
		static constexpr int sidebar_item_gap = 2;
		static constexpr int sidebar_edge_w = 3;       // the gold edge on the selected entry
		static constexpr int sidebar_text_inset = 12;
		static constexpr color sidebar_selected_fill = ui_colors::settings_sidebar_selected_fill;
		static constexpr color sidebar_fill = ui_colors::settings_sidebar_fill;
		static constexpr color sidebar_edge = ui_colors::settings_sidebar_edge;
		static constexpr int back_button_gap = 16; // below the content band
#ifdef DEF_CLAUDE_TESTING
		static constexpr int emoji_probe_gap = 8; // spacing inside the dev-only emoji/icon probe strip
		// a SAMPLE of the authored emoji (the whole set buried the panel); the heading reports the full count
		static constexpr std::size_t emoji_probe_sample_count = 8;
		static constexpr std::string_view emoji_probe_heading = "colour emoji ({})";
		static constexpr std::string_view icon_probe_heading = "icons";
		static constexpr std::array<std::string_view, 3> widget_id_layout_prefixes{"row_", "hint_", "tab_"};
#endif

		// Rows inside the panel (sized so a 10-row category fits comfortably).
		static constexpr int row_h = 26;
		static constexpr int control_h = 20;
		static constexpr int row_pad = 6; // padding inside a panel before the first row
		// This page's section bands, LOOSER than the in-game window's (its rows are shorter); matching them
		// would move every row on one page or the other, so each keeps its own.
		static constexpr section_metrics screen_sections{.heading_h = 26, .gap_above = 20, .rule_gap = 4, .indent = 14};
		static constexpr int panel_inset = 18;        // panel border -> content inset
		static constexpr int label_col_frac_num = 9;  // label column = 9/20 of the panel inner width
		static constexpr int label_col_frac_den = 20;
		static constexpr int control_max_w = 188;
		static constexpr int preview_btn_gap = 8;     // between a scale control and its inline "Preview" button

		// The sound rows: 0..100% in 5% steps (volume_fraction / volume_percent live in sound_settings.h).
		static constexpr float volume_slider_min = 0.0f;
		static constexpr float volume_slider_max = 1.0f;
		static constexpr float volume_slider_step = 0.05f;
		// per-channel label ids and hover hints (lang.json), indexed by sound_channel; generated, not catalogued
		static constexpr std::array<std::string_view, sound_channel_count> channel_label_ids = {
			"settings.sound_ambiance", "settings.sound_effect", "settings.sound_music", "settings.sound_ui"};
		static constexpr std::array<std::string_view, sound_channel_count> channel_hint_ids = {
			"settings.hint_sound_ambiance", "settings.hint_sound_effect", "settings.hint_sound_music",
			"settings.hint_sound_ui"};

		// The wall lanterns, in SOURCE-IMAGE pixels of the 1920x1080 settings art, followed through the cover
		// fit (estimated from the art).
		static constexpr std::array<backdrop_flame, 3> lanterns{{
			{300, 220, 0.0},
			{1090, 430, 1.7},
			{1300, 470, 3.1},
		}};
		static constexpr int glow_texture_size = 128;
		static constexpr backdrop_flame_style lantern_style{
			.tint = ui_colors::backdrop_flame_tint, .min_intensity = 0.35, .max_intensity = 0.7, .image_radius = 210.0};

		// This page's dust at the 640x480 reference; build_effects scales it to the output.
		static constexpr float dust_count_at_view = 40.0f;
		static constexpr float dust_drift_x = -34.0f;
		static constexpr float dust_swirl_amplitude = 12.0f;
		static constexpr float dust_swirl_frequency = 0.014f;
		static constexpr float dust_size_min = 1.1f;
		static constexpr float dust_size_max = 2.8f;
		static constexpr float dust_edge_fade = 70.0f;
		static constexpr float dust_trail_spacing = 2.5f;

		// The scale preview: a sample dialog at the in-game windows' footprint, the action bar, two track bars.
		static constexpr int preview_dialog_w = 340;
		static constexpr int preview_dialog_h = 260;
		static constexpr int preview_dialog_cy = 242; // centred between the track-bar strip and the action bar
		static constexpr int preview_sample_rows = 3;
		static constexpr int preview_sample_top = 64;   // the first sample row below the dialog's top
		static constexpr int preview_sample_pitch = 34;
		static constexpr int preview_sample_label_x = 28;
		static constexpr int preview_sample_field_x = 200;
		static constexpr int preview_sample_field_lift = 3; // the field box sits this far above its text row
		static constexpr int preview_sample_field_w = 130;
		static constexpr int preview_sample_field_h = 20;
		static constexpr color preview_sample_field_fill = ui_colors::settings_preview_field_fill;
		static constexpr int hud_authored_width = 640;  // the HUD art's native width (the fallback when absent)
		static constexpr int hud_authored_height = 82;
		static constexpr int hud_portrait_x = 29;      // the inset pieces' HUD-local positions
		static constexpr int hud_portrait_y = 12;
		static constexpr int hud_status_x = 257;
		static constexpr int hud_status_y = 18; // in_game_screen's: the plank's centre line less half the panel
		// in_game_screen's info panel insets, so the preview trim sits where the live one does
		static constexpr int hud_info_gap_after_bars = 3;
		static constexpr int hud_info_gap_before_stance = 6;
		static constexpr int hud_info_margin_top = 1;
		static constexpr int hud_info_margin_bottom = 1;
		static constexpr int preview_bar_label_gap = 2;
		static constexpr int preview_track_label_w = 122;
		static constexpr int preview_track_w = 210;
		static constexpr int preview_track_gap = 40;
		static constexpr int preview_track_y_offset = 28; // below title_y
		static constexpr int preview_strip_y_offset = 22; // the dim strip behind the track bars, below title_y
		static constexpr int preview_strip_padding = 12;
		static constexpr color preview_strip_color = ui_colors::settings_preview_strip;
		static constexpr int preview_done_y_offset = 2;
		static constexpr int preview_bar_track = 0; // preview_slider_rect's index for each track bar
		static constexpr int preview_ui_track = 1;

		// The four display rows apply TOGETHER and IMMEDIATELY: a display mode is a (size, mode, aspect, rate)
		// pick, and landing one alone would ask for a combination the player never chose.
		static constexpr auto display_ids = std::to_array<settings_catalog::setting_id>(
			{settings_catalog::setting_id::resolution, settings_catalog::setting_id::window_mode,
		     settings_catalog::setting_id::aspect_ratio, settings_catalog::setting_id::refresh_rate});

		// Rows: the selected category's, in catalog order with the bank's controls (Sound generated per channel).
		[[nodiscard]] std::vector<setting_row> category_rows(category cat);
		// the live settings a binding reads and writes, plus this screen's two display lists
		[[nodiscard]] settings_catalog::settings_bundle values() const;
		// the current pick of a dropdown, for the rows whose availability follows another's
		[[nodiscard]] int selection_of(settings_catalog::setting_id which) const;
		[[nodiscard]] static bool is_display_row(settings_catalog::setting_id which);
		[[nodiscard]] int sound_channel_of(const setting_row& row) const; // no_sound_channel if none
		[[nodiscard]] std::string info_value(settings_catalog::setting_id which) const; // a System read-out

		// Changes: push a control's value into the settings, then run its applies and persist.
		void apply_change(const setting_row& row);
		void apply_sound_change(const setting_row& row);
		void commit_display();
		// re-seed a row from the live config after the PREVIEW moved that field, then run its applies
		void sync_preview_row(settings_catalog::setting_id which);

		// Layout, run before both render and events so the hit rects match the art; it also resolves the hint.
		void layout_current();
		void place_chrome_buttons(); // Back and the preview's Done, against the current ui width
		void open_preview();
		void layout_rows(const rect& area, const std::vector<setting_row>& rows);
		[[nodiscard]] int rows_height(const std::vector<setting_row>& rows) const; // the scroll extent
		// a row in the shared painter's shape, and the faces this page draws rows in
		[[nodiscard]] static settings_row_view view_of(const setting_row& row);
		[[nodiscard]] settings_row_fonts row_fonts() const;
		[[nodiscard]] rect panel_inner_rect() const; // the panel minus its border inset, scrollbar included

		// Rendering.
		void render_content(renderer& target);
		void render_rows(renderer& target, const rect& area, const std::vector<setting_row>& rows);
		void render_popups(renderer& target, const std::vector<setting_row>& rows);
		void render_hint(renderer& target); // last, above the panel and any open list

		// Events: an open dropdown first, exclusively; returns whether a control consumed it.
		bool route_rows(const event& incoming, const std::vector<setting_row>& rows);
		[[nodiscard]] bool any_popup_open(const std::vector<setting_row>& rows) const;
		void handle_preview_event(const event& incoming);
		void go_back();

		// Chrome geometry within the centred 4:3 UI band (anchored to ui_width()).
		[[nodiscard]] rect back_button_rect() const;
		[[nodiscard]] rect sidebar_item_rect(std::size_t index) const;
		[[nodiscard]] rect panel_rect() const; // the wide right panel holding the selected category's rows
		[[nodiscard]] rect preview_btn_rect(const setting_row& row) const; // left of a scale row's control

		// The full-screen scale PREVIEW: the action bar and a sample dialog at their CURRENT in-game scales, with
		// two live track bars; Done / Escape returns.
		[[nodiscard]] rect preview_bar_rect() const;
		[[nodiscard]] rect preview_done_rect() const;
		[[nodiscard]] rect preview_slider_rect(int index) const; // preview_bar_track or preview_ui_track
		void render_preview(renderer& target);

		void build_effects(int out_w, int out_h);

#ifdef DEF_CLAUDE_TESTING
		// The baked colour emoji and the icon set, drawn under the Debug nav: a colour atlas can only be
		// checked by LOOKING at it. Testing builds only.
		void render_emoji_probe(renderer& target);
		// a row's widget id: the last segment of its lang id, less a layout prefix ("settings.row_ui_scale" ->
		// "ui_scale"); renaming a lang key renames the widget id
		[[nodiscard]] static std::string widget_id_from_lang_id(std::string_view lang_id);
		// whether a laid-out control is inside the scroll viewport at all (a scrolled-away row is left out)
		[[nodiscard]] static bool intersects(const rect& a, const rect& b);
#endif

		category m_selected = category::graphics;
		// the panel scrolls (Graphics already overflows); scroll_view supplies the clip, input and scrollbar
		scroll_view m_scroll;
		double m_elapsed = 0.0;

		bool m_preview_mode = false; // showing the full-screen scale preview instead of the settings controls
		slider m_preview_bar;        // the action-bar-size track bar shown in the preview
		slider m_preview_ui;         // the UI-scale track bar shown in the preview
		kit_button m_preview_done{ui_widgets::kit_btn_l_normal, kit_button_role::primary}; // leaves the preview

		// every catalog row's control, built and seeded from the config in the constructor
		settings_control_bank m_controls;
		// the detected resolutions and the refresh-rate row's values (entry 0 = "Unlimited"), built BEFORE
		// the controls since a row's options and initial pick come from them
		std::vector<std::pair<int, int>> m_resolutions;
		std::vector<int> m_refresh_rates;

		// sound: a volume slider and an on/off tick per row (master's tick is the global gate), generated per
		// channel rather than catalogued, so unlike every other row these stay ours
		slider m_master_volume;
		toggle m_master_enabled;
		std::array<slider, sound_channel_count> m_channel_volume;
		std::array<toggle, sound_channel_count> m_channel_enabled;

		std::unique_ptr<texture> m_glow; // lantern glow sprite (front-end ambience)
		std::unique_ptr<particle_system> m_dust;
		int m_glow_size = 0;
		int m_fx_out_w = 0;
		int m_fx_out_h = 0;
		kit_button m_back{ui_widgets::kit_btn_l_normal};
		// the scale rows' inline Preview buttons, parallel to the selected category's rows (placed only where a row
		// has one)
		std::vector<kit_button> m_row_previews;
		// the shared row painter (label widths measured once per face bake, re-bound per category)
		settings_row_painter m_rows{settings_row_style{.sections = screen_sections, .row_h = row_h,
		                                               .control_h = control_h, .row_pad = row_pad,
		                                               .heading_ink = section_ink::shadowed,
		                                               .shadowed_labels = true}};
		std::optional<category> m_rows_category; // the category the previews and painter were minted for
		// the hint under the cursor and its dwell: resolved in layout, timed in update, drawn by render_hint
		hover_dwell m_hover;
	};

} // namespace hb::client
