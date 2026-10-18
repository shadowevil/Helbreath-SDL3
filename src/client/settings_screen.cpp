#include "settings_screen.h"

#include "asset_archives.h"
#include "asset_ids.h"
#include "content_box.h"
#include "cover_fit.h"
#include "font.h"
#include "font_cache.h"
#include "graphics_settings.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "particle_system.h"
#include "screen_manager.h"
#include "settings_catalog.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"
#ifdef DEF_CLAUDE_TESTING
#include "emoji_store.h"
#include "ui_icons.h"
#endif

#include "shared/game/sprite_sheet.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	settings_screen::settings_screen(screen_context& context)
		: screen(context)
	{
		graphics_settings& g = m_context.graphics;

		// both display lists exist BEFORE the controls: those rows' options and picks resolve from them
		m_resolutions = detect_resolutions(m_context.target, g);
		m_refresh_rates = detect_refresh_rates(m_context.target);

		// every catalog row's control in one call: options from the row, the value through its read()
		m_controls.build(values());
		// a slider reading out its own steps (the chat font's "+0 (10 px)") sizes its read-out column once
		if (slider* chat_font = m_controls.find(settings_catalog::setting_id::chat_font_size).sld)
		{
			chat_font->fit_readout(m_context.font_general);
		}

		// aspect only means something FULLSCREEN (a window is exactly its resolution): disabled windowed
		if (dropdown* aspect = m_controls.find(settings_catalog::setting_id::aspect_ratio).drop)
		{
			aspect->set_enabled(g.mode != window_mode::windowed);
		}

		// the preview's two track bars mirror the action-bar and UI scales (same ranges/steps as their controls)
		m_preview_bar.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
		m_preview_bar.set_value(g.action_bar_scale);
		m_preview_ui.set_range(min_ui_scale, max_ui_scale, ui_scale_step);
		m_preview_ui.set_value(g.ui_scale);

		// the sound controls, generated per channel, so seeded by hand like the in-game Sound tab's
		m_master_volume.set_range(volume_slider_min, volume_slider_max, volume_slider_step);
		m_master_volume.set_value(volume_fraction(m_context.sound.master_volume));
		m_master_enabled.set_value(!m_context.sound.master_muted); // checked = plays
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			m_channel_volume[channel].set_range(volume_slider_min, volume_slider_max, volume_slider_step);
			m_channel_volume[channel].set_value(volume_fraction(m_context.sound.channel_volume[channel]));
			m_channel_enabled[channel].set_value(!m_context.sound.channel_muted[channel]);
		}

		// open on the catalog's FIRST category, so both surfaces open on the same page
		m_selected = settings_catalog::active_categories().front();

		m_glow = make_glow(m_context.target, glow_texture_size);
		m_glow_size = glow_texture_size;
		int out_w = 0;
		int out_h = 0;
		m_context.target.get_output_size(out_w, out_h);
		build_effects(out_w, out_h);
	}

	settings_catalog::settings_bundle settings_screen::values() const
	{
		return settings_catalog::settings_bundle{m_context.graphics, m_context.game, m_context.sound,
		                                         settings_catalog::runtime_options{m_resolutions, m_refresh_rates}};
	}

	bool settings_screen::is_display_row(settings_catalog::setting_id which)
	{
		return std::find(display_ids.begin(), display_ids.end(), which) != display_ids.end();
	}

	int settings_screen::selection_of(settings_catalog::setting_id which) const
	{
		const bound_setting row = m_controls.find(which);
		return row.drop != nullptr ? row.drop->selected() : 0;
	}

	std::vector<settings_screen::setting_row> settings_screen::category_rows(category cat)
	{
		std::vector<setting_row> rows;
		// Sound's volume rows are generated per channel: their labels are runtime lang lookups, so they cannot
		// sit in the catalog. Its specific-sound toggles follow them as ordinary catalog rows.
		if (cat == category::sound)
		{
			// [label] [slider] [on/off box]: the box is an ENABLED tick (checked = plays), not a mute
			rows.push_back({.label = lang::get("settings.sound_master"), .sld = &m_master_volume,
			                .mute = &m_master_enabled, .hint = "settings.hint_sound_master"});
			for (int channel = 0; channel < sound_channel_count; ++channel)
			{
				rows.push_back({.label = lang::get(channel_label_ids[static_cast<std::size_t>(channel)]),
				                .sld = &m_channel_volume[channel], .mute = &m_channel_enabled[channel],
				                .hint = channel_hint_ids[static_cast<std::size_t>(channel)]});
			}
		}

		// the catalog rows, in ITS order under ITS headings, so this screen and the in-game window cannot list
		// different settings
		for (const bound_setting& bound : m_controls.rows_of(cat))
		{
			rows.push_back(setting_row{.def = bound.def,
			                           .label = lang::get(bound.def->label),
			                           .tog = bound.tog,
			                           .drop = bound.drop,
			                           .sld = bound.sld,
			                           .seg = bound.seg,
			                           .has_preview = bound.def->has_preview,
			                           .section = bound.def->section,
			                           .hint = bound.def->hint});
		}
		return rows;
	}

	void settings_screen::sync_preview_row(settings_catalog::setting_id which)
	{
		// the track bars write the LIVE field directly (the caller did): writing through the preset dropdown
		// would snap the very value the preview shows. The row then re-seeds from the field by id.
		const bound_setting row = m_controls.find(which);
		load_control(row, values());
		run_applies(m_context, row.def != nullptr ? row.def->on_change : settings_catalog::apply_flags::none);
	}

	int settings_screen::sound_channel_of(const setting_row& row) const
	{
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			if (row.sld == &m_channel_volume[channel] || row.mute == &m_channel_enabled[channel])
			{
				return channel;
			}
		}
		return no_sound_channel;
	}

	void settings_screen::commit_display()
	{
		// the four display rows, each through its own write, in catalog order; the union of their applies
		// runs ONCE, IMMEDIATELY (this surface holds no staged set and opens no keep-or-revert confirm)
		settings_catalog::settings_bundle live = values();
		settings_catalog::apply_flags applies = settings_catalog::apply_flags::none;
		for (const settings_catalog::setting_id which : display_ids)
		{
			const bound_setting row = m_controls.find(which);
			if (row.def == nullptr)
			{
				continue;
			}
			store_control(row, live);
			applies = applies | row.def->on_change;
		}
		run_applies(m_context, applies);
	}

	void settings_screen::apply_sound_change(const setting_row& row)
	{
		// a row hosts its slider and its tick; applying both is idempotent, so whichever fired, the settings
		// end up matching the widgets
		if (row.sld == &m_master_volume || row.mute == &m_master_enabled)
		{
			m_context.sound.master_volume = volume_percent(m_master_volume.value());
			m_context.sound.master_muted = !m_master_enabled.value();
		}
		else if (const int channel = sound_channel_of(row); channel >= 0)
		{
			if (row.sld != nullptr)
			{
				m_context.sound.channel_volume[channel] = volume_percent(row.sld->value());
			}
			if (row.mute != nullptr)
			{
				m_context.sound.channel_muted[channel] = !row.mute->value();
			}
		}
		else
		{
			return; // no field behind it - nothing to write or apply
		}
		// live-apply into the mixer (playing voices adopt the new mix immediately), then persist
		run_applies(m_context,
		            settings_catalog::apply_flags::reapply_audio | settings_catalog::apply_flags::persist_sound);
	}

	void settings_screen::apply_change(const setting_row& row)
	{
		// a row with no catalog entry is a generated Sound row, which names its own field and applies
		if (row.def == nullptr)
		{
			apply_sound_change(row);
			return;
		}

		// a display row runs the whole four-row commit rather than its own write
		if (is_display_row(row.def->id))
		{
			// the aspect only applies fullscreen, so its availability follows the mode
			if (dropdown* aspect = m_controls.find(settings_catalog::setting_id::aspect_ratio).drop)
			{
				aspect->set_enabled(selection_of(settings_catalog::setting_id::window_mode) !=
				                    settings_catalog::window_mode_option_windowed);
			}
			commit_display();
			return;
		}

		// everything else: the row's OWN write, then the applies IT declares, in run_applies' fixed order
		settings_catalog::settings_bundle live = values();
		store_control(row.bound(), live);
		run_applies(m_context, row.def->on_change);
	}

	std::string settings_screen::info_value(settings_catalog::setting_id which) const
	{
		using settings_catalog::setting_id;
		switch (which)
		{
		case setting_id::info_local_time:
			return local_time_string();
		case setting_id::info_server_time:
			return std::string(lang::get(m_context.session.has_server_time ? "settings.value_in_world"
			                                                               : "settings.value_not_connected"));
		case setting_id::info_ping:
			return std::string(lang::get("settings.value_none")); // the front-end has no world server
		case setting_id::info_renderer:
			return std::string(m_context.target.get_backend_name());
		case setting_id::info_resolution:
			return std::vformat(lang::get("settings.value_resolution"),
			                    std::make_format_args(m_context.graphics.output_width, m_context.graphics.output_height));
		case setting_id::info_window:
			return std::string(lang::get(m_context.graphics.mode == window_mode::windowed
			                                 ? "settings.value_windowed"
			                                 : "settings.value_borderless"));
		default:
			return {};
		}
	}

	int settings_screen::label_width(std::size_t index, const setting_row& row, font& face)
	{
		if (index >= m_row_labels.size())
		{
			return face.measure_text(row.label); // layout_current has not minted this category's rows yet
		}
		row_label& cached = m_row_labels[index];
		if (!cached.stamp.current(face))
		{
			cached.stamp.take(face);
			cached.width = face.measure_text(row.label);
		}
		return cached.width;
	}

	//-----------------------------------------------------------------------------
	// row layout / render / events
	//-----------------------------------------------------------------------------

	void settings_screen::layout_rows(const rect& area, const std::vector<setting_row>& rows)
	{
		const int label_col = area.width * label_col_frac_num / label_col_frac_den;
		const int control_w = std::min(control_max_w, area.width - label_col);
		// the hint resolves here, against the same geometry the mouse is tested against
		m_hover.set_candidate({});
		section_band_walk walk{screen_sections, area.y + row_pad, row_h};
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const setting_row& row = rows[index];
			const section_band_walk::placement at = walk.next(row.section);
			const int y = at.row_y;
			const int row_x = area.x + at.indent;
			// controls RIGHT-align to one margin (a single column for the eye); a scale row's Preview button
			// sits LEFT of its control, and a sound row's slider gives up the width of its on/off tick
			const int checkbox_col = checkbox_size + checkbox_label_gap;
			const int row_control_w = row.mute != nullptr ? control_w - checkbox_col : control_w;
			const int control_x =
				area.x + area.width - (row.mute != nullptr ? checkbox_col : 0) - row_control_w;
			const int control_y = y + (row_h - control_h) / 2;
			if (row.tog != nullptr)
			{
				// the box at the row's right edge, in the controls' column; the whole row stays clickable
				row.tog->set_box_on_right(true);
				row.tog->set_bounds(rect{row_x, y, area.x + area.width - row_x, row_h});
			}
			else if (row.drop != nullptr)
			{
				row.drop->set_bounds(rect{control_x, control_y, row_control_w, control_h});
			}
			else if (row.sld != nullptr)
			{
				row.sld->set_bounds(rect{control_x, control_y, row_control_w, control_h});
			}
			else if (row.seg != nullptr)
			{
				const int label_end =
					row_x + label_width(index, row, m_context.font_general) + hint_marker_width(m_context.font_icon);
				// segments are buttons, so they measure and draw in the kit button label face
				row.seg->set_bounds(place_segmented(*row.seg, m_context.font_general_label, label_end,
				                                    area.x + area.width, control_w, control_y, control_h));
			}
			if (row.mute != nullptr)
			{
				// the tick takes the rightmost slot, so it and the slider never share a hit pixel
				row.mute->set_box_on_right(true);
				row.mute->set_bounds(rect{area.x + area.width - checkbox_col, y, checkbox_col, row_h});
			}
			// the hint belongs to the LABEL (plus its badge), not the row, and only inside the viewport
			if (!row.hint.empty())
			{
				const int label_x = row_x;
				const rect label_area{label_x, y,
				                      label_width(index, row, m_context.font_general) +
				                          hint_marker_width(m_context.font_icon),
				                      row_h};
				if (label_area.contains(m_context.mouse_x, m_context.mouse_y) &&
				    m_scroll.viewport().contains(m_context.mouse_x, m_context.mouse_y))
				{
					m_hover.set_candidate(row.hint);
				}
			}
		}
	}

	int settings_screen::rows_height(const std::vector<setting_row>& rows)
	{
		// the same walk layout_rows performs, so the scroll extent always matches where the rows land
		section_band_walk walk{screen_sections, row_pad, row_h};
		for (const setting_row& row : rows)
		{
			walk.next(row.section);
		}
		return walk.end_y() + row_pad; // trailing air so the last row is not flush with the panel edge
	}

	void settings_screen::render_rows(renderer& target, const rect& area, const std::vector<setting_row>& rows)
	{
		sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
		font& body = m_context.font_general;
		font& box_font = checkbox_font(m_context.fonts);
		// the same walk layout_rows used, from the same origin (toggles expose no bounds to derive it from)
		section_band_walk walk{screen_sections, area.y + row_pad, row_h};
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const setting_row& row = rows[index];
			const section_band_walk::placement at = walk.next(row.section);
			if (at.opens_section)
			{
				// the heading in pale parchment (its rows are gold), underlined, so it reads as the group's title
				draw_section_header(target, body, lang::get(row.section), area.x, at.heading_y, area.width,
				                    screen_sections, section_ink::shadowed);
			}
			const int indent = at.indent;
			const int y = at.row_y;
			const int label_y = y + (row_h - body.get_line_height()) / 2;
			int badge_x = 0; // where the row's info badge goes, once its label has been drawn
			if (row.tog != nullptr)
			{
				row.tog->render(target, box_font, body, row.label, ui_colors::gold_label);
				badge_x = area.x + indent + label_width(index, row, body);
			}
			else if (row.seg != nullptr)
			{
				body.draw_text_shadowed(target, row.label, area.x + indent, label_y, ui_colors::gold_label,
				                        ui_colors::text_shadow);
				badge_x = area.x + indent + label_width(index, row, body);
				row.seg->render(target, m_context.font_general_label);
			}
			else if (row.drop != nullptr || row.sld != nullptr)
			{
				if (row.mute != nullptr)
				{
					row.mute->render(target, box_font, body, {}); // the bare box; the label is drawn below
				}
				const int label_x = area.x + indent;
				body.draw_text_shadowed(target, row.label, label_x, label_y, ui_colors::gold_label,
				                        ui_colors::text_shadow);
				badge_x = label_x + label_width(index, row, body);
				if (row.drop != nullptr)
				{
					row.drop->render_closed(target, kit, body);
				}
				else
				{
					row.sld->render(target, kit, body);
				}
				if (row.has_preview && index < m_row_previews.size())
				{
					m_row_previews[index].render(target, m_context.ui_widgets[ui_widgets::buttons],
					                             m_context.font_general_label, lang::get("settings.preview"));
				}
			}
			else if (row.is_info())
			{
				body.draw_text_shadowed(target, row.label, area.x + indent, label_y, ui_colors::gold_label,
				                        ui_colors::text_shadow);
				badge_x = area.x + indent + label_width(index, row, body);
				const std::string value = info_value(row.def->id);
				// read-outs right-align to the controls' margin, so System reads as one column
				body.draw_text(target, value, area.x + area.width - body.measure_text(value), label_y,
				               ui_colors::panel_body);
			}
			// a label carrying a hint gets a small circled "i", so the hint is discoverable
			if (!row.hint.empty() && badge_x > 0)
			{
				draw_hint_marker(target, m_context.font_icon, badge_x, label_y, ui_colors::panel_hint);
			}
		}
	}

	void settings_screen::render_hint(renderer& target)
	{
		// only once the cursor has RESTED on the label, so hints do not flash on every label passed over
		if (!m_hover.ready())
		{
			return;
		}
		draw_hint_tooltip(target, m_context.font_general, lang::get(m_hover.candidate()), m_context.mouse_x,
		                  m_context.mouse_y, m_context.target.ui_width(), native_height);
	}

	void settings_screen::render_popups(renderer& target, const std::vector<setting_row>& rows)
	{
		sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
		font& body = m_context.font_general;
		for (const setting_row& row : rows)
		{
			if (row.drop != nullptr)
			{
				row.drop->render_popup(target, kit, body);
			}
		}
	}

	bool settings_screen::any_popup_open(const std::vector<setting_row>& rows) const
	{
		for (const setting_row& row : rows)
		{
			if (row.drop != nullptr && row.drop->is_open())
			{
				return true;
			}
		}
		return false;
	}

	bool settings_screen::route_rows(const event& incoming, const std::vector<setting_row>& rows)
	{
		// an open list draws on top (and may open upward), so it takes the event exclusively and nothing it
		// overlaps can steal the click
		for (const setting_row& row : rows)
		{
			if (row.drop != nullptr && row.drop->is_open())
			{
				bool changed = false;
				if (row.drop->handle_event(incoming, changed) && changed)
				{
					apply_change(row);
				}
				return true;
			}
		}
		// a scrolled-out row keeps a live hit rect over the backdrop, so a PRESS must land in the viewport
		// (press_reaches_page's rule); moves, releases and the wheel stay ungated so a drag keeps tracking
		if (incoming.type == event_type::mouse_button_down &&
		    !m_scroll.viewport().contains(incoming.x, incoming.y))
		{
			return false;
		}
		for (const setting_row& row : rows)
		{
			bool changed = false;
			if (row.tog != nullptr && row.tog->handle_event(incoming, changed))
			{
				if (changed)
					apply_change(row);
				return true;
			}
			if (row.mute != nullptr && row.mute->handle_event(incoming, changed))
			{
				if (changed)
					apply_change(row);
				return true;
			}
			if (row.drop != nullptr && row.drop->handle_event(incoming, changed))
			{
				if (changed)
					apply_change(row);
				return true;
			}
			if (row.sld != nullptr && row.sld->handle_event(incoming, changed))
			{
				if (changed)
					apply_change(row);
				return true;
			}
			if (row.seg != nullptr && row.seg->handle_event(incoming, changed))
			{
				if (changed)
					apply_change(row);
				return true;
			}
		}
		return false;
	}

	//-----------------------------------------------------------------------------
	// chrome geometry
	//-----------------------------------------------------------------------------

	rect settings_screen::back_button_rect() const
	{
		const hb::shared::sprite_sheet::sprite_frame f =
			m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		const int ui_w = m_context.target.ui_width();
		return rect{(ui_w - f.logical_width()) / 2, content_bottom + back_button_gap, f.logical_width(),
		            f.logical_height()};
	}

	rect settings_screen::sidebar_item_rect(std::size_t index) const
	{
		return rect{side_margin, content_top + static_cast<int>(index) * (row_h + sidebar_item_gap), sidebar_w,
		            row_h};
	}

	rect settings_screen::panel_rect() const
	{
		const int ui_w = m_context.target.ui_width();
		const int panel_x = side_margin + sidebar_w + panel_gap;
		return rect{panel_x, content_top, ui_w - side_margin - panel_x, content_bottom - content_top};
	}

	rect settings_screen::preview_btn_rect(const setting_row& row) const
	{
		if (!row.has_preview)
		{
			return rect{0, 0, 0, 0};
		}
		const rect ctrl = (row.sld != nullptr) ? row.sld->bounds() : row.drop->bounds();
		if (ctrl.width <= 0)
		{
			return rect{0, 0, 0, 0};
		}
		const hb::shared::sprite_sheet::sprite_frame f =
			m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_s_normal);
		// LEFT of the control, so the control keeps its place in the shared column
		return rect{ctrl.x - preview_btn_gap - f.logical_width(),
		            ctrl.y + (ctrl.height - f.logical_height()) / 2, f.logical_width(), f.logical_height()};
	}

	//-----------------------------------------------------------------------------
	// the full-screen scale preview
	//-----------------------------------------------------------------------------

	rect settings_screen::preview_bar_rect() const
	{
		const int ui_w = m_context.target.ui_width();
		const float s = effective_action_bar_scale(m_context.graphics.action_bar_scale);
		const hb::shared::sprite_sheet::sprite_frame hud =
			m_context.ui_widgets[ui_widgets::hud].get_frame(ui_widgets::hud_background);
		const int hw = hud.logical_width() > 0 ? hud.logical_width() : hud_authored_width;
		const int hh = hud.logical_height() > 0 ? hud.logical_height() : hud_authored_height;
		const int w = static_cast<int>(static_cast<float>(hw) * s);
		const int h = static_cast<int>(static_cast<float>(hh) * s);
		return rect{ui_w / 2 - w / 2, native_height - h, w, h}; // bottom-anchored + centred, like the in-game HUD
	}

	rect settings_screen::preview_done_rect() const
	{
		const hb::shared::sprite_sheet::sprite_frame f =
			m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		const int ui_w = m_context.target.ui_width();
		return rect{ui_w - side_margin - f.logical_width(), title_y + preview_done_y_offset, f.logical_width(),
		            f.logical_height()};
	}

	rect settings_screen::preview_slider_rect(int index) const
	{
		// the two track bars side by side in a strip near the top, centred on the window
		const int ui_w = m_context.target.ui_width();
		const int slot = preview_track_label_w + preview_track_w;
		const int total = 2 * slot + preview_track_gap;
		const int start = (ui_w - total) / 2;
		const int x = start + index * (slot + preview_track_gap) + preview_track_label_w;
		return rect{x, title_y + preview_track_y_offset, preview_track_w, control_h};
	}

	void settings_screen::render_preview(renderer& target)
	{
		sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
		font& body = m_context.font_general;
		const int ui_w = m_context.target.ui_width();
		const int line_h = body.get_line_height();

		body.draw_text_shadowed(target, lang::get("settings.preview_prompt"), side_margin, title_y,
		                        ui_colors::gold_label, ui_colors::text_shadow);
		// Back is the action the preview asks for (bold)
		place_chrome_buttons();
		m_preview_done.render(target, m_context.ui_widgets[ui_widgets::buttons], m_context.general_button_faces(),
		                      lang::get("settings.back"));

		// the sample dialog, drawn at its native size and scaled about its centre exactly like the in-game windows
		{
			const float s = effective_ui_scale(m_context.graphics.ui_scale);
			const rect native{ui_w / 2 - preview_dialog_w / 2, preview_dialog_cy - preview_dialog_h / 2,
			                  preview_dialog_w, preview_dialog_h};
			// inside the scale scope text lands at DIALOG density, so it must use the dialog_font_* set: glyph
			// atlases are NEAREST-sampled, and a screen-density face would be resampled and lose pixel rows
			font& dialog_body = m_context.dialog_font_regular;
			target.push_scale_about(s, ui_w / 2, preview_dialog_cy);
			// the plate stretches to its title (content_box.h), as a real dialog's does
			draw_content_box(target, kit, native,
			                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
			                                   .label_min_width = content_box_title_plate_width(
			                                       kit, m_context.dialog_font_title,
			                                       lang::get("settings.preview_window_title")),
			                                   .bottom_ornament = true});
			draw_content_box_title(target, kit, native, m_context.dialog_font_title,
			                       lang::get("settings.preview_window_title"));
			for (int i = 0; i < preview_sample_rows; ++i)
			{
				const int ry = native.y + preview_sample_top + i * preview_sample_pitch;
				dialog_body.draw_text(target, lang::get("settings.preview_sample_row"),
				                      native.x + preview_sample_label_x, ry, ui_colors::gold_label);
				target.fill_rect(rect{native.x + preview_sample_field_x, ry - preview_sample_field_lift,
				                      preview_sample_field_w, preview_sample_field_h},
				                 preview_sample_field_fill);
			}
			target.pop_scale();
		}

		// the action bar at action_bar_scale: the wooden bar, then the portrait and status insets within it
		const rect b = preview_bar_rect();
		sprite& hud = m_context.ui_widgets[ui_widgets::hud];
		const float bs = b.width / static_cast<float>(hud_authored_width); // HUD-local -> preview-bar scale
		hud.draw_scaled(target, ui_widgets::hud_background, b);
		const auto inset = [&](int local_x, int local_y, std::size_t frame) {
			const hb::shared::sprite_sheet::sprite_frame f = hud.get_frame(frame);
			hud.draw_scaled(target, frame,
			                rect{b.x + static_cast<int>(local_x * bs), b.y + static_cast<int>(local_y * bs),
			                     static_cast<int>(f.logical_width() * bs), static_cast<int>(f.logical_height() * bs)});
		};
		inset(hud_portrait_x, hud_portrait_y, ui_widgets::hud_portrait_frame);
		// the info panel's 8-slice trim, scaled with the bar exactly as the in-game HUD draws it
		draw_eight_slice_scaled(target, hud, ui_widgets::hud_info_trim_frames,
		                        rect{b.x + static_cast<int>((hud_status_x + hud_info_gap_after_bars) * bs),
		                             b.y + static_cast<int>((hud_status_y + hud_info_margin_top) * bs),
		                             ui_widgets::hud_info_panel_width - hud_info_gap_after_bars - hud_info_gap_before_stance,
		                             ui_widgets::hud_info_panel_height - hud_info_margin_top - hud_info_margin_bottom},
		                        bs);

		// label the action bar (the sample window already carries its own title plate)
		body.draw_text_shadowed(target, lang::get("settings.preview_action_bar"), b.x,
		                        b.y - line_h - preview_bar_label_gap, ui_colors::gold_title, ui_colors::text_shadow);

		// the two track bars in a dim strip near the top, legible over the scene
		target.fill_rect(rect{0, title_y + preview_strip_y_offset, ui_w, control_h + preview_strip_padding},
		                 preview_strip_color);
		m_preview_bar.set_bounds(preview_slider_rect(preview_bar_track));
		m_preview_ui.set_bounds(preview_slider_rect(preview_ui_track));
		const auto track = [&](slider& s, std::string_view text) {
			const rect bnd = s.bounds();
			body.draw_text_shadowed(target, text, bnd.x - preview_track_label_w, bnd.y + (control_h - line_h) / 2,
			                        ui_colors::gold_label, ui_colors::text_shadow);
			s.render(target, kit, body);
		};
		// the track bars name the same two settings as the rows they mirror
		track(m_preview_bar, lang::get("settings.row_bar_scale"));
		track(m_preview_ui, lang::get("settings.row_ui_scale"));
	}

	rect settings_screen::panel_inner_rect() const
	{
		const rect p = panel_rect();
		return rect{p.x + panel_inset, p.y + panel_inset, p.width - 2 * panel_inset,
		            p.height - 2 * panel_inset};
	}

	void settings_screen::layout_current()
	{
		const std::vector<setting_row> rows = category_rows(m_selected);
		// a category switch (or a resized one) re-mints the per-row Preview buttons and label widths
		if (m_rows_category != m_selected || m_row_previews.size() != rows.size())
		{
			m_rows_category = m_selected;
			m_row_previews.assign(rows.size(), kit_button{ui_widgets::kit_btn_s_normal});
			m_row_labels.assign(rows.size(), row_label{});
		}
		m_scroll.set_viewport(panel_inner_rect());
		m_scroll.set_content_height(rows_height(rows));
		// content_rect() leaves out the scrollbar column when overflowing; the scroll offset shifts the rows up
		const rect content = m_scroll.content_rect();
		layout_rows(rect{content.x, content.y - m_scroll.scroll_offset(), content.width, content.height}, rows);

		// each scale row's Preview button rides its row (minted above per category; a scroll only re-seats)
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < rows.size(); ++i)
		{
			const rect preview = preview_btn_rect(rows[i]);
			if (preview.width > 0)
			{
				m_row_previews[i].place(buttons, preview.x, preview.y);
			}
			else
			{
				m_row_previews[i].unplace();
			}
		}
		place_chrome_buttons();
	}

	void settings_screen::place_chrome_buttons()
	{
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];
		const rect back = back_button_rect();
		m_back.place(buttons, back.x, back.y);
		const rect done = preview_done_rect();
		m_preview_done.place(buttons, done.x, done.y);
	}

	void settings_screen::open_preview()
	{
		for (kit_button& button : m_row_previews)
		{
			button.clear_hover();
		}
		m_back.clear_hover();
		m_preview_mode = true;
		m_preview_bar.set_value(m_context.graphics.action_bar_scale); // sync the track bars to current
		m_preview_ui.set_value(m_context.graphics.ui_scale);
	}

	//-----------------------------------------------------------------------------
	// events
	//-----------------------------------------------------------------------------

	void settings_screen::handle_preview_event(const event& incoming)
	{
		// the two track bars adjust the scales live, syncing the settings-page slider / dropdown
		m_preview_bar.set_bounds(preview_slider_rect(preview_bar_track));
		m_preview_ui.set_bounds(preview_slider_rect(preview_ui_track));
		bool changed = false;
		if (m_preview_bar.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_context.graphics.action_bar_scale = m_preview_bar.value();
				sync_preview_row(settings_catalog::setting_id::action_bar_scale); // persists (that row's apply)
			}
			return;
		}
		if (m_preview_ui.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_context.graphics.ui_scale = m_preview_ui.value();
				// the ui_scale row's own applies: re-bake the dialog fonts, re-apply the renderer, persist
				sync_preview_row(settings_catalog::setting_id::ui_scale);
			}
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			m_preview_mode = false;
			return;
		}
		place_chrome_buttons();
		bool activated = false;
		m_preview_done.handle_event(incoming, m_context.audio, activated);
		if (activated)
		{
			m_preview_done.clear_hover();
			m_preview_mode = false;
		}
		// everything else is swallowed while previewing
	}

	void settings_screen::handle_event(const event& incoming)
	{
		if (m_preview_mode)
		{
			handle_preview_event(incoming);
			return;
		}

		layout_current();

		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			go_back();
			return;
		}

		// the controls first: an open list must win over the nav / Back behind it
		const std::vector<setting_row> rows = category_rows(m_selected);
		if (route_rows(incoming, rows))
		{
			return;
		}
		if (any_popup_open(rows))
		{
			return; // a list is open: a click-away just closed it; swallow the rest
		}

		// the panel's own scrolling, after the controls so a slider or an open list still wins
		if (m_scroll.handle_event(incoming))
		{
			return;
		}

		// a scale row's inline Preview button scrolls with its row, so its press takes route_rows' viewport gate too
		const bool press_outside_view = incoming.type == event_type::mouse_button_down &&
		                                !m_scroll.viewport().contains(incoming.x, incoming.y);
		bool activated = false;
		for (kit_button& preview : m_row_previews)
		{
			if (press_outside_view)
			{
				preview.cancel_press();
				continue;
			}
			if (preview.handle_event(incoming, m_context.audio, activated) && activated)
			{
				open_preview();
				return;
			}
		}

		if (m_back.handle_event(incoming, m_context.audio, activated))
		{
			if (activated)
			{
				go_back(); // replaces this screen
			}
			return;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			const std::span<const category> cats = settings_catalog::active_categories();
			for (std::size_t i = 0; i < cats.size(); ++i)
			{
				if (sidebar_item_rect(i).contains(incoming.x, incoming.y))
				{
					m_selected = cats[i];
					// a new category starts at its top, never already scrolled past its own content
					m_scroll.set_content_height(0);
					layout_current();
					return;
				}
			}
		}
	}

	void settings_screen::go_back()
	{
		m_context.manager.set_screen<main_menu_screen>();
	}

	//-----------------------------------------------------------------------------
	// update + effects
	//-----------------------------------------------------------------------------

	void settings_screen::update(double step_seconds)
	{
		m_elapsed += step_seconds;
		m_scroll.update(step_seconds); // eases the wheel/page scroll toward its target
		// times the hint's dwell; layout (run from render and events) already resolved which label it is
		m_hover.update(step_seconds);
		if (m_dust)
		{
			m_dust->update(step_seconds);
		}
	}

	void settings_screen::build_effects(int out_w, int out_h)
	{
		if (out_w <= 0 || out_h <= 0)
		{
			return;
		}
		const float scale = static_cast<float>(out_h) / static_cast<float>(native_height);
		const float area_ratio =
			static_cast<float>(out_w) * static_cast<float>(out_h)
			/ (static_cast<float>(native_width) * static_cast<float>(native_height));
		particle_config dust;
		dust.bounds = rect{0, 0, out_w, out_h};
		dust.count = static_cast<int>(dust_count_at_view * area_ratio + round_to_nearest);
		dust.drift_x = dust_drift_x * scale;
		dust.swirl_amplitude = dust_swirl_amplitude * scale;
		dust.swirl_frequency = dust_swirl_frequency / scale;
		dust.size_min = dust_size_min * scale;
		dust.size_max = dust_size_max * scale;
		dust.edge_fade = dust_edge_fade * scale;
		dust.trail_spacing = dust_trail_spacing * scale;
		m_dust = std::make_unique<particle_system>(m_context.target, dust);
		m_fx_out_w = out_w;
		m_fx_out_h = out_h;
	}

	//-----------------------------------------------------------------------------
	// render
	//-----------------------------------------------------------------------------

	void settings_screen::render(renderer& target)
	{
		layout_current();
		target.clear(background_color);

		sprite& backdrop = m_context.ui_screens[ui_screens::settings];
		backdrop.draw_screen_cover(target, 0);

		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		if (out_w != m_fx_out_w || out_h != m_fx_out_h)
		{
			build_effects(out_w, out_h);
		}
		const hb::shared::sprite_sheet::sprite_frame bg = backdrop.get_frame(0);
		const cover_fit fit = compute_cover_fit(bg.width, bg.height, out_w, out_h);

		// lantern glows + dust + a dim veil all draw in OUTPUT space (full window), behind the UI
		target.begin_overlay();
		draw_backdrop_flames(target, m_glow.get(), m_glow_size, lanterns, fit, lantern_style, m_elapsed);
		if (m_dust)
		{
			m_dust->render(target);
		}
		target.end_overlay();
		// the dim veil over the whole window so the panel / preview reads clearly over the lit wall
		target.fill_output(scrim_color);

		if (m_preview_mode)
		{
			render_preview(target);
		}
		else
		{
			render_content(target);
		}
	}

	void settings_screen::render_content(renderer& target)
	{
		sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
		font& body = m_context.font_general;
		const int ui_w = m_context.target.ui_width();

		// the title plate, centred at the top, and the Back button at the bottom
		draw_standalone_title_plate(target, kit, m_context.font_title, lang::get("settings.title"), ui_w / 2,
		                            title_y + content_box_label_height(kit), 0);
		m_back.render(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_general_label,
		              lang::get("settings.back"));

		// the category nav in the catalog's order, the selected entry lit with a gold edge
		const std::span<const category> cats = settings_catalog::active_categories();
		for (std::size_t i = 0; i < cats.size(); ++i)
		{
			const rect item = sidebar_item_rect(i);
			const bool on = cats[i] == m_selected;
			target.fill_rect(item, on ? sidebar_selected_fill : sidebar_fill);
			target.fill_rect(rect{item.x, item.y, sidebar_edge_w, item.height},
			                 on ? ui_colors::gold_label : sidebar_edge);
			body.draw_text_shadowed(target, lang::get(settings_catalog::label_of(cats[i])), item.x + sidebar_text_inset,
			                        item.y + (item.height - body.get_line_height()) / 2,
			                        on ? ui_colors::gold_title : ui_colors::panel_body, ui_colors::text_shadow);
		}

		// the wide panel with the selected category's rows
		const rect panel = panel_rect();
		draw_content_box(target, kit, panel,
		                 content_box_style{.thick_frame = true, .header = 0, .show_label = false,
		                                   .bottom_ornament = false});
		const std::vector<setting_row> rows = category_rows(m_selected);
		// the rows draw CLIPPED to the panel and offset by the scroll, so a long category stays in its frame
		const rect content = m_scroll.content_rect();
		m_scroll.begin(target);
		render_rows(target, rect{content.x, content.y - m_scroll.scroll_offset(), content.width, content.height},
		            rows);
		m_scroll.end(target, kit); // pops the clip, then draws the scrollbar when it overflows
		render_popups(target, rows); // dropdown lists last + UNCLIPPED, so a list may escape the viewport
		if (!any_popup_open(rows))
		{
			render_hint(target); // ...and the hint above even those, but never over an open list
		}
#ifdef DEF_CLAUDE_TESTING
		if (m_selected == category::debug)
		{
			render_emoji_probe(target);
		}
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	void settings_screen::render_emoji_probe(renderer& target)
	{
		// the empty column under the last category button - nothing else draws here
		const std::span<const category> cats = settings_catalog::active_categories();
		const rect last = sidebar_item_rect(cats.empty() ? 0 : cats.size() - 1);
		int y = last.y + last.height + emoji_probe_gap;

		const std::span<const int> codepoints = emoji_store::baked_codepoints();
		font& body = m_context.font_general_label;
		body.draw_text_shadowed(target, std::format(emoji_probe_heading, codepoints.size()),
		                        side_margin, y, ui_colors::gold_label, ui_colors::text_shadow);
		y += body.get_line_height() + emoji_probe_gap / 2;

		// a short sample at the shipped size, minted through the LAZY cache path chat emoji use too
		font& emoji = m_context.fonts.at(font_face::emoji, emoji_store::emoji_face_height);
		int x = side_margin;
		for (const int codepoint : codepoints.first(std::min(emoji_probe_sample_count, codepoints.size())))
		{
			emoji.draw_emoji(target, codepoint, x, y);
			x += emoji.measure_emoji(codepoint) + emoji_probe_gap / 2;
		}
		y += emoji.get_line_height() + emoji_probe_gap;

		// the monochrome icons beneath as the control: they share the sparse bake path, so if text and icons
		// are right and only the emoji are wrong, the colour path is at fault
		body.draw_text_shadowed(target, icon_probe_heading, side_margin, y, ui_colors::gold_label,
		                        ui_colors::text_shadow);
		y += body.get_line_height() + emoji_probe_gap / 2;
		font& icons = m_context.font_icon;
		x = side_margin;
		for (const int codepoint : ui_icons::baked_codepoints())
		{
			icons.draw_icon(target, codepoint, x, y, ui_colors::panel_body);
			x += icons.measure_icon(codepoint) + emoji_probe_gap / 2;
		}
	}

	std::string settings_screen::widget_id_from_lang_id(std::string_view lang_id)
	{
		std::string_view leaf = lang_id;
		if (const std::size_t dot = leaf.rfind('.'); dot != std::string_view::npos)
		{
			leaf = leaf.substr(dot + 1);
		}
		for (const std::string_view prefix : widget_id_layout_prefixes)
		{
			if (leaf.starts_with(prefix))
			{
				leaf.remove_prefix(prefix.size());
				break;
			}
		}
		return std::string(leaf);
	}

	bool settings_screen::intersects(const rect& a, const rect& b)
	{
		return a.x <= b.x + b.width && b.x <= a.x + a.width && a.y <= b.y + b.height && b.y <= a.y + a.height;
	}

	std::vector<agent_widget> settings_screen::agent_widgets()
	{
		std::vector<agent_widget> out;

		// the scale PREVIEW swallows everything else while it is up, so it is the whole report
		if (m_preview_mode)
		{
			add_widget(out, "settings.preview_done", widget_kind::button, lang::get("settings.back"),
			           preview_done_rect());
			add_widget_value(out, "settings.preview_bar_scale", widget_kind::slider,
			                 lang::get("settings.row_bar_scale"), preview_slider_rect(preview_bar_track),
			                 std::format("{}", m_preview_bar.value()));
			add_widget_value(out, "settings.preview_ui_scale", widget_kind::slider,
			                 lang::get("settings.row_ui_scale"), preview_slider_rect(preview_ui_track),
			                 std::format("{}", m_preview_ui.value()));
			set_widget_owner(out, 0, "screen:settings");
			return out;
		}

		// lay the rows out first, exactly as handle_event does, so the reported rects ARE the hit rects
		layout_current();

		add_widget(out, "settings.back", widget_kind::button, lang::get("settings.back"), back_button_rect());
		const std::span<const category> cats = settings_catalog::active_categories();
		for (std::size_t i = 0; i < cats.size(); ++i)
		{
			const std::string_view label_id = settings_catalog::label_of(cats[i]);
			add_widget_value(out, "settings.cat_" + widget_id_from_lang_id(label_id), widget_kind::list_item,
			                 lang::get(label_id), sidebar_item_rect(i),
			                 std::string(checkbox_value(cats[i] == m_selected)));
		}

		const rect viewport = m_scroll.viewport();
		for (const setting_row& row : category_rows(m_selected))
		{
			// a System read-out has no control at all - nothing to click, so nothing to report
			if (row.is_info())
			{
				continue;
			}
			// a catalog row names itself by its label id, a generated Sound row by its (per-channel) hint id
			const std::string id =
				"settings." + widget_id_from_lang_id(row.def != nullptr ? row.def->label : row.hint);
			if (row.tog != nullptr && intersects(viewport, row.tog->bounds()))
			{
				add_widget_value(out, id, widget_kind::checkbox, row.label, row.tog->bounds(),
				                 std::string(checkbox_value(row.tog->value())));
			}
			else if (row.drop != nullptr && intersects(viewport, row.drop->bounds()))
			{
				add_widget_value(out, id, widget_kind::dropdown, row.label, row.drop->bounds(),
				                 std::string(row.drop->selected_text()), row.drop->enabled());
			}
			else if (row.sld != nullptr && intersects(viewport, row.sld->bounds()))
			{
				add_widget_value(out, id, widget_kind::slider, row.label, row.sld->bounds(),
				                 std::format("{}", row.sld->value()));
			}
			else if (row.seg != nullptr && intersects(viewport, row.seg->bounds()))
			{
				// each segment a button of its own, "<row>.<index>", valued on/off by whether it is the pick
				for (std::size_t i = 0; i < row.seg->options().size(); ++i)
				{
					add_widget_value(out, std::format("{}.{}", id, i), widget_kind::button, row.seg->options()[i],
					                 row.seg->segment_rect(i),
					                 std::string(checkbox_value(static_cast<int>(i) == row.seg->selected())));
				}
			}
			// the sound rows' on/off tick, and the scale rows' inline Preview button
			if (row.mute != nullptr && intersects(viewport, row.mute->bounds()))
			{
				add_widget_value(out, id + "_enabled", widget_kind::checkbox, row.label, row.mute->bounds(),
				                 std::string(checkbox_value(row.mute->value())));
			}
			if (row.has_preview)
			{
				if (const rect preview = preview_btn_rect(row);
				    preview.width > 0 && intersects(viewport, preview))
				{
					add_widget(out, id + "_preview", widget_kind::button, lang::get("settings.preview"),
					           preview);
				}
			}
		}
		set_widget_owner(out, 0, "screen:settings");
		return out;
	}
#endif

} // namespace hb::client
