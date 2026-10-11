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
#include <chrono>
#include <ctime>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	bool settings_dialog::handle_row_event(const bound_setting& row, const event& incoming, bool& changed)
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
		if (row.seg != nullptr)
		{
			return row.seg->handle_event(incoming, changed);
		}
		return false;
	}

	int settings_dialog::mute_column_width()
	{
		return checkbox_size + checkbox_label_gap;
	}

	settings_dialog::settings_dialog(screen_context& ctx)
		// safe to resolve the title here: the registry mints this lazily on open, long after lang::load
		: closable_dialog(dialog_id::settings, std::string(lang::get("settings.window_title")), dialog_tier::normal)
	{
		// the width follows the TABS, so the strip always seats as tabs are added or labels grow
		const int tab_width = tab_strip::measure_total_width(tab_labels(), ctx.dialog_font_label,
		                                                     ctx.ui_widgets[ui_widgets::content_box]) +
		                      tab_side_inset * 2;
		set_size(std::max(content_min_width, tab_width), panel_height);
		center_in(ctx.target.ui_width(), dialog_view_height); // the whole window, not the 4:3 sub-view

		// both display lists must exist BEFORE the controls are built: rows resolve options and picks from them
		m_resolutions = detect_resolutions(ctx.target, ctx.graphics);
		std::string detected;
		for (const auto& [w, h] : m_resolutions)
		{
			detected += (detected.empty() ? "" : ", ") + std::to_string(w) + "x" + std::to_string(h);
		}
		hb::log::info("settings: {} display resolutions detected ({})", m_resolutions.size(), detected);
		m_refresh_rates = detect_refresh_rates(ctx.target);

		m_controls.build(values(ctx)); // every catalog row's control, options filled and value seeded

		// aspect only means something fullscreen: a window is exactly its resolution, nothing to letterbox
		if (dropdown* aspect = m_controls.find(settings_catalog::setting_id::aspect_ratio).drop)
		{
			aspect->set_enabled(ctx.graphics.mode != window_mode::windowed);
		}

		// sound: generated per channel, so these controls stay ours, seeded from the live mixer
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

	// (see .claude/design/decisions/settings-window.md)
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
		// from the catalog, so the tabs cannot drift from the front-end screen's categories
		std::vector<std::string> labels;
		for (const settings_catalog::category which : settings_catalog::active_categories())
		{
			labels.emplace_back(lang::get(settings_catalog::label_of(which)));
		}
		return labels;
	}

	int settings_dialog::page_content_height(int page) const
	{
		// measured from the catalog rows, so a new setting can never land below the scroll extent
		// the Sound page's catalog rows start under its generated volume rows
		const int table_top = category_of(page) == settings_catalog::category::sound ? sound_volume_rows_height() : 0;
		// the SAME walk layout_rows and render_rows run
		section_band_walk walk{dialog_sections, table_top + row_pad, row_h};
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

	// (see .claude/design/decisions/settings-window.md)
	void settings_dialog::reset_display_controls(screen_context& ctx)
	{
		// the revert path: re-seed every staged dropdown, refresh rate included (HB-0187), and treat them as committed
		const settings_catalog::settings_bundle live = values(ctx);
		for (const settings_catalog::setting_id which : staged_display_ids)
		{
			load_control(m_controls.find(which), live);
		}
		capture_committed();
	}

	// (see .claude/design/decisions/settings-window.md)
	void settings_dialog::commit_resolution(screen_context& ctx)
	{
		const graphics_settings previous = ctx.graphics; // for the revert
		// the staged rows commit TOGETHER: all written first, then their applies run once for the union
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

		// a confirm that auto-reverts on the timeout; `this` outlives it (the modal blocks closing this window)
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
			std::string(lang::get("settings.confirm_display_body")), resolution_confirm_timeout_seconds,
			std::move(on_keep), std::move(on_revert));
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
		return m_controls.rows_of(category_of(page));
	}

	void settings_dialog::layout_rows(const rect& area, int top_y, const std::vector<bound_setting>& rows,
	                                  screen_context& ctx)
	{
		section_band_walk walk{dialog_sections, top_y + row_pad, row_h};
		const int control_w = std::min(control_max_w, area.width - label_col);
		for (const bound_setting& row : rows)
		{
			const section_band_walk::placement at = walk.next(row.def->section);
			// controls RIGHT-align to one margin while labels stay left, as on the front-end page
			const int control_x = area.x + area.width - control_w;
			if (row.tog != nullptr)
			{
				// the box in the right-edge column, label left; the whole row stays clickable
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
			else if (row.seg != nullptr)
			{
				font& body = ctx.dialog_font_regular;
				const int label_end = area.x + at.indent + body.measure_text(lang::get(row.def->label)) +
				                      hint_marker_width(ctx.dialog_font_icon);
				// segments are buttons, so they measure and draw in the kit button label face
				row.seg->set_bounds(place_segmented(*row.seg, ctx.dialog_font_label, label_end, area.x + area.width,
				                                    control_w, at.row_y + (row_h - control_h) / 2, control_h));
			}
		}
	}

	void settings_dialog::render_rows(renderer& target, const rect& area,
	                                  const std::vector<bound_setting>& rows, screen_context& ctx)
	{
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		font& body = ctx.dialog_font_regular;
		// layout_rows' walk from the same origin, so headings land in its bands (toggles expose no bounds)
		section_band_walk walk{dialog_sections, m_top_y + row_pad, row_h};
		// the hover hint resolves here: only the render pass knows the cursor in this window's space
		int cursor_x = 0;
		int cursor_y = 0;
		cursor_local_point(ctx, cursor_x, cursor_y);
		m_hover.set_candidate({});
		for (const bound_setting& row : rows)
		{
			const section_band_walk::placement at = walk.next(row.def->section);
			if (at.opens_section)
			{
				// set apart as on the front-end page: a different ink, a rule, and the rows indented under it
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
				row.tog->render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body, label, ui_colors::gold_label);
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
				else if (row.seg != nullptr)
				{
					row.seg->render(target, ctx.dialog_font_label);
				}
				else
				{
					row.sld->render(target, kit, body);
				}
			}
			// a label carrying a hint gets a small circled "i", so the hint is discoverable
			if (!row.def->hint.empty())
			{
				draw_hint_marker(target, ctx.dialog_font_icon, badge_x, label_y, ui_colors::panel_hint);
			}
			// the LABEL column only (never over a control being adjusted), and only inside the visible area:
			// a row scrolled out of view keeps its y and would otherwise claim the hover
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

	void settings_dialog::layout_sound(const rect& area, int top_y)
	{
		// [label] at the left edge, [slider][box] right-aligned; the box is an ENABLED tick (checked = plays)
		int y = top_y + row_pad;
		const int box_col = mute_column_width();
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
		m_top_y = top_y;
		if (category_of(page) == settings_catalog::category::sound)
		{
			layout_sound(area, top_y); // per-channel rows, generated rather than declared
			// then the specific-sound toggles, from the catalog like any other page
			m_top_y = top_y + sound_volume_rows_height();
			layout_rows(area, m_top_y, rows_for(page), ctx);
			return;
		}
		layout_rows(area, top_y, rows_for(page), ctx); // System's read-outs have no controls, so this no-ops
	}

	void settings_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		switch (page)
		{
		case page_system:
			render_system_page(target, area, ctx);
			break;
		case page_graphics:
			render_graphics_page(target, area, ctx);
			break;
		case page_game:
			render_game_page(target, area, ctx);
			break;
		case page_sound:
			render_sound_page(target, area, ctx);
			break;
#ifdef DEF_CLAUDE_TESTING
		case page_debug:
			render_debug_page(target, area, ctx);
			break;
#endif
		default:
			break;
		}
	}

	std::string settings_dialog::server_time_text(screen_context& ctx)
	{
		// extrapolated from the last in-world sync, in UTC since the server's clock is absolute
		const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
		                         std::chrono::steady_clock::now() - ctx.session.server_synced_at)
		                         .count();
		const std::time_t when = static_cast<std::time_t>(ctx.session.server_unix_seconds) + elapsed;
		std::tm utc{};
		gmtime_s(&utc, &when);
		return std::vformat(lang::get("settings.value_server_time"),
		                    std::make_format_args(utc.tm_hour, utc.tm_min, utc.tm_sec));
	}

	std::string settings_dialog::info_value(settings_catalog::setting_id which, screen_context& ctx,
	                                        const std::string& server_time, const std::string& ping)
	{
		switch (which)
		{
		case settings_catalog::setting_id::info_local_time:
			return local_time_string();
		case settings_catalog::setting_id::info_server_time:
			return server_time;
		case settings_catalog::setting_id::info_ping:
			return ping;
		case settings_catalog::setting_id::info_renderer:
			return std::string(ctx.target.get_backend_name());
		case settings_catalog::setting_id::info_resolution:
			return std::vformat(lang::get("settings.value_resolution"),
			                    std::make_format_args(ctx.graphics.output_width, ctx.graphics.output_height));
		case settings_catalog::setting_id::info_window:
			return std::string(lang::get(ctx.graphics.mode == window_mode::windowed ? "settings.value_windowed"
			                                                                        : "settings.value_borderless"));
		default:
			return {};
		}
	}

	void settings_dialog::render_system_page(renderer& target, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		std::string server_time{lang::get("settings.value_not_connected")};
		std::string ping{lang::get("settings.value_none")};
		if (ctx.session.has_server_time)
		{
			server_time = server_time_text(ctx);
		}
		if (ctx.session.has_server_ping)
		{
			ping = std::vformat(lang::get("settings.value_ping_ms"), std::make_format_args(ctx.session.server_ping_ms));
		}
		// the labels come from the catalog like every other page; only the values are computed here
		int y = m_top_y + row_pad;
		for (const bound_setting& row : rows_for(page_system))
		{
			const std::string value = info_value(row.def->id, ctx, server_time, ping);
			body.draw_text(target, lang::get(row.def->label), area.x, y, ui_colors::gold_label);
			// values right-align to the controls' margin, so System reads as one column with the other tabs; measured
			// as drawn, since a UI-scale scope can widen the run past measure_text (HB-0297)
			body.draw_text(target, value, area.x + area.width - body.measure_text_drawn(target, value), y,
			               ui_colors::panel_body);
			y += row_h;
		}
	}

	void settings_dialog::render_graphics_page(renderer& target, const rect& area, screen_context& ctx)
	{
		// availability follows the STAGED window-mode pick: borderless fills the desktop at ITS resolution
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
		render_rows(target, area, rows_for(page_graphics), ctx);
	}

	void settings_dialog::render_game_page(renderer& target, const rect& area, screen_context& ctx)
	{
		mirror_live(ctx, live_game_ids); // so the tab never disagrees with the outside changes
		render_rows(target, area, rows_for(page_game), ctx);
	}

	void settings_dialog::render_sound_page(renderer& target, const rect& area, screen_context& ctx)
	{
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		font& body = ctx.dialog_font_regular;
		font& box_font = checkbox_font(ctx.fonts, window_scale(ctx));
		const auto volume_row = [&](slider& control, toggle& box, std::string_view label) {
			const rect bounds = control.bounds();
			const int label_y = bounds.y + (control_h - body.get_line_height()) / 2;
			body.draw_text(target, label, area.x, label_y, ui_colors::gold_label);
			control.render(target, kit, body);
			box.render(target, box_font, body, {}); // the bare tick; the row's own label names it
		};
		volume_row(m_master_volume, m_master_enabled, lang::get("settings.sound_master"));
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			volume_row(m_channel_volume[channel], m_channel_enabled[channel], lang::get(channel_label_ids[channel]));
		}
		render_rows(target, area, rows_for(page_sound), ctx);
	}

	int settings_dialog::sound_volume_rows_height()
	{
		return (master_rows + sound_channel_count) * row_h;
	}

