#include "settings_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // draw_hint_tooltip (the shared hover hint)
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
#include <cstdio>
#include <ctime>
#include <format>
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
		// This window's section bands (the shared walk in settings_controls.h draws them). The front-end
		// Settings page's are LOOSER - its rows are taller, so its headings were given more air - and matching
		// the two would move every row on one page or the other, so each surface keeps its own numbers.
		constexpr section_metrics dialog_sections{.heading_h = 24, .gap_above = 16, .rule_gap = 3, .indent = 12};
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
		constexpr int ui_view_height = 480; // the UI view is always 480 tall (renderer: ui_width() x 480)


		// The Game rows re-synced from the live config every frame: these three fields are ALSO flipped from
		// outside this window (Ctrl+M, the drop-confirm modal, the sell "Skip" tick), so the tab would otherwise
		// disagree with the game. Every other row on that page is only ever changed here.
		constexpr std::array<settings_catalog::setting_id, 3> live_game_ids = {
			settings_catalog::setting_id::show_minimap, settings_catalog::setting_id::dont_warn_drop,
			settings_catalog::setting_id::dont_warn_sell};

		// Feeds an event to whichever control a row carries. Returns consumed; sets `changed` when the value moved.
		bool handle_row_event(const bound_setting& row, const event& incoming, bool& changed)
		{
			if (row.tog != nullptr)
			{
				return row.tog->handle_event(incoming, changed);
			}
			if (row.drop != nullptr)
			{
				return row.drop->handle_event(incoming, changed);
			}
			if (row.sld != nullptr)
			{
				return row.sld->handle_event(incoming, changed);
			}
			return false;
		}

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

	} // namespace

	settings_dialog::settings_dialog(screen_context& ctx)
		// The title resolves HERE, in the constructor, and that is safe: this window is minted lazily by the
		// dialog registry's factory when the player opens it (in_game_screen::register_dialogs -> the manager
		// calls the factory in open()), which is long after lang::load runs at boot. Every other titled window
		// resolves the same way for the same reason.
		: closable_dialog(dialog_id::settings, std::string(lang::get("settings.window_title")), dialog_tier::normal)
	{
		// Width follows the TABS, not a hardcoded number: the strip already sizes each tab to its label,
		// so a fixed panel stopped fitting the moment a tab was added or a label grew. Take whichever is
		// wider - the content minimum or the strip plus its insets - so the tab row always seats.
		constexpr int content_min_width = 360; // the Graphics rows' own comfortable width
		constexpr int tab_side_inset = 8;      // dialog.cpp tab_left_inset, mirrored on the right
		const int tab_width = tab_strip::measure_total_width(tab_labels(), ctx.dialog_font_label,
		                                                     ctx.ui_widgets[ui_widgets::content_box]) +
		                      tab_side_inset * 2;
		set_size(std::max(content_min_width, tab_width), 340); // 340 fits the Debug tab without scrolling
		// centre on the whole window (ui_width wide), not the 4:3 sub-view; the UI logical height is fixed at 480
		center_in(ctx.target.ui_width(), 480);

		// Both display lists must exist BEFORE the controls are built: a row's option text and its initial
		// pick are resolved from them through the catalog's binding. Both surfaces build them the same way,
		// so the detection itself is shared (settings_controls.h) - only this window logs what it found.
		m_resolutions = detect_resolutions(ctx.target, ctx.graphics);
		std::string detected;
		for (const auto& [w, h] : m_resolutions)
		{
			detected += (detected.empty() ? "" : ", ") + std::to_string(w) + "x" + std::to_string(h);
		}
		hb::log::info("settings: {} display resolutions detected ({})", m_resolutions.size(), detected);
		m_refresh_rates = detect_refresh_rates(ctx.target);

		// Every catalog row's control, in one call: the bank creates it, fills its options from the row
		// (static list or the display's own), and seeds its value through the row's read(). This replaced
		// the ~55 hand-written seeding lines that used to stand here, and the drift they invited.
		m_controls.build(values(ctx));

		// Aspect only means something FULLSCREEN, where the output may not match the view's shape - a
		// window is exactly its resolution, so there is nothing to letterbox. Offered in BOTH fullscreen
		// modes (borderless and exclusive), disabled windowed.
		if (dropdown* aspect = m_controls.find(settings_catalog::setting_id::aspect_ratio).drop)
		{
			aspect->set_enabled(ctx.graphics.mode != window_mode::windowed);
		}

		// sound: a volume slider + mute checkbox per row (master's mute is the global gate), seeded from
		// the live mixer settings. The Sound page is generated per channel rather than catalog-declared,
		// so these controls stay ours.
		m_master_volume.set_range(volume_slider_min, volume_slider_max, volume_slider_step);
		m_master_volume.set_value(volume_fraction(ctx.sound.master_volume));
		m_master_enabled.set_value(!ctx.sound.master_muted); // checked = plays
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			m_channel_volume[channel].set_range(volume_slider_min, volume_slider_max, volume_slider_step);
			m_channel_volume[channel].set_value(volume_fraction(ctx.sound.channel_volume[channel]));
			m_channel_enabled[channel].set_value(!ctx.sound.channel_muted[channel]);
		}

		capture_committed();
	}

	settings_catalog::settings_bundle settings_dialog::values(screen_context& ctx) const
	{
		return settings_catalog::settings_bundle{ctx.graphics, ctx.game, ctx.sound,
		                                         settings_catalog::runtime_options{m_resolutions, m_refresh_rates}};
	}

	bool settings_dialog::is_staged(settings_catalog::setting_id which)
	{
		return std::find(staged_display_ids.begin(), staged_display_ids.end(), which) != staged_display_ids.end();
	}

	int settings_dialog::selection_of(settings_catalog::setting_id which) const
	{
		const bound_setting row = m_controls.find(which);
		return row.drop != nullptr ? row.drop->selected() : 0;
	}

	void settings_dialog::capture_committed()
	{
		for (std::size_t i = 0; i < staged_display_ids.size(); ++i)
		{
			m_committed[i] = selection_of(staged_display_ids[i]);
		}
	}

	void settings_dialog::mirror_live(screen_context& ctx, std::span<const settings_catalog::setting_id> which)
	{
		const settings_catalog::settings_bundle live = values(ctx);
		for (const settings_catalog::setting_id id : which)
		{
			load_control(m_controls.find(id), live);
		}
	}

	void settings_dialog::set_session_actions(std::function<void()> on_switch_character, std::function<void()> on_logout)
	{
		m_on_switch_character = std::move(on_switch_character);
		m_on_logout = std::move(on_logout);
	}

	std::vector<std::string> settings_dialog::tab_labels() const
	{
		// order and membership come from the catalog, so the tabs cannot drift from the front-end screen's
		// category list (active_categories already omits Debug outside DEF_CLAUDE_TESTING)
		std::vector<std::string> labels;
		for (const settings_catalog::category which : settings_catalog::active_categories())
		{
			labels.emplace_back(lang::get(settings_catalog::label_of(which)));
		}
		return labels;
	}

	int settings_dialog::page_content_height(int page) const
	{
		// Sound is generated per channel; every other page is MEASURED from the catalog rows, so a setting
		// added to the table can never be laid out below the scroll extent and become unreachable - which
		// is what the hand-maintained row counts here used to risk.
		if (category_of(page) == settings_catalog::category::sound)
		{
			// one row for the master slider + one [mute + label + slider] row per channel
			return row_pad + (1 + sound_channel_count) * row_h;
		}
		// the SAME walk layout_rows and render_rows run, so the extent can never disagree with where the rows
		// actually land
		section_band_walk walk{dialog_sections, row_pad, row_h};
		for (const bound_setting& row : rows_for(page))
		{
			walk.next(row.def->section);
		}
		int height = walk.end_y();
		if (category_of(page) == settings_catalog::category::graphics)
		{
			height += row_pad; // Apply lives in the footer; leave it breathing room
		}
		return height;
	}

	bool settings_dialog::resolution_pending() const
	{
		for (std::size_t i = 0; i < staged_display_ids.size(); ++i)
		{
			if (selection_of(staged_display_ids[i]) != m_committed[i])
			{
				return true;
			}
		}
		return false;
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

	void settings_dialog::apply_sound_live(screen_context& ctx)
	{
		// live-apply: currently-playing voices adopt the new mix immediately, then persist the choice
		run_applies(ctx, settings_catalog::apply_flags::reapply_audio | settings_catalog::apply_flags::persist_sound);
	}

	void settings_dialog::reset_display_controls(screen_context& ctx)
	{
		// Re-seed the staged dropdowns from the live config (the revert path), then treat what they now show
		// as committed so Apply stops pending.
		// NOTE the REFRESH-RATE row is deliberately not re-seeded, which is what the code this replaced did:
		// a revert restores the previous rate to the config but leaves the dropdown showing the reverted-away
		// one - and then records THAT as committed. Preserved exactly; it is a latent bug, not a design.
		const settings_catalog::settings_bundle live = values(ctx);
		for (const settings_catalog::setting_id which : staged_display_ids)
		{
			if (which != settings_catalog::setting_id::refresh_rate)
			{
				load_control(m_controls.find(which), live);
			}
		}
		capture_committed();
	}

	void settings_dialog::commit_resolution(screen_context& ctx)
	{
		const graphics_settings previous = ctx.graphics; // for the revert
		// The staged rows commit TOGETHER and only here: a display mode is a (size, rate, aspect) pick and
		// the UI scale re-bakes with it, so all five are written first and the side effects they declare run
		// ONCE for the union - the window, then the font bake, then the renderer, then the save (run_applies
		// fixes that order). Each row's write is its own; nothing here knows which field it lands in.
		settings_catalog::settings_bundle live = values(ctx);
		settings_catalog::apply_flags staged_applies = settings_catalog::apply_flags::none;
		for (const bound_setting& row : rows_for(page_graphics))
		{
			if (!is_staged(row.def->id))
			{
				continue;
			}
			store_control(row, live);
			staged_applies = staged_applies | row.def->on_change;
		}
		run_applies(ctx, staged_applies);
		capture_committed();

		// gate it behind a blocking confirm that auto-reverts after 15s if the user does nothing (so a broken
		// resolution can never lock them out). ctx is the session-lived screen_context; `this` stays alive
		// because the modal blocks closing the Settings window beneath it.
		auto on_keep = []() {}; // the applied settings stay (already persisted)
		auto on_revert = [this, &ctx, previous, staged_applies]() {
			ctx.graphics.output_width = previous.output_width;
			ctx.graphics.output_height = previous.output_height;
			ctx.graphics.mode = previous.mode;
			ctx.graphics.ui_scale = previous.ui_scale;
			ctx.graphics.refresh_rate = previous.refresh_rate;
			ctx.graphics.aspect = previous.aspect;
			run_applies(ctx, staged_applies); // undo exactly what the commit applied, in the same order
			reset_display_controls(ctx);
		};
		auto confirm = std::make_unique<confirm_dialog>(
			dialog_id::settings_confirm, std::string(lang::get("settings.confirm_display_title")),
			std::string(lang::get("settings.confirm_display_body")), 15.0, std::move(on_keep),
			std::move(on_revert));
		confirm->center_in(ctx.target.ui_width(), 480); // centre on the whole window (its ctor centred in 640)
		spawn(std::move(confirm));
	}

	settings_catalog::category settings_dialog::category_of(int page)
	{
		const auto categories = settings_catalog::active_categories();
		const std::size_t index = static_cast<std::size_t>(page);
		return index < categories.size() ? categories[index] : settings_catalog::category::system;
	}

	std::vector<bound_setting> settings_dialog::rows_for(int page) const
	{
		// the forty-case switch that used to stand here is gone: the bank holds one control per catalog row,
		// so a page's rows are simply that category's, in its order, with their controls attached
		return m_controls.rows_of(category_of(page));
	}

	void settings_dialog::layout_rows(const rect& area, int top_y, const std::vector<bound_setting>& rows)
	{
		section_band_walk walk{dialog_sections, top_y + row_pad, row_h};
		const int control_w = std::min(control_max_w, area.width - label_col);
		for (const bound_setting& row : rows)
		{
			const section_band_walk::placement at = walk.next(row.def->section);
			// controls RIGHT-align to the panel edge while labels stay left, so they share one right margin -
			// the same alignment the front-end Settings page uses
			const int control_x = area.x + area.width - control_w;
			if (row.tog != nullptr)
			{
				// checkbox at the row's right edge, label left - matching the front-end page and the column
				// every other control's right edge sits in. The whole row stays clickable.
				row.tog->set_box_on_right(true);
				row.tog->set_bounds(rect{area.x + at.indent, at.row_y, area.width - at.indent, row_h});
			}
			else if (row.drop != nullptr)
			{
				row.drop->set_bounds(rect{control_x, at.row_y + (row_h - control_h) / 2, control_w, control_h});
			}
			else if (row.sld != nullptr)
			{
				row.sld->set_bounds(rect{control_x, at.row_y + (row_h - control_h) / 2, control_w, control_h});
			}
		}
	}

	void settings_dialog::render_rows(renderer& target, const rect& area,
	                                  const std::vector<bound_setting>& rows, screen_context& ctx)
	{
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		font& body = ctx.dialog_font_regular;
		// Walk the same accumulation layout_rows used, from the same origin, so the headings land in the
		// bands it reserved. Deriving it here (rather than reading a control's rect) keeps this working
		// for toggles, which position themselves and expose no bounds.
		section_band_walk walk{dialog_sections, m_top_y + row_pad, row_h};
		// the hover hint is resolved HERE (not in layout) because only the render pass knows the cursor in
		// this window's own space; render_cursor_overlay draws it afterwards, at the cursor
		int cursor_x = 0;
		int cursor_y = 0;
		cursor_local_point(ctx, cursor_x, cursor_y);
		m_hover.set_candidate({});
		for (const bound_setting& row : rows)
		{
			const section_band_walk::placement at = walk.next(row.def->section);
			if (at.opens_section)
			{
				// set apart from its rows the same three ways the front-end page does it - a DIFFERENT ink
				// (pale parchment against the rows' gold), a rule across the content, and the rows indented
				// under it - so a heading is not mistaken for another setting
				body.draw_text(target, lang::get(row.def->section), area.x, at.heading_y, section_heading_color);
				const int rule_y = at.heading_y + body.get_line_height() + dialog_sections.rule_gap;
				target.fill_rect(rect{area.x, rule_y, area.width, section_rule_thickness}, section_rule_color);
			}
			const int indent = at.indent;
			const int y = at.row_y;
			const std::string_view label = lang::get(row.def->label);
			const int label_y = y + (row_h - body.get_line_height()) / 2;
			int badge_x = 0; // where this row's info badge goes, once its label has been drawn
			if (row.tog != nullptr)
			{
				row.tog->render(target, kit, body, label, ui_colors::gold_label);
				badge_x = area.x + indent + body.measure_text(label);
			}
			else
			{
				body.draw_text(target, label, area.x + indent, label_y, ui_colors::gold_label);
				badge_x = area.x + indent + body.measure_text(label);
				if (row.drop != nullptr)
				{
					row.drop->render_closed(target, kit, body);
				}
				else
				{
					row.sld->render(target, kit, body);
				}
			}
			// a label carrying a hint gets a small circled "i" after it, so it is discoverable rather than
			// something the player has to hover blindly to find
			if (!row.def->hint.empty())
			{
				draw_hint_marker(target, ctx.dialog_font_icon, badge_x, label_y, ui_colors::panel_hint);
			}
			// the hint belongs to the LABEL column, not the whole row: resting on a control should not cover
			// it with a tooltip while it is being adjusted. It is also clamped to the visible content area -
			// rows keep their laid-out y when scrolled out of the viewport, so without this a row below the
			// fold claims the hover and the tab strip beneath the window shows a hint for an unseen row.
			if (!row.def->hint.empty() && area.contains(cursor_x, cursor_y))
			{
				const int label_x = area.x + indent;
				const rect label_area{label_x, y,
				                      body.measure_text(label) +
				                          hint_marker_width(ctx.dialog_font_icon),
				                      row_h};
				if (label_area.contains(cursor_x, cursor_y))
				{
					m_hover.set_candidate(row.def->hint);
				}
			}
		}
	}

	void settings_dialog::layout_sound(const rect& area, int top_y, screen_context& ctx)
	{
		// one row per entry: [label] [slider] [on/off box] - label left, controls right, matching every
		// other tab. The box is an ENABLED tick (checked = the sound plays), not a mute.
		int y = top_y + row_pad;
		const int box_col = mute_column_width(ctx);
		const int control_w = std::min(control_max_w, area.width - label_col) - box_col;
		const auto place_row = [&](slider& control, toggle& box) {
			const int control_y = y + (row_h - control_h) / 2;
			control.set_bounds(rect{area.x + area.width - box_col - control_w, control_y, control_w, control_h});
			// the tick owns only the rightmost column, so the slider keeps its own hit area intact
			box.set_box_on_right(true);
			box.set_bounds(rect{area.x + area.width - box_col, y, box_col, row_h});
		};
		// the master row's box is the GLOBAL gate, in the same column as the channels'
		place_row(m_master_volume, m_master_enabled);
		y += row_h;
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			place_row(m_channel_volume[channel], m_channel_enabled[channel]);
			y += row_h;
		}
	}

	void settings_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		static_cast<void>(ctx);
		m_top_y = top_y;
		if (category_of(page) == settings_catalog::category::sound)
		{
			layout_sound(area, top_y, ctx); // per-channel rows, generated rather than declared
			return;
		}
		layout_rows(area, top_y, rows_for(page)); // System's read-outs have no controls, so this no-ops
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
			// server time: extrapolated from the last in-world sync (the world-server probe updates the
			// session); shown in UTC since the server's clock is absolute. Ping is the last round-trip.
			std::string server_time{lang::get("settings.value_not_connected")};
			std::string ping{lang::get("settings.value_none")};
			if (ctx.session.has_server_time)
			{
				const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
				                         std::chrono::steady_clock::now() - ctx.session.server_synced_at)
				                         .count();
				const std::time_t when = static_cast<std::time_t>(ctx.session.server_unix_seconds) + elapsed;
				std::tm utc{};
				gmtime_s(&utc, &when); // the server epoch is absolute; show it in UTC
				std::array<char, 32> buffer{};
				std::snprintf(buffer.data(), buffer.size(), "%02d:%02d:%02d UTC", utc.tm_hour, utc.tm_min, utc.tm_sec);
				server_time = buffer.data();
			}
			if (ctx.session.has_server_ping)
			{
				ping = std::vformat(lang::get("settings.value_ping_ms"),
				                    std::make_format_args(ctx.session.server_ping_ms));
			}
			// the LABELS come from the catalog like every other page (so both surfaces name these the same);
			// only the values are computed here
			int y = m_top_y + row_pad;
			for (const bound_setting& row : rows_for(page))
			{
				std::string value;
				switch (row.def->id)
				{
				case settings_catalog::setting_id::info_local_time: value = local_time_string(); break;
				case settings_catalog::setting_id::info_server_time: value = server_time; break;
				case settings_catalog::setting_id::info_ping: value = ping; break;
				case settings_catalog::setting_id::info_renderer:
					value = std::string(ctx.target.get_backend_name());
					break;
				case settings_catalog::setting_id::info_resolution:
					value = std::to_string(ctx.graphics.output_width) + " x " +
					        std::to_string(ctx.graphics.output_height);
					break;
				case settings_catalog::setting_id::info_window:
					value = lang::get(ctx.graphics.mode == window_mode::windowed ? "settings.value_windowed"
					                                                            : "settings.value_borderless");
					break;
				default:
					break;
				}
				body.draw_text(target, lang::get(row.def->label), area.x, y, ui_colors::gold_label);
				// read-out values right-align to the same margin the controls do, so System reads as one
				// column with the rest of the tabs
				body.draw_text(target, value, area.x + area.width - body.measure_text(value), y,
				               ui_colors::panel_body);
				y += row_h;
			}
		}
		else if (page == page_graphics)
		{
			// Two rows' availability follows the STAGED window-mode pick, not the committed one.
			// Borderless fullscreen fills the desktop at ITS resolution, so the choice does not apply there.
			// Windowed sizes the window, and exclusive fullscreen puts the size in the display mode - both use it.
			const int mode_pick = selection_of(settings_catalog::setting_id::window_mode);
			if (dropdown* resolution = m_controls.find(settings_catalog::setting_id::resolution).drop)
			{
				resolution->set_enabled(mode_pick != settings_catalog::window_mode_option_borderless);
			}
			// ...and the aspect only applies fullscreen: a window is exactly its resolution, no bars
			if (dropdown* aspect = m_controls.find(settings_catalog::setting_id::aspect_ratio).drop)
			{
				aspect->set_enabled(mode_pick != settings_catalog::window_mode_option_windowed);
			}
			render_rows(target, area, rows_for(page), ctx);
		}
		else if (page == page_game)
		{
			// mirror live state into the controls: these fields are also flipped from outside this dialog
			// (Ctrl+M, the drop-confirm modal, the sell "Skip" tick), so the tab must not disagree
			mirror_live(ctx, live_game_ids);
			render_rows(target, area, rows_for(page), ctx);
		}
		else if (page == page_sound)
		{
			// [mute checkbox] [label] [slider] rows; every row carries a mute box (master's is the global
			// gate), and the labels indent past the checkbox column so they + the sliders read as a grid
			const auto volume_row = [&](slider& control, toggle& box, std::string_view label) {
				const rect bounds = control.bounds();
				const int label_y = bounds.y + (control_h - body.get_line_height()) / 2;
				body.draw_text(target, label, area.x, label_y, ui_colors::gold_label);
				control.render(target, kit, body);
				box.render(target, kit, body, {}); // the bare tick; the row's own label names it
			};
			volume_row(m_master_volume, m_master_enabled, lang::get("settings.sound_master"));
			for (int channel = 0; channel < sound_channel_count; ++channel)
			{
				volume_row(m_channel_volume[channel], m_channel_enabled[channel],
				           lang::get(channel_label_ids[channel]));
			}
		}
