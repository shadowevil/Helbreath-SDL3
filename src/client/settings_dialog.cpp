#include "settings_dialog.h"

#include "ui_slots.h"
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
	int settings_dialog::mute_column_width()
	{
		return checkbox_size + checkbox_label_gap;
	}

	settings_dialog::settings_dialog(screen_context& ctx)
		// safe to resolve the title here: the registry mints this lazily on open, long after lang::load
		: closable_dialog(dialog_id::settings, std::string(lang::get("settings.window_title")), dialog_tier::normal)
	{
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
		m_controls.disable_unsupported(ctx.target);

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

		m_panes.set_style(pane_style);
		m_panes.set_scrollable(pane_side::right, true);
		measure(ctx); // the fixed size, once
		center_in(ctx.target.ui_width(), dialog_view_height); // the whole window, not the 4:3 sub-view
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

	//========================================================================
	// the category list
	//========================================================================

	settings_catalog::category settings_dialog::category_of(std::size_t index)
	{
		const auto categories = settings_catalog::in_game_categories();
		return index < categories.size() ? categories[index] : settings_catalog::category::system;
	}

	settings_catalog::category settings_dialog::active_category() const
	{
		return category_of(m_category);
	}

	void settings_dialog::select_index(std::size_t index)
	{
		if (index >= settings_catalog::in_game_categories().size())
		{
			return;
		}
		m_category = index;
		m_categories.set_selected(static_cast<int>(index));
		// a category opens at its top, never part-scrolled by the one before it
		m_panes.scroll(pane_side::right).snap_to_top();
		m_hover.set_candidate({});
	}

	void settings_dialog::build_category_list(int list_w, screen_context& ctx)
	{
		// a label wraps inside the list's FIXED width and its row grows to fit; it never widens the list
		const int wrap_w = std::max(1, list_w - 2 * pane_inset - 2 * list_text_pad_x);
		const rich_text::faces label_faces{ctx.dialog_font_regular};
		m_category_labels.clear();
		m_categories.clear();
		m_categories.set_header_metrics(list_note_metrics);
		for (const settings_catalog::category which : settings_catalog::in_game_categories())
		{
			if (which == settings_catalog::category::debug)
			{
				m_categories.add_header(std::string(lang::get("settings.list_test_build")));
			}
			rich_text::block laid = rich_text::make(lang::get(settings_catalog::label_of(which)), {}, label_faces,
			                                        wrap_w);
			m_categories.add_item(laid.height + 2 * list_row_pad_y);
			m_category_labels.push_back(std::move(laid));
		}
		m_categories.set_selected(static_cast<int>(m_category));
	}

	void settings_dialog::render_category_list(renderer& target, screen_context& ctx)
	{
		m_panes.draw_box(target, pane_side::left);
		m_categories.draw_washes(target);
		m_categories.draw_headers(target, ctx.dialog_font_label, section_ink::plain, list_text_pad_x);
		const rich_text::faces label_faces{ctx.dialog_font_regular};
		for (int item = 0; item < m_categories.item_count(); ++item)
		{
			const std::size_t index = static_cast<std::size_t>(item);
			if (index >= m_category_labels.size())
			{
				break;
			}
			const rect row = m_categories.item_rect(item);
			const color ink =
				m_categories.state_of(item) == row_state::selected ? ui_colors::gold_title : ui_colors::panel_body;
			rich_text::draw(target, m_category_labels[index], label_faces, row.x + list_text_pad_x,
			                row.width - 2 * list_text_pad_x, static_cast<float>(row.y + list_row_pad_y),
			                rich_text::align::left, ink, ui_colors::no_shadow, 1.0);
		}
	}

	//========================================================================
	// the fixed size, measured once
	//========================================================================

	int settings_dialog::measure_control_width(screen_context& ctx)
	{
		// every dropdown and slider shares one column, as wide as the widest option or read-out needs; the dev Debug
		// page's controls take that column as it is, so a test build's window is as wide as a release one
		font& body = ctx.dialog_font_regular;
		int widest = 0;
		for (const settings_catalog::category which : settings_catalog::in_game_categories())
		{
			if (which == settings_catalog::category::debug)
			{
				continue;
			}
			for (const bound_setting& row : m_controls.rows_of(which))
			{
				if (row.drop != nullptr)
				{
					widest = std::max(widest, row.drop->natural_width(body));
				}
				else if (row.sld != nullptr)
				{
					row.sld->fit_readout(body);
					widest = std::max(widest, row.sld->natural_width(slider_min_track_w));
				}
			}
		}
		return std::max(widest, m_master_volume.natural_width(slider_min_track_w));
	}

	int settings_dialog::row_need_width(const bound_setting& row, int indent, screen_context& ctx) const
	{
		font& body = ctx.dialog_font_regular;
		int label = body.measure_text(lang::get(row.def->label));
		if (!row.def->hint.empty())
		{
			label += hint_marker_width(ctx.dialog_font_icon);
		}
		int control = 0;
		if (row.tog != nullptr)
		{
			control = checkbox_size;
		}
		else if (row.sld != nullptr && row.sld->look() == slider_look::sky)
		{
			if (!row.sld->measured())
			{
				row.sld->fit_readout(body);
			}
			control = std::max(m_control_w, row.sld->natural_width(sky_slider_min_track_w));
		}
		else if (row.drop != nullptr || row.sld != nullptr)
		{
			control = m_control_w;
		}
		else if (row.seg != nullptr)
		{
			// segments are buttons, so they measure in the kit button label face
			if (!row.seg->measured())
			{
				row.seg->measure(ctx.dialog_font_label);
			}
			control = std::max(m_control_w, row.seg->natural_width());
		}
		else if (row.btn != nullptr)
		{
			control = row.btn->frame_size().width;
		}
		return indent + label + label_control_gap + control;
	}

	std::string settings_dialog::server_time_value(screen_context& ctx)
	{
		return ctx.session.has_server_time ? server_time_text(ctx)
		                                   : std::string(lang::get("settings.value_not_connected"));
	}

	std::string settings_dialog::ping_value(screen_context& ctx)
	{
		if (!ctx.session.has_server_ping)
		{
			return std::string(lang::get("settings.value_none"));
		}
		return std::vformat(lang::get("settings.value_ping_ms"), std::make_format_args(ctx.session.server_ping_ms));
	}

	int settings_dialog::page_need_width(settings_catalog::category which, screen_context& ctx) const
	{
		font& body = ctx.dialog_font_regular;
		int need = 0;
		section_band_walk walk{dialog_sections, 0, row_h};
		const std::string server_time = server_time_value(ctx);
		const std::string ping = ping_value(ctx);
		for (const bound_setting& row : m_controls.rows_of(which))
		{
			const section_band_walk::placement at = walk.next(row.def->section);
			if (at.opens_section)
			{
				need = std::max(need, body.measure_text(lang::get(row.def->section)));
			}
			if (row.def->control == settings_catalog::kind::info)
			{
				// a read-out: its label, then its live value right-aligned; measured as drawn, as render_system_page
				// right-aligns it (HB-0297)
				const std::string value = info_value(row.def->id, ctx, server_time, ping);
				need = std::max(need, body.measure_text_drawn(ctx.target, lang::get(row.def->label)) + label_control_gap +
				                          body.measure_text_drawn(ctx.target, value));
				continue;
			}
			need = std::max(need, row_need_width(row, at.indent, ctx));
		}
		if (which == settings_catalog::category::hotkeys)
		{
			need = std::max(need, m_hotkeys.need_width(ctx));
		}
		if (which == settings_catalog::category::sound)
		{
			// the generated volume rows: label, slider, then the enabled tick's column
			const int controls =
				hint_marker_width(ctx.dialog_font_icon) + label_control_gap + m_control_w + mute_column_width();
			need = std::max(need, body.measure_text(lang::get("settings.sound_master")) + controls);
			for (const std::string_view label_id : channel_label_ids)
			{
				need = std::max(need, body.measure_text(lang::get(label_id)) + controls);
			}
		}
		return need;
	}

	int settings_dialog::footer_need_width(screen_context& ctx) const
	{
		const int apply = ctx.dialog_font_regular.measure_text(lang::get("settings.apply_prompt")) + apply_prompt_gap +
		                  m_apply.frame_size().width;
		const int session =
			m_switch.frame_size().width + session_btn_gap + m_logout.frame_size().width;
		return std::max({apply, session, m_hotkeys.footer_need_width()});
	}

	int settings_dialog::page_height(settings_catalog::category which, std::size_t row_limit) const
	{
		if (which == settings_catalog::category::hotkeys)
		{
			return m_hotkeys.height();
		}
		// the SAME walk layout_rows and render_rows run; the Sound page's catalog rows start under its volume rows
		const int table_top = which == settings_catalog::category::sound ? sound_volume_rows_height() : 0;
		section_band_walk walk = m_rows.walk(table_top);
		std::size_t walked = 0;
		for (const bound_setting& row : m_controls.rows_of(which))
		{
			if (walked == row_limit)
			{
				break;
			}
			walk.next(row.def->section);
			++walked;
		}
		return m_rows.height(walk);
	}

	int settings_dialog::page_need_height(settings_catalog::category which) const
	{
		const bool has_footer = which == settings_catalog::category::graphics ||
		                        which == settings_catalog::category::system ||
		                        which == settings_catalog::category::hotkeys;
		return page_height(which, window_sizing_rows) + 2 * pane_inset + (has_footer ? m_footer_band_h : 0);
	}

	void settings_dialog::measure(screen_context& ctx)
	{
		m_footer_band_h = std::max({m_apply.frame_size().height + 2 * footer_pad,
		                            m_switch.frame_size().height + 2 * footer_pad,
		                            m_logout.frame_size().height + 2 * footer_pad,
		                            m_hotkeys.footer_need_height()});
		m_control_w = measure_control_width(ctx);
		// every page seats its rows across, so a test build's Debug page may widen the window (its segmented rows
		// would clip otherwise); only the release categories set the height, the Debug page scrolls
		int page_w = footer_need_width(ctx);
		int need_h = 0;
		for (const settings_catalog::category which : settings_catalog::in_game_categories())
		{
			page_w = std::max(page_w, page_need_width(which, ctx));
			// Debug and Hotkeys are long lists: they scroll rather than set the window's height
			if (which == settings_catalog::category::debug || which == settings_catalog::category::hotkeys)
			{
				continue;
			}
			need_h = std::max(need_h, page_need_height(which));
		}
		// the page pane: the rows, their side padding, the scrollbar's column and the pane's own inset
		const int pane_w = page_w + 2 * page_pad_x + scroll_view::scrollbar_width + 2 * pane_inset;
		// the list is a quarter of the inner width, so the page's three quarters (less the gutter) must seat the pane
		const int page_share = two_pane::percent_whole - list_percent;
		int inner_w = ((pane_w + pane_gutter) * two_pane::percent_whole + page_share - 1) / page_share;
		inner_w = std::max(inner_w, title_content_width(ctx));
		two_pane_style style = pane_style;
		style.left_width = inner_w * list_percent / two_pane::percent_whole;
		m_panes.set_style(style);
		m_content_w = inner_w;

		build_category_list(style.left_width, ctx);
		// the tallest the content gets is what the Graphics page's first window_sizing_rows rows need with its Apply bar;
		// a taller page (Interface, Debug, Graphics past those rows) scrolls in its pane; the list never scrolls, so it
		// always fits
		const int list_need = m_categories.content_height() + 2 * list_pad_y + 2 * pane_inset;
		const int page_cap = page_need_height(settings_catalog::category::graphics);
		m_content_h = std::max(std::min(need_h, page_cap), list_need);
		set_content_size(m_content_w, m_content_h, ctx);
	}

	//========================================================================
	// layout
	//========================================================================

	int settings_dialog::page_content_height(int /*page*/) const
	{
		return 0; // the page pane owns the scroll; the window itself never scrolls
	}

	int settings_dialog::footer_height() const
	{
		const settings_catalog::category which = active_category();
		// the Graphics footer only takes space (and shows the Apply button) while a change is pending
		if (which == settings_catalog::category::graphics && resolution_pending())
		{
			return m_footer_band_h;
		}
		// the Hotkeys footer carries Reset to defaults
		if (which == settings_catalog::category::hotkeys)
		{
			return m_footer_band_h;
		}
		// the System footer carries the in-game Switch Character / Logout buttons (only when those actions are wired)
		if (which == settings_catalog::category::system && has_session_actions())
		{
			return m_footer_band_h;
		}
		return 0;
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

	void settings_dialog::place_footer_buttons(const rect& footer)
	{
		const rect apply = m_apply.frame_size();
		m_apply.place(footer.x + footer.width - footer_pad - apply.width,
		              footer.y + (footer.height - apply.height) / 2);
		// Switch Character then Logout, anchored bottom-left; each vertically centred on its own height
		const rect switch_size = m_switch.frame_size();
		const int sx = footer.x + footer_pad;
		m_switch.place(sx, footer.y + (footer.height - switch_size.height) / 2);
		m_logout.place(sx + switch_size.width + session_btn_gap,
		               footer.y + (footer.height - m_logout.frame_size().height) / 2);
	}

	const std::vector<bound_setting>& settings_dialog::active_rows() const
	{
		return m_controls.rows_of(active_category());
	}

	void settings_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		m_panes.set_footer_height(pane_side::right, footer_height());
		m_panes.layout(area);
		const rect list_view = m_panes.content_rect(pane_side::left);
		m_categories.layout(list_view, list_view.y + list_pad_y);

		const settings_catalog::category which = active_category();
		m_panes.set_content_height(pane_side::right, page_height(which));
		scroll_view& page_scroll = m_panes.scroll(pane_side::right);
		const rect& view = page_scroll.viewport();
		// the scrollbar's column is always held back, so a page's controls never shift as it starts to overflow
		m_page_area = rect{view.x + page_pad_x, view.y, view.width - 2 * page_pad_x - scroll_view::scrollbar_width,
		                   view.height};
		m_top_y = view.y - page_scroll.scroll_offset();
		m_rows_top = m_top_y;
		if (which == settings_catalog::category::sound)
		{
			layout_sound(ctx); // per-channel rows, generated rather than declared
			m_rows_top = m_top_y + sound_volume_rows_height();
		}
		if (which == settings_catalog::category::hotkeys)
		{
			m_hotkeys.layout(m_page_area, m_top_y, ctx);
			return;
		}
		layout_rows(active_rows(), ctx); // System's read-outs have no controls, so this no-ops for them
	}

	settings_row_view settings_dialog::view_of(const bound_setting& row, sprite& button_sheet)
	{
		return settings_row_view{.label = lang::get(row.def->label), .section = row.def->section,
		                         .hint = row.def->hint, .tog = row.tog, .drop = row.drop, .sld = row.sld,
		                         .seg = row.seg,
		                         .info = row.def->control == settings_catalog::kind::info, .button = row.btn,
		                         .button_label = row.btn != nullptr ? lang::get(row.def->action_label)
		                                                            : std::string_view{},
		                         .button_sheet = &button_sheet};
	}

	settings_row_fonts settings_dialog::row_fonts(screen_context& ctx) const
	{
		return settings_row_fonts{.label = ctx.dialog_font_regular, .icon = ctx.dialog_font_icon,
		                          .segment = ctx.dialog_font_label,
		                          .box = checkbox_font(ctx.fonts, window_scale(ctx))};
	}

	void settings_dialog::layout_rows(const std::vector<bound_setting>& rows, screen_context& ctx)
	{
		const settings_row_fonts fonts = row_fonts(ctx);
		m_rows.bind_rows(&rows, rows.size());
		section_band_walk walk = m_rows.walk(m_rows_top);
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const section_band_walk::placement at = walk.next(rows[index].def->section);
			m_rows.layout_row(index, view_of(rows[index], ctx.ui_widgets[ui_widgets::buttons]), fonts, m_page_area, at,
			                  m_control_w);
		}
	}

	settings_row_view settings_dialog::sound_view(std::size_t index)
	{
		// row 0 is master (its tick is the GLOBAL gate), then one row per channel; the box is an ENABLED tick
		if (index < master_rows)
		{
			return settings_row_view{.label = lang::get("settings.sound_master"), .hint = master_hint_id,
			                         .sld = &m_master_volume, .mute = &m_master_enabled};
		}
		const std::size_t channel = index - master_rows;
		return settings_row_view{.label = lang::get(channel_label_ids[channel]), .hint = channel_hint_ids[channel],
		                         .sld = &m_channel_volume[channel], .mute = &m_channel_enabled[channel]};
	}

	void settings_dialog::layout_sound(screen_context& ctx)
	{
		// [label] at the left edge, [slider][box] right-aligned: the shared painter, with the tick's column added to
		// the shared control width so the slider keeps exactly m_control_w
		const settings_row_fonts fonts = row_fonts(ctx);
		// the volume rows never change, so any member address unique to them names the set (master's slider)
		m_sound_rows.bind_rows(&m_master_volume, sound_rows);
		section_band_walk walk = m_sound_rows.walk(m_top_y);
		for (std::size_t index = 0; index < sound_rows; ++index)
		{
			m_sound_rows.layout_row(index, sound_view(index), fonts, m_page_area, walk.next({}),
			                        m_control_w + mute_column_width());
		}
	}

	int settings_dialog::sound_volume_rows_height() const
	{
		// plus the air above a heading when the catalog rows (walked fresh from here) open with one
		const std::vector<bound_setting>& catalog = m_controls.rows_of(settings_catalog::category::sound);
		const bool opens_heading = !catalog.empty() && !catalog.front().def->section.empty();
		return static_cast<int>(sound_rows) * row_h + (opens_heading ? dialog_sections.gap_above : 0);
	}

	//========================================================================
	// rendering
	//========================================================================

	void settings_dialog::render_contents(renderer& target, int /*page*/, const rect& /*area*/, screen_context& ctx)
	{
		render_category_list(target, ctx);
		m_panes.draw_box(target, pane_side::right);
		m_panes.begin(target, pane_side::right);
		render_page(target, ctx);
		m_panes.end(target, pane_side::right, ctx.ui_widgets[ui_widgets::scrollbar]);
		render_footer(target, ctx);
	}

	void settings_dialog::render_page(renderer& target, screen_context& ctx)
	{
		mirror_live(ctx, live_game_ids); // so a page never disagrees with the outside changes
		switch (active_category())
		{
		case settings_catalog::category::system:
			render_system_page(target, ctx);
			break;
		case settings_catalog::category::graphics:
			render_graphics_page(target, ctx);
			break;
		case settings_catalog::category::sound:
			render_sound_page(target, ctx);
			break;
		case settings_catalog::category::hotkeys:
			m_hover.set_candidate({});
			m_hotkeys.render(target, ctx);
			break;
#ifdef DEF_CLAUDE_TESTING
		case settings_catalog::category::debug:
			render_debug_page(target, ctx);
			break;
#endif
		default:
			render_rows(target, active_rows(), ctx);
			break;
		}
	}

	void settings_dialog::render_rows(renderer& target, const std::vector<bound_setting>& rows, screen_context& ctx)
	{
		sprite& scrollbar = ctx.ui_widgets[ui_widgets::scrollbar];
		const settings_row_fonts fonts = row_fonts(ctx);
		m_rows.bind_rows(&rows, rows.size());
		// layout_rows' walk from the same origin, so headings land in its bands (toggles expose no bounds)
		section_band_walk walk = m_rows.walk(m_rows_top);
		// the hover hint resolves here: only the render pass knows the cursor in this window's space
		int cursor_x = 0;
		int cursor_y = 0;
		cursor_local_point(ctx, cursor_x, cursor_y);
		const bool cursor_on_page = m_panes.scroll(pane_side::right).viewport().contains(cursor_x, cursor_y);
		m_hover.set_candidate({});
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const settings_row_view view = view_of(rows[index], ctx.ui_widgets[ui_widgets::buttons]);
			const section_band_walk::placement at = walk.next(view.section);
			// m_page_area spans the page's viewport vertically, so a row it does not touch is clipped away whole
			if (m_rows.row_visible(at, m_page_area))
			{
				m_rows.draw_row(target, scrollbar, index, view, fonts, m_page_area, at);
			}
			// only inside the visible page: a row scrolled out of view keeps its y and would otherwise claim the hover
			if (cursor_on_page && m_rows.hint_area(index, view, fonts, m_page_area, at).contains(cursor_x, cursor_y))
			{
				m_hover.set_candidate(view.hint);
			}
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

	void settings_dialog::render_system_page(renderer& target, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		const rect& area = m_page_area;
		const std::string server_time = server_time_value(ctx);
		const std::string ping = ping_value(ctx);
		// the labels come from the catalog like every other page; only the values are computed here
		int y = m_rows_top + row_pad;
		for (const bound_setting& row : active_rows())
		{
			const std::string value = info_value(row.def->id, ctx, server_time, ping);
			const int text_y = y + (row_h - body.get_line_height()) / 2;
			body.draw_text(target, lang::get(row.def->label), area.x, text_y, ui_colors::gold_label);
			// values right-align to the controls' margin, so System reads as one column with the other pages; measured
			// as drawn, since a UI-scale scope can widen the run past measure_text (HB-0297)
			body.draw_text(target, value, area.x + area.width - body.measure_text_drawn(target, value), text_y,
			               ui_colors::panel_body);
			y += row_h;
		}
	}

	void settings_dialog::render_graphics_page(renderer& target, screen_context& ctx)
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
		render_rows(target, active_rows(), ctx);
	}

	void settings_dialog::render_sound_page(renderer& target, screen_context& ctx)
	{
		// the catalog rows first: render_rows starts the hover hint over, and the volume rows may claim it after
		render_rows(target, active_rows(), ctx);
		sprite& scrollbar = ctx.ui_widgets[ui_widgets::scrollbar];
		const settings_row_fonts fonts = row_fonts(ctx);
		int cursor_x = 0;
		int cursor_y = 0;
		cursor_local_point(ctx, cursor_x, cursor_y);
		const bool cursor_on_page = m_panes.scroll(pane_side::right).viewport().contains(cursor_x, cursor_y);
		section_band_walk walk = m_sound_rows.walk(m_top_y);
		for (std::size_t index = 0; index < sound_rows; ++index)
		{
			const settings_row_view view = sound_view(index);
			const section_band_walk::placement at = walk.next({});
			if (m_sound_rows.row_visible(at, m_page_area))
			{
				m_sound_rows.draw_row(target, scrollbar, index, view, fonts, m_page_area, at);
			}
			if (cursor_on_page &&
			    m_sound_rows.hint_area(index, view, fonts, m_page_area, at).contains(cursor_x, cursor_y))
			{
				m_hover.set_candidate(view.hint);
			}
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void settings_dialog::render_debug_page(renderer& target, screen_context& ctx)
	{
		// every dev row has a keyboard shortcut driving the same field, so mirror them all each frame
		const settings_catalog::settings_bundle live = values(ctx);
		const std::vector<bound_setting>& rows = active_rows();
		for (const bound_setting& row : rows)
		{
			load_control(row, live);
		}
		render_rows(target, rows, ctx);
	}
#endif

	void settings_dialog::render_footer(renderer& target, screen_context& ctx)
	{
		if (footer_height() <= 0)
		{
			return;
		}
		const rect footer = m_panes.footer_rect(pane_side::right);
		// a subtle rule over the fixed footer, then its buttons
		draw_footer_rule(target, footer);
		place_footer_buttons(footer);
		if (active_category() == settings_catalog::category::hotkeys)
		{
			m_hotkeys.place_reset(footer);
			m_hotkeys.render_reset(target, ctx);
			return;
		}
		if (active_category() == settings_catalog::category::system)
		{
			render_system_footer(target, ctx);
			return;
		}
		render_apply_footer(target, footer, ctx);
	}

	void settings_dialog::render_system_footer(renderer& target, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_switch.render(target, buttons, ctx.dialog_font_label, lang::get("world.switch_character"));
		m_logout.render(target, buttons, ctx.dialog_font_label, lang::get("world.logout"));
	}

	void settings_dialog::render_apply_footer(renderer& target, const rect& footer, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		const int hint_y = footer.y + (footer.height - body.get_line_height()) / 2;
		body.draw_text(target, lang::get("settings.apply_prompt"), footer.x + footer_pad, hint_y, ui_colors::gold_label);
		m_apply.render(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label, lang::get("settings.apply"));
	}

	void settings_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		// times how long the same hint has been under the cursor, so it shows only once the cursor rests
		m_hover.update(step_seconds);
		m_panes.update(step_seconds);
	}

	void settings_dialog::clear_hover()
	{
		m_categories.clear_hover();
		m_hover.set_candidate({});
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

	void settings_dialog::render_page_overlay(renderer& target, int /*page*/, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		// render_popup is a no-op while closed, and only one list is ever open
		for (const bound_setting& row : active_rows())
		{
			if (row.drop != nullptr)
			{
				row.drop->render_popup(target, body);
			}
		}
	}

	bool settings_dialog::page_has_open_popup(int /*page*/) const
	{
		for (const bound_setting& row : active_rows())
		{
			if (row.drop != nullptr && row.drop->is_open())
			{
				return true;
			}
		}
		return false;
	}

	//========================================================================
	// events
	//========================================================================

	// (see .claude/design/decisions/settings-window.md)
	bool settings_dialog::route_open_dropdown(const event& incoming, screen_context& ctx)
	{
		// every catalog row, not just this page's: a list left open across a page change still owns the events
		for (const settings_catalog::category which : settings_catalog::in_game_categories())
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

	bool settings_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		// a binding being captured owns every key and the next press, before any other control
		if (m_hotkeys.capturing())
		{
			return m_hotkeys.handle_event(incoming, ctx);
		}
		if (route_open_dropdown(incoming, ctx))
		{
			return true;
		}
		if (handle_footer_event(incoming, ctx))
		{
			return true;
		}
		// the page pane's scroll: the wheel over it, its thumb and rail
		if (is_mouse_event(incoming) && m_panes.handle_event(incoming))
		{
			return true;
		}
		if (handle_list_event(incoming, ctx))
		{
			return true;
		}
		return handle_rows_event(incoming, ctx);
	}

	bool settings_dialog::handle_list_event(const event& incoming, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_categories.track_hover(incoming);
			return false; // a move also reaches the page, so its controls drop their own hover
		}
		const int pressed = m_categories.pressed_item(incoming);
		if (pressed < 0)
		{
			return false;
		}
		if (pressed != m_categories.selected())
		{
			ctx.audio.play_ui_click();
			select_index(static_cast<std::size_t>(pressed));
		}
		return true;
	}

	bool settings_dialog::handle_rows_event(const event& incoming, screen_context& ctx)
	{
		// a press reaches only the rows inside the visible page: one scrolled out of view never fires
		if (incoming.type == event_type::mouse_button_down &&
		    !m_panes.scroll(pane_side::right).viewport().contains(incoming.x, incoming.y))
		{
			return false;
		}
		if (active_category() == settings_catalog::category::sound && handle_sound_event(incoming, ctx))
		{
			return true;
		}
		if (active_category() == settings_catalog::category::hotkeys)
		{
			return m_hotkeys.handle_event(incoming, ctx);
		}
		// table-driven: the rows do not overlap, so at most one consumes the event; its own write lands it
		settings_catalog::settings_bundle live = values(ctx);
		for (const bound_setting& row : active_rows())
		{
			bool changed = false;
			if (!handle_bound_event(row, incoming, ctx.audio, changed))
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

	void settings_dialog::apply_sound_live(screen_context& ctx)
	{
		// live-apply: currently-playing voices adopt the new mix immediately, then persist the choice
		run_applies(ctx, settings_catalog::apply_flags::reapply_audio | settings_catalog::apply_flags::persist_sound);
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

	bool settings_dialog::handle_footer_event(const event& incoming, screen_context& ctx)
	{
		if (footer_height() <= 0)
		{
			return false;
		}
		place_footer_buttons(m_panes.footer_rect(pane_side::right));
		if (active_category() == settings_catalog::category::hotkeys)
		{
			m_hotkeys.place_reset(m_panes.footer_rect(pane_side::right));
			return m_hotkeys.handle_reset_event(incoming, ctx);
		}
		if (active_category() == settings_catalog::category::system)
		{
			return handle_system_footer_event(incoming, ctx);
		}
		return handle_apply_event(incoming, ctx);
	}

	bool settings_dialog::handle_system_footer_event(const event& incoming, screen_context& ctx)
	{
		bool activated = false;
		if (m_switch.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && m_on_switch_character)
			{
				m_on_switch_character();
			}
			return true;
		}
		if (m_logout.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && m_on_logout)
			{
				m_on_logout();
			}
			return true;
		}
		return false;
	}

	bool settings_dialog::handle_apply_event(const event& incoming, screen_context& ctx)
	{
		bool activated = false;
		if (!m_apply.handle_event(incoming, ctx.audio, activated))
		{
			return false;
		}
		if (activated)
		{
			commit_resolution(ctx);
			m_apply.clear_hover();
		}
		return true;
	}

	//========================================================================
	// the staged display change
	//========================================================================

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
		for (const bound_setting& row : m_controls.rows_of(settings_catalog::category::graphics))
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
		add_widget_value(out, std::move(id), widget_kind::slider, label, control.bounds(), control.readout_text(),
		                 control.enabled());
		agent_widget& widget = out.back();
		widget.track = control.track_rect();
		widget.thumb = control.thumb_rect();
		clip_widget_to(widget, viewport);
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

	void settings_dialog::report_categories(std::vector<agent_widget>& out) const
	{
		// "cat_<name>", as the front-end page names its list, valued on for the page shown
		const auto categories = settings_catalog::in_game_categories();
		for (std::size_t i = 0; i < categories.size(); ++i)
		{
			const std::string_view label_id = settings_catalog::label_of(categories[i]);
			add_widget_value(out, widget_id_from(label_id, category_label_prefix, category_id_prefix, {}),
			                 widget_kind::list_item, lang::get(label_id), m_categories.item_rect(static_cast<int>(i)),
			                 std::string(checkbox_value(i == m_category)));
		}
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
		else if (row.btn != nullptr)
		{
			add_widget(out, id, widget_kind::button, lang::get(row.def->action_label), row.btn->bounds(),
			           row.btn->enabled());
			clip_widget_to(out.back(), viewport);
		}
		else if (row.sld != nullptr)
		{
			report_slider(out, id, label, *row.sld, viewport);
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

	void settings_dialog::report_footer(std::vector<agent_widget>& out) const
	{
		// the FOOTER's actions are unique to this window; its band takes no space unless one is live
		if (footer_height() <= 0)
		{
			return;
		}
		if (active_category() == settings_catalog::category::system)
		{
			add_widget(out, "switch_character", widget_kind::button, lang::get("world.switch_character"),
			           m_switch.bounds());
			add_widget(out, "logout", widget_kind::button, lang::get("world.logout"), m_logout.bounds());
			return;
		}
		// Apply exists only while a display change is staged, so its presence answers "is my change pending?"
		add_widget(out, "apply", widget_kind::button, lang::get("settings.apply"), m_apply.bounds());
	}

	// (see .claude/design/decisions/settings-window.md)
	void settings_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		// the category list, then every control of the page shown, laid out as render lays it (scroll applied); a
		// row whose centre is outside the page's viewport is reported not visible rather than dropped
		report_categories(out);
		const rect viewport = m_panes.scroll(pane_side::right).viewport();
		if (active_category() == settings_catalog::category::sound)
		{
			report_sound_rows(out, viewport);
		}
		if (active_category() == settings_catalog::category::hotkeys)
		{
			m_hotkeys.report_widgets(out, viewport);
			return;
		}
		for (const bound_setting& row : active_rows())
		{
			report_row(out, row, viewport);
		}
		report_footer(out);
	}
#endif

	void settings_dialog::cancel_page_press()
	{
		m_apply.cancel_press();
		m_switch.cancel_press();
		m_logout.cancel_press();
		m_master_enabled.cancel_press();
		m_master_volume.cancel_press();
		for (toggle& channel : m_channel_enabled)
		{
			channel.cancel_press();
		}
		for (slider& channel : m_channel_volume)
		{
			channel.cancel_press();
		}
		m_controls.cancel_press();
		m_panes.cancel_press();
		m_hotkeys.cancel_press();
	}

} // namespace hb::client