#ifdef DEF_CLAUDE_TESTING
	void settings_dialog::render_debug_page(renderer& target, const rect& area, screen_context& ctx)
	{
		// every dev row has a keyboard shortcut driving the same field, so mirror them all each frame
		const settings_catalog::settings_bundle live = values(ctx);
		for (const bound_setting& row : rows_for(page_debug))
		{
			load_control(row, live);
		}
		render_rows(target, area, rows_for(page_debug), ctx);
	}
#endif

	void settings_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		// times how long the same hint has been under the cursor, so it shows only once the cursor rests
		m_hover.update(step_seconds);
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	void settings_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		// suppressed while a list is open: a hint would cover the options being read
		if (!m_hover.ready() || page_has_open_popup(active_page()))
		{
			return;
		}
		// inside the scale-about-cursor scope, so the DIALOG-density face matches its draw density
		draw_hint_tooltip(target, ctx.dialog_font_regular, lang::get(m_hover.candidate()), ctx.mouse_x,
		                  ctx.mouse_y, ctx.target.ui_width(), dialog_view_height);
	}

	void settings_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
	{
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		font& body = ctx.dialog_font_regular;
		// render_popup is a no-op while closed, and only one list is ever open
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

	// (see .claude/design/decisions/settings-window.md)
	bool settings_dialog::route_open_dropdown(const event& incoming, screen_context& ctx)
	{
		// every catalog row, not just this page's: a list left open across a tab change still owns the events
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
		if (route_open_dropdown(incoming, ctx))
		{
			return true;
		}
		if (page == page_sound && handle_sound_event(incoming, ctx))
		{
			return true;
		}
		// table-driven: the rows do not overlap, so at most one consumes the event; its own write lands it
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

	bool settings_dialog::handle_sound_event(const event& incoming, screen_context& ctx)
	{
		// the plain live path, no staged Apply: a bad volume is trivially reversible, unlike a display mode
		bool changed = false;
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

	void settings_dialog::render_system_footer(renderer& target, const rect& footer, screen_context& ctx)
	{
		// a subtle separator, then the bottom-left Switch Character / Logout buttons
		target.fill_rect(rect{footer.x, footer.y, footer.width, footer_separator_thickness}, footer_separator_color);
		rect switch_rect{};
		rect logout_rect{};
		system_footer_buttons(footer, switch_rect, logout_rect);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_font_label, switch_rect, lang::get("world.switch_character"),
		                ui_widgets::kit_btn_xl_normal, m_switch_hover, false);
		draw_kit_button(target, buttons, ctx.dialog_font_label, logout_rect, lang::get("world.logout"),
		                ui_widgets::kit_btn_l_normal, m_logout_hover, false);
	}

	void settings_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		if (page == page_system && has_session_actions())
		{
			render_system_footer(target, footer, ctx);
			return;
		}
		if (page != page_graphics || !resolution_pending())
		{
			return;
		}
		// a subtle separator above the fixed footer, a hint, then the Apply button
		target.fill_rect(rect{footer.x, footer.y, footer.width, footer_separator_thickness}, footer_separator_color);
		font& body = ctx.dialog_font_regular;
		const int hint_y = footer.y + (footer.height - body.get_line_height()) / 2;
		body.draw_text(target, lang::get("settings.apply_prompt"), footer.x, hint_y, ui_colors::gold_label);
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label, apply_button_rect(footer),
		                lang::get("settings.apply"), ui_widgets::kit_btn_m_normal, m_apply_hover, false);
	}

	bool settings_dialog::handle_system_footer_event(const event& incoming, const rect& footer, screen_context& ctx)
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

	bool settings_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer,
	                                               screen_context& ctx)
	{
		if (page == page_system && has_session_actions())
		{
			return handle_system_footer_event(incoming, footer, ctx);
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
	std::string settings_dialog::widget_id_from(std::string_view lang_key, std::string_view strip_prefix,
	                                            std::string_view add_prefix, std::string_view add_suffix)
	{
		if (lang_key.starts_with(strip_prefix))
		{
			lang_key.remove_prefix(strip_prefix.size());
		}
		std::string id(add_prefix);
		id += lang_key;
		id += add_suffix;
		return id;
	}

	void settings_dialog::report_toggle(std::vector<agent_widget>& out, std::string id, std::string_view label,
	                                    const toggle& control, const rect& viewport)
	{
		add_widget_value(out, std::move(id), widget_kind::checkbox, label, control.bounds(),
		                 std::string(checkbox_value(control.value())), control.enabled());
		clip_widget_to(out.back(), viewport);
	}

	void settings_dialog::report_dropdown(std::vector<agent_widget>& out, std::string id, std::string_view label,
	                                      const dropdown& control, const rect& viewport)
	{
		add_widget_value(out, std::move(id), widget_kind::dropdown, label, control.bounds(),
		                 std::string(control.selected_text()), control.enabled());
		agent_widget& widget = out.back();
		widget.options = control.options();
		widget.selected = control.selected();
		if (control.is_open())
		{
			// the open list takes the next click, so its rows are what a test aims at
			const auto [first, count] = control.visible_option_span();
			widget.option_first = first;
			for (int i = first; i < first + count; ++i)
			{
				widget.option_rects.push_back(control.option_bounds(static_cast<std::size_t>(i)));
			}
		}
		clip_widget_to(widget, viewport);
	}

	void settings_dialog::report_slider(std::vector<agent_widget>& out, std::string id, std::string_view label,
	                                    const slider& control, const rect& viewport)
	{
		add_widget_value(out, std::move(id), widget_kind::slider, label, control.bounds(), control.readout_text());
		agent_widget& widget = out.back();
		widget.track = control.track_rect();
		widget.thumb = control.thumb_rect();
		clip_widget_to(widget, viewport);
	}

	void settings_dialog::report_row(std::vector<agent_widget>& out, const bound_setting& row,
	                                 const rect& viewport) const
	{
		if (row.def == nullptr || !row.has_control())
		{
			return; // a System read-out: nothing to drive
		}
		const std::string id = widget_id_from(row.def->label, row_label_prefix, {}, {});
		const std::string_view label = lang::get(row.def->label);
		if (row.tog != nullptr)
		{
			report_toggle(out, id, label, *row.tog, viewport);
		}
		else if (row.drop != nullptr)
		{
			report_dropdown(out, id, label, *row.drop, viewport);
		}
		else if (row.seg != nullptr)
		{
			report_segmented(out, id, *row.seg, viewport);
		}
		else
		{
			report_slider(out, id, label, *row.sld, viewport);
		}
	}

	void settings_dialog::report_segmented(std::vector<agent_widget>& out, const std::string& id,
	                                       const segmented_control& control, const rect& viewport)
	{
		// each segment a button of its own, "<row>.<index>", valued on/off by whether it is the pick
		for (std::size_t i = 0; i < control.options().size(); ++i)
		{
			add_widget_value(out, std::format("{}.{}", id, i), widget_kind::button, control.options()[i],
			                 control.segment_rect(i),
			                 std::string(checkbox_value(static_cast<int>(i) == control.selected())));
			clip_widget_to(out.back(), viewport);
		}
	}

	void settings_dialog::report_sound_rows(std::vector<agent_widget>& out, const rect& viewport) const
	{
		const std::string_view master_label = lang::get("settings.sound_master");
		const std::string master_key = widget_id_from("settings.sound_master", sound_label_prefix, sound_id_prefix, {});
		report_slider(out, master_key + std::string(volume_id_suffix), master_label, m_master_volume, viewport);
		report_toggle(out, master_key + std::string(enabled_id_suffix), master_label, m_master_enabled, viewport);
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			const std::string_view key = channel_label_ids[channel];
			const std::string_view label = lang::get(key);
			const std::string channel_key = widget_id_from(key, sound_label_prefix, sound_id_prefix, {});
			report_slider(out, channel_key + std::string(volume_id_suffix), label, m_channel_volume[channel], viewport);
			report_toggle(out, channel_key + std::string(enabled_id_suffix), label, m_channel_enabled[channel],
			              viewport);
		}
	}

	void settings_dialog::report_footer(std::vector<agent_widget>& out, screen_context& ctx)
	{
		// the FOOTER's actions are unique to this window; its band takes no space unless one is live
		const rect footer = agent_footer_rect(ctx);
		if (footer.height <= 0)
		{
			return;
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
			// Apply exists only while a display change is staged, so its presence answers "is my change pending?"
			add_widget(out, "apply", widget_kind::button, lang::get("settings.apply"), apply_button_rect(footer));
		}
	}

	// (see .claude/design/decisions/settings-window.md)
	void settings_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		// every control of the active page, laid out as render lays it (scroll applied); a row whose centre is
		// outside the scroll viewport is reported not visible rather than dropped
		const rect viewport = agent_scroll_viewport(ctx);
		const int page = active_page();
		if (category_of(page) == settings_catalog::category::sound)
		{
			report_sound_rows(out, viewport);
		}
		for (const bound_setting& row : rows_for(page))
		{
			report_row(out, row, viewport);
		}
		report_footer(out, ctx);
	}
#endif

} // namespace hb::client