#ifdef DEF_CLAUDE_TESTING
		else if (page == page_debug)
		{
			// mirror the live state into the controls each frame so the keyboard shortcuts (which drive the
			// same fields) and the tab never disagree - EVERY row here, since every one of them has a key
			const settings_catalog::settings_bundle live = values(ctx);
			for (const bound_setting& row : rows_for(page))
			{
				load_control(row, live);
			}
			render_rows(target, area, rows_for(page), ctx);
		}
#endif
	}

	void settings_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		// Dwell timing for the hover hint. render_rows resolves WHICH label is under the cursor (only the
		// render pass knows the cursor in this window's own space); this times how long it has been the same
		// one, so a hint appears only after the cursor rests rather than flashing as it crosses the page.
		m_hover.update(step_seconds);
	}

	void settings_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		// suppressed while a dropdown list is open: the list is the thing being read, and a hint over it would
		// cover the options
		if (!m_hover.ready() || page_has_open_popup(active_page()))
		{
			return;
		}
		// cursor-anchored, and drawn inside the manager's scale-about-cursor scope, so the hint is the same
		// size as the window it explains. The DIALOG-density face for the same reason: that set is baked at
		// screen density times the UI scale, which is exactly the density this scope draws at, and a glyph
		// atlas is only crisp when the two match (the screen-density face here was the 1.33x fault).
		draw_hint_tooltip(target, ctx.dialog_font_regular, lang::get(m_hover.candidate()), ctx.mouse_x,
		                  ctx.mouse_y, ctx.target.ui_width(), ui_view_height);
	}

	void settings_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
	{
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		font& body = ctx.dialog_font_regular;
		// render_popup is a no-op while closed, and only one list is ever open, so this draws exactly the
		// one the old per-page chains did
		for (const bound_setting& row : rows_for(page))
		{
			if (row.drop != nullptr)
			{
				row.drop->render_popup(target, kit, body);
			}
		}
	}

	bool settings_dialog::page_has_open_popup(int page) const
	{
		for (const bound_setting& row : rows_for(page))
		{
			if (row.drop != nullptr && row.drop->is_open())
			{
				return true;
			}
		}
		return false;
	}

	bool settings_dialog::route_open_dropdown(const event& incoming, screen_context& ctx)
	{
		// Every catalog row, not just the active page's: a list left open when the tab changed still owns the
		// event stream until a click closes it, which is what the hand-written chain this replaces did. Only
		// one is ever open (the open one takes every event, so a click never reaches another one's box), so
		// the scan order cannot matter.
		for (const settings_catalog::category which : settings_catalog::active_categories())
		{
			for (const bound_setting& row : m_controls.rows_of(which))
			{
				if (row.drop == nullptr || !row.drop->is_open())
				{
					continue;
				}
				bool changed = false;
				// a staged row's pick only records the selection here; the Apply button commits it
				if (row.drop->handle_event(incoming, changed) && changed && !is_staged(row.def->id))
				{
					settings_catalog::settings_bundle live = values(ctx);
					store_control(row, live);
					run_applies(ctx, row.def->on_change);
				}
				return true;
			}
		}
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
		if (page == page_sound)
		{
			bool changed = false;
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
			if (m_master_enabled.handle_event(incoming, changed))
			{
				if (changed)
				{
					ctx.sound.master_muted = !m_master_enabled.value(); // the global gate; checked = plays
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
				if (m_channel_enabled[channel].handle_event(incoming, changed))
				{
					if (changed)
					{
						ctx.sound.channel_muted[channel] = !m_channel_enabled[channel].value();
						apply_sound_live(ctx);
					}
					return true;
				}
			}
			return false;
		}
		// Every other page is TABLE-DRIVEN: feed the event to each row's control in catalog order and, on a
		// change, let the row's own write land the value and its declared applies run. The rows do not
		// overlap, so at most one consumes a given event - which is why the chain this replaces could list
		// them in any order it liked.
		settings_catalog::settings_bundle live = values(ctx);
		for (const bound_setting& row : rows_for(page))
		{
			bool changed = false;
			if (!handle_row_event(row, incoming, changed))
			{
				continue;
			}
			// a staged display row only records the pick here; the footer's Apply button commits it
			if (changed && !is_staged(row.def->id))
			{
				store_control(row, live);
				run_applies(ctx, row.def->on_change);
			}
			return true;
		}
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
		body.draw_text(target, lang::get("settings.apply_prompt"), footer.x, hint_y, ui_colors::gold_label);
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label, apply_button_rect(footer),
		                lang::get("settings.apply"), ui_widgets::kit_btn_m_normal, m_apply_hover, false);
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

#ifdef DEF_CLAUDE_TESTING
	void settings_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		// The FOOTER only. The window's own setting rows are deliberately not enumerated here: they are the
		// same catalog rows the front-end Settings SCREEN reports in full, and they live inside a scroll
		// viewport the base gates presses against - so a report of them would have to reproduce that clip to
		// be honest. The footer is what is unique to this window, and it carries the three actions nothing
		// else in the world can reach: Apply (a staged display change) and the two session exits.
		const rect footer = agent_footer_rect(ctx);
		if (footer.height <= 0)
		{
			return; // the footer takes no space at all unless one of the two cases below is live
		}
		const int page = active_page();
		if (page == page_system && has_session_actions())
		{
			rect switch_rect{};
			rect logout_rect{};
			system_footer_buttons(footer, switch_rect, logout_rect);
			add_widget(out, "switch_character", widget_kind::button, lang::get("world.switch_character"),
			           switch_rect);
			add_widget(out, "logout", widget_kind::button, lang::get("world.logout"), logout_rect);
			return;
		}
		if (page == page_graphics && resolution_pending())
		{
			// the Apply button EXISTS only while a display change is staged - reported when it is there, and
			// absent when it is not, which is exactly what "is my change pending?" looks like from a test
			add_widget(out, "apply", widget_kind::button, lang::get("settings.apply"), apply_button_rect(footer));
		}
	}
#endif

} // namespace hb::client
