#include "settings_screen.h"

#include "asset_ids.h"
#include "asset_archives.h"
#include "sound_manager.h"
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
#include "sprite.h"
#include "ui_colors.h"
#include "ui_effects.h"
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
	namespace
	{

		constexpr color background_color{0, 0, 0, 255};
		constexpr int view_height = 480;
		constexpr std::uint8_t scrim_opacity = 150; // a dim veil over the busy backdrop so the panels read clearly

		// chrome bands within the 480-tall UI view (horizontal placement anchors to ui_width())
		constexpr int title_y = 20;
		constexpr int content_top = 74;
		constexpr int content_bottom = 428;
		constexpr int side_margin = 28;
		constexpr int panel_gap = 14;     // gap between the nav list and the panel
		constexpr int sidebar_w = 150;    // the nav column width
#ifdef DEF_CLAUDE_TESTING
		constexpr int emoji_probe_gap = 8; // spacing inside the dev-only emoji/icon probe strip
		// How many of the authored emoji the probe draws. A SAMPLE, not the roster: the set comes from
		// data/emoji.json and runs to dozens, and drawing them all buried the settings panel behind emoji.
		// The heading reports the full count, which is what actually proves the data reached the atlas.
		constexpr std::size_t emoji_probe_sample_count = 8;
#endif

		// rows inside the panel (sized so a 10-row category fits comfortably)
		constexpr int row_h = 26;
		constexpr int control_h = 20;
		constexpr int row_pad = 6;         // padding inside a panel before the first row
		// This page's section bands (the shared walk in settings_controls.h draws them). A heading is a LEVEL
		// ABOVE its rows, so it is set apart three ways rather than just spaced: its own taller band, a rule
		// drawn under it across the content, and its rows indented beneath it. With only spacing (and the same
		// ink as a label) the headings read as just more settings.
		// These are LOOSER than the in-game window's - its rows are shorter, so its headings were given less
		// air - and matching the two would move every row on one page or the other, so each keeps its own.
		constexpr section_metrics screen_sections{.heading_h = 26, .gap_above = 20, .rule_gap = 4, .indent = 14};
		constexpr int panel_inset = 18;    // panel border -> content inset
		constexpr int label_col_frac_num = 9; // label column = 9/20 of the panel inner width
		constexpr int label_col_frac_den = 20;
		constexpr int control_max_w = 188;
		constexpr int preview_btn_gap = 8; // gap between a scale control and its inline "Preview" button

		// the volume sliders run the full 0..100% in 5% steps (mirrors the in-game Sound tab; the
		// volume_fraction / volume_percent mapping lives in sound_settings.h)
		constexpr float volume_slider_min = 0.0f;
		constexpr float volume_slider_max = 1.0f;
		constexpr float volume_slider_step = 0.05f;
		// per-channel label ids (lang.json), indexed by sound_channel
		constexpr std::array<std::string_view, sound_channel_count> channel_label_ids = {
			"settings.sound_ambiance", "settings.sound_effect", "settings.sound_music", "settings.sound_ui"};
		// ...and their hover hints. Sound's rows are generated rather than catalog-declared (their labels are
		// runtime lookups), so unlike every other page these two lists live beside the loop that builds them.
		constexpr std::array<std::string_view, sound_channel_count> channel_hint_ids = {
			"settings.hint_sound_ambiance", "settings.hint_sound_effect", "settings.hint_sound_music",
			"settings.hint_sound_ui"};
		// gap between the inline mute checkbox and the channel label (matches the toggle's own label gap)
		constexpr int checkbox_label_gap = 8;

		// the wall lanterns in the 16:9 settings backdrop (1920x1080), in SOURCE-IMAGE pixels; the glow follows the
		// image through the cover fit. (Estimated from the art; tweak if a glow sits off a flame.)
		constexpr std::array<backdrop_flame, 3> lanterns{{
			{300, 220, 0.0},
			{1090, 430, 1.7},
			{1300, 470, 3.1},
		}};

		constexpr int glow_texture_size = 128;
		constexpr backdrop_flame_style lantern_style{
			.tint = color{255, 240, 180, 255}, .min_intensity = 0.35, .max_intensity = 0.7, .image_radius = 210.0};

	} // namespace

	settings_screen::settings_screen(screen_context& context)
		: screen(context)
	{
		graphics_settings& g = m_context.graphics;

		// Both display lists must exist BEFORE the controls are built: the resolution and refresh-rate rows'
		// option text and their initial picks are all resolved from them through the catalog's binding.
		m_resolutions = detect_resolutions(m_context.target, g);
		m_refresh_rates = detect_refresh_rates(m_context.target);

		// Every catalog row's control, in one call: the bank creates it, fills its options from the row
		// (static list or the display's own), and seeds its value through the row's read(). This replaced the
		// ~55 hand-written seeding lines that used to stand here, and the drift they invited.
		m_controls.build(values());

		// Aspect only means something FULLSCREEN, where the output may not match the view's shape - a
		// window is exactly its resolution, so there is nothing to letterbox. Offered in BOTH fullscreen
		// modes (borderless and exclusive), disabled windowed.
		if (dropdown* aspect = m_controls.find(settings_catalog::setting_id::aspect_ratio).drop)
		{
			aspect->set_enabled(g.mode != window_mode::windowed);
		}

		// the preview's two track bars mirror the action-bar and UI scales (same ranges/steps as their controls)
		m_preview_bar.set_range(min_action_bar_scale, max_action_bar_scale, action_bar_scale_step);
		m_preview_bar.set_value(g.action_bar_scale);
		m_preview_ui.set_range(min_ui_scale, max_ui_scale, ui_scale_step);
		m_preview_ui.set_value(g.ui_scale);

		// --- sound controls (mirror the in-game Sound tab) ---
		// generated per channel rather than catalog-declared, so these are seeded by hand like the tab's
		m_master_volume.set_range(volume_slider_min, volume_slider_max, volume_slider_step);
		m_master_volume.set_value(volume_fraction(m_context.sound.master_volume));
		m_master_enabled.set_value(!m_context.sound.master_muted); // checked = plays
		for (int channel = 0; channel < sound_channel_count; ++channel)
		{
			m_channel_volume[channel].set_range(volume_slider_min, volume_slider_max, volume_slider_step);
			m_channel_volume[channel].set_value(volume_fraction(m_context.sound.channel_volume[channel]));
			m_channel_enabled[channel].set_value(!m_context.sound.channel_muted[channel]);
		}

		// open on the catalog's FIRST category so the highlighted nav entry is the one at the top, and so both
		// surfaces open on the same page (the in-game window opens on its first tab)
		m_selected = settings_catalog::active_categories().front();

		m_glow = make_glow(m_context.target, glow_texture_size);
		m_glow_size = glow_texture_size;
		int out_w = 0, out_h = 0;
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
		// Sound is generated per channel: its labels are runtime lang lookups keyed by sound_channel, so they
		// cannot sit in the catalog's constexpr table (and it is the one page that never drifted, because both
		// surfaces already built it from this same loop).
		if (cat == category::sound)
		{
			// [label] [slider] [on/off box] per row, matching every other page: label left, controls right.
			// The box is an ENABLED tick (checked = the sound plays), not a mute - a checked box meaning
			// "silenced" is the opposite of what a mixer anywhere else does. Master's box is the global gate.
			std::vector<setting_row> rows;
			rows.push_back({.label = lang::get("settings.sound_master"), .sld = &m_master_volume,
			                .mute = &m_master_enabled, .hint = "settings.hint_sound_master"});
			for (int channel = 0; channel < sound_channel_count; ++channel)
			{
				rows.push_back({.label = lang::get(channel_label_ids[static_cast<std::size_t>(channel)]),
				                .sld = &m_channel_volume[channel], .mute = &m_channel_enabled[channel],
				                .hint = channel_hint_ids[static_cast<std::size_t>(channel)]});
			}
			return rows;
		}

		// Every other page comes from the catalog, in ITS order and under ITS headings, paired with the
		// bank's control - so this screen and the in-game window cannot list different settings again, and
		// the switch that used to bind each row by hand here is gone.
		std::vector<setting_row> rows;
		for (const bound_setting& bound : m_controls.rows_of(cat))
		{
			rows.push_back(setting_row{.def = bound.def,
			                           .label = lang::get(bound.def->label),
			                           .tog = bound.tog,
			                           .drop = bound.drop,
			                           .sld = bound.sld,
			                           .has_preview = bound.def->has_preview,
			                           .section = bound.def->section,
			                           .hint = bound.def->hint});
		}
		return rows;
	}

	void settings_screen::sync_preview_row(settings_catalog::setting_id which)
	{
		// The preview's track bars drive the LIVE field DIRECTLY (the caller has already written it) instead of
		// going through the row's write: they are continuous, while the UI-scale row is a preset dropdown, so
		// writing through that row would snap the very value the preview is showing.
		//
		// The settings row is then re-seeded FROM the field through the row's own read - which is exactly what
		// the two hand-written syncs here did, one of them by re-deriving the nearest preset index itself - and
		// finally the row's declared applies run. The link is by ID, so nothing here holds a pointer to a
		// control it does not own.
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
		return -1;
	}

	void settings_screen::commit_display()
	{
		// The four display rows are written TOGETHER, in catalog order, exactly as the hand-written commit
		// this replaces did: a display mode is a (size, mode, aspect, rate) pick, so landing one without the
		// others would ask the display for a combination the player never chose. Each row's write is its own
		// - nothing here knows which field it lands in - and the union of their declared applies runs ONCE
		// (the window, then the renderer, then the save; run_applies fixes that order).
		//
		// And IMMEDIATELY: this surface holds no staged set and opens no keep-or-revert confirm. That is this
		// surface's policy, not a property of these settings - see the class comment.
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

	void settings_screen::apply_change(const setting_row& row)
	{
		// The Sound rows are generated per channel rather than catalog-declared, so they still name their own
		// field and their own applies; a row with no catalog entry is one of them.
		if (row.def == nullptr)
		{
			if (row.sld == &m_master_volume || row.mute == &m_master_enabled)
			{
				// the master row hosts both its slider and the global-mute checkbox; applying both is
				// idempotent, so whichever fired the settings end up matching the widgets
				m_context.sound.master_volume = volume_percent(m_master_volume.value());
				m_context.sound.master_muted = !m_master_enabled.value();
			}
			else if (const int channel = sound_channel_of(row); channel >= 0)
			{
				// a channel row hosts both its slider and its inline mute; applying both is idempotent, so
				// whichever control fired, the settings end up matching the widgets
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
			return;
		}

		// The four display rows commit together, so a change to any one of them runs the whole commit
		// rather than its own write.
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

		// Everything else: the row's OWN write lands the value and the applies IT declares run, in
		// run_applies' fixed order. The ~130-line chain that used to stand here knew every field by name.
		settings_catalog::settings_bundle live = values();
		store_control(row.bound(), live);
		run_applies(m_context, row.def->on_change);
	}

	//-----------------------------------------------------------------------------
	// row layout / render / events
	//-----------------------------------------------------------------------------

	void settings_screen::layout_rows(const rect& area, const std::vector<setting_row>& rows)
	{
		const int label_col = area.width * label_col_frac_num / label_col_frac_den;
		const int control_w = std::min(control_max_w, area.width - label_col);
		// resolved here (layout runs before both render and events) so the hint reflects the same geometry the
		// mouse was tested against; update() times the rest and render_hint draws it last
		m_hover.set_candidate({});
		section_band_walk walk{screen_sections, area.y + row_pad, row_h};
		for (const setting_row& row : rows)
		{
			const section_band_walk::placement at = walk.next(row.section);
			const int y = at.row_y;
			const int row_x = area.x + at.indent;
			// Controls RIGHT-align to the panel edge while labels stay left, so every control shares one
			// right margin and the eye runs down a single column instead of a ragged one. A scale row's
			// inline "Preview" button sits to the LEFT of its control, so the control stays in that column
			// rather than being pushed out of it by the button.
			// a sound row ends in an on/off tick, so its slider gives up that much width
			const int checkbox_col = m_context.ui_widgets[ui_widgets::content_box]
			                             .get_frame(ui_widgets::checkbox_box)
			                             .logical_width() +
			                         checkbox_label_gap;
			const int row_control_w = row.mute != nullptr ? control_w - checkbox_col : control_w;
			const int control_x =
				area.x + area.width - (row.mute != nullptr ? checkbox_col : 0) - row_control_w;
			const int control_y = y + (row_h - control_h) / 2;
			if (row.tog != nullptr)
			{
				// checkbox at the row's right edge, label left - the same column every other control's
				// right edge sits in. The whole row stays clickable.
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
			if (row.mute != nullptr)
			{
				// the on/off tick takes the rightmost slot and the slider was shrunk to clear it, so the two
				// never share a pixel and each keeps its own hit area
				row.mute->set_box_on_right(true);
				row.mute->set_bounds(rect{area.x + area.width - checkbox_col, y, checkbox_col, row_h});
			}
			// the hint belongs to the LABEL (plus its info badge), not the whole row: resting on a control
			// should not cover it with a tooltip while it is being adjusted. Clamped to the viewport so a row
			// scrolled out of sight cannot claim a hover through the panel edge.
			if (!row.hint.empty())
			{
				const int label_x = row_x;
				const rect label_area{label_x, y,
				                      m_context.font_regular.measure_text(row.label) +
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
		// the same walk layout_rows performs, so the scroll extent can never disagree with where the rows
		// actually land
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
		font& body = m_context.font_regular;
		// walk the same accumulation layout_rows used, from the same origin, so the headings land in the
		// bands it reserved (deriving it here keeps it working for toggles, which expose no bounds)
		section_band_walk walk{screen_sections, area.y + row_pad, row_h};
		for (const setting_row& row : rows)
		{
			const section_band_walk::placement at = walk.next(row.section);
			if (at.opens_section)
			{
				// the heading is drawn in the pale parchment ink (its rows are gold) and underlined across
				// the content, so it reads as the group's title rather than as another setting
				body.draw_text_shadowed(target, lang::get(row.section), area.x, at.heading_y,
				                        section_heading_color, ui_colors::text_shadow);
				const int rule_y = at.heading_y + body.get_line_height() + screen_sections.rule_gap;
				target.fill_rect(rect{area.x, rule_y, area.width, section_rule_thickness}, section_rule_color);
			}
			const int indent = at.indent;
			const int y = at.row_y;
			const int label_y = y + (row_h - body.get_line_height()) / 2;
			int badge_x = 0; // where the row's info badge goes, once its label has been drawn
			if (row.tog != nullptr)
			{
				row.tog->render(target, kit, body, row.label, ui_colors::gold_label);
				badge_x = area.x + indent + body.measure_text(row.label);
			}
			else if (row.drop != nullptr || row.sld != nullptr)
			{
				if (row.mute != nullptr)
				{
					row.mute->render(target, kit, body, {}); // the bare inline box; the label follows it
				}
				const int label_x = area.x + indent;
				body.draw_text_shadowed(target, row.label, label_x, label_y, ui_colors::gold_label,
				                        ui_colors::text_shadow);
				badge_x = label_x + body.measure_text(row.label);
				if (row.drop != nullptr)
				{
					row.drop->render_closed(target, kit, body);
				}
				else
				{
					row.sld->render(target, kit, body);
				}
				if (row.has_preview)
				{
					const rect b = preview_btn_rect(row);
					const bool hover = b.contains(m_context.mouse_x, m_context.mouse_y);
					draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_label, b,
					                lang::get("settings.preview"), ui_widgets::kit_btn_s_normal, hover, false);
				}
			}
			else if (row.is_info())
			{
				body.draw_text_shadowed(target, row.label, area.x + indent, label_y, ui_colors::gold_label,
				                        ui_colors::text_shadow);
				badge_x = area.x + indent + body.measure_text(row.label);
				std::string value;
				switch (row.def->id)
				{
				case settings_catalog::setting_id::info_local_time: value = local_time_string(); break;
				case settings_catalog::setting_id::info_server_time:
					value = lang::get(m_context.session.has_server_time ? "settings.value_in_world"
					                                                   : "settings.value_not_connected");
					break;
				// only meaningful in-world; the front-end is not connected to a world server
				case settings_catalog::setting_id::info_ping: value = lang::get("settings.value_none"); break;
				case settings_catalog::setting_id::info_renderer:
					value = std::string(m_context.target.get_backend_name());
					break;
				case settings_catalog::setting_id::info_resolution:
					value = std::to_string(m_context.graphics.output_width) + " x " +
					        std::to_string(m_context.graphics.output_height);
					break;
				case settings_catalog::setting_id::info_window:
					value = lang::get(m_context.graphics.mode == window_mode::windowed
					                      ? "settings.value_windowed"
					                      : "settings.value_borderless");
					break;
				default: break;
				}
				// read-out values right-align to the same margin the controls do, so System reads as one
				// column with the rest of the pages
				body.draw_text(target, value, area.x + area.width - body.measure_text(value), label_y,
				               ui_colors::panel_body);
			}
			// a label carrying a hint gets a small circled "i" after it, so it is discoverable rather than
			// something the player has to hover blindly to find
			if (!row.hint.empty() && badge_x > 0)
			{
				draw_hint_marker(target, m_context.font_icon, badge_x, label_y, ui_colors::panel_hint);
			}
		}
	}

	void settings_screen::render_hint(renderer& target)
	{
		// only once the cursor has RESTED on the label - a hint that appeared instantly would flash on every
		// label the mouse happened to pass over
		if (!m_hover.ready())
		{
			return;
		}
		draw_hint_tooltip(target, m_context.font_regular, lang::get(m_hover.candidate()), m_context.mouse_x,
		                  m_context.mouse_y, m_context.target.ui_width(), view_height);
	}

	void settings_screen::render_popups(renderer& target, const std::vector<setting_row>& rows)
	{
		sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
		font& body = m_context.font_regular;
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
		// an open dropdown's list is drawn on top (and may open upward over the rows above it): give it the event
		// exclusively so a control it overlaps can never steal the click (the same rule as the in-game window)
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
		// The rows live in the SCROLLED content and are drawn clipped to the panel viewport (scroll_view::begin
		// pushes exactly that rect), so a row scrolled out of view is hidden only VISUALLY - its control keeps a
		// live hit rect at its scrolled position, out over the backdrop beside the panel. Measured: with Graphics
		// scrolled down 124px, a press on bare backdrop level with the title plate opened the Resolution list.
		// Gate every control-committing PRESS on that same clip rect - the rule dialog::handle_event applies to a
		// window's page (press_reaches_page).
		//
		// PRESSES ONLY. mouse_move / mouse_button_up / mouse_wheel stay ungated, because a slider or scrollbar
		// grabbed INSIDE the viewport holds its own drag state and must keep tracking (and get its release) when
		// the cursor is dragged past the panel edge - a blanket "reject anything outside the viewport" would drop
		// a drag the moment it left. Only a press commits an action (ui_controls.cpp), so gating it is enough.
		// The open-list loop above stays ungated deliberately: a dropdown's popup draws OUTSIDE the viewport.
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
				if (changed) apply_change(row);
				return true;
			}
			if (row.mute != nullptr && row.mute->handle_event(incoming, changed))
			{
				if (changed) apply_change(row);
				return true;
			}
			if (row.drop != nullptr && row.drop->handle_event(incoming, changed))
			{
				if (changed) apply_change(row);
				return true;
			}
			if (row.sld != nullptr && row.sld->handle_event(incoming, changed))
			{
				if (changed) apply_change(row);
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
		return rect{(ui_w - f.logical_width()) / 2, content_bottom + 16, f.logical_width(), f.logical_height()};
	}

	rect settings_screen::sidebar_item_rect(std::size_t index) const
	{
		return rect{side_margin, content_top + static_cast<int>(index) * (row_h + 2), sidebar_w, row_h};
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
		// LEFT of the control: the control column is shared with every other row, so the button takes the
		// space before it rather than displacing it out of that column
		return rect{ctrl.x - preview_btn_gap - f.logical_width(),
		            ctrl.y + (ctrl.height - f.logical_height()) / 2, f.logical_width(), f.logical_height()};
	}

	//-----------------------------------------------------------------------------
	// the full-screen scale preview
	//-----------------------------------------------------------------------------

	namespace
	{
		constexpr int preview_dialog_w = 340; // a representative dialog native size (the in-game windows' footprint)
		constexpr int preview_dialog_h = 260;
		constexpr int preview_dialog_cy = 242; // the dialog's centre y, between the track-bar strip and the action bar
	} // namespace

	rect settings_screen::preview_bar_rect() const
	{
		const int ui_w = m_context.target.ui_width();
		const float s = effective_action_bar_scale(m_context.graphics.action_bar_scale);
		const hb::shared::sprite_sheet::sprite_frame hud =
			m_context.ui_widgets[ui_widgets::hud].get_frame(ui_widgets::hud_background);
		const int hw = hud.logical_width() > 0 ? hud.logical_width() : 640;
		const int hh = hud.logical_height() > 0 ? hud.logical_height() : 82;
		const int w = static_cast<int>(static_cast<float>(hw) * s);
		const int h = static_cast<int>(static_cast<float>(hh) * s);
		return rect{ui_w / 2 - w / 2, view_height - h, w, h}; // bottom-anchored + centred, like the in-game HUD
	}

	rect settings_screen::preview_dialog_rect() const
	{
		const int ui_w = m_context.target.ui_width();
		const float s = effective_ui_scale(m_context.graphics.ui_scale);
		const int w = static_cast<int>(static_cast<float>(preview_dialog_w) * s);
		const int h = static_cast<int>(static_cast<float>(preview_dialog_h) * s);
		return rect{ui_w / 2 - w / 2, preview_dialog_cy - h / 2, w, h};
	}

	rect settings_screen::preview_done_rect() const
	{
		const hb::shared::sprite_sheet::sprite_frame f =
			m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		const int ui_w = m_context.target.ui_width();
		return rect{ui_w - side_margin - f.logical_width(), title_y + 2, f.logical_width(), f.logical_height()};
	}

	rect settings_screen::preview_slider_rect(int index) const
	{
		// the two track bars sit side by side in a strip near the top, centred on the window
		const int ui_w = m_context.target.ui_width();
		constexpr int label_w = 122;
		constexpr int slider_w = 210;
		constexpr int slot_gap = 40;
		const int slot = label_w + slider_w;
		const int total = 2 * slot + slot_gap;
		const int start = (ui_w - total) / 2;
		const int x = start + index * (slot + slot_gap) + label_w;
		return rect{x, title_y + 28, slider_w, control_h};
	}

	void settings_screen::render_preview(renderer& target)
	{
		sprite& kit = m_context.ui_widgets[ui_widgets::content_box];
		font& body = m_context.font_regular;
		const int ui_w = m_context.target.ui_width();
		const int line_h = body.get_line_height();

		body.draw_text_shadowed(target, lang::get("settings.preview_prompt"), side_margin, title_y,
		                        ui_colors::gold_label, ui_colors::text_shadow);
		draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_label, preview_done_rect(),
		                lang::get("settings.back"), ui_widgets::kit_btn_l_normal, m_done_hover != 0, false);

		// the sample dialog at ui_scale, drawn at its native size and scaled about its centre - exactly the way
		// the in-game dialog windows scale, so this is their true size
		{
			const float s = effective_ui_scale(m_context.graphics.ui_scale);
			const rect native{ui_w / 2 - preview_dialog_w / 2, preview_dialog_cy - preview_dialog_h / 2,
			                  preview_dialog_w, preview_dialog_h};
			// glyph atlases are NEAREST-sampled, so text is only crisp when its bake density equals the density it
			// is drawn at. Everything between push_scale_about and pop_scale below lands at the DIALOG density, so
			// it must use the dialog_font_* set; the screen-density `body` above would be resampled by 1/s and lose
			// whole pixel rows - which is why the title uses the DIALOG-density title binding here too.
			font& dialog_body = m_context.dialog_font_regular;
			target.push_scale_about(s, ui_w / 2, preview_dialog_cy);
			// the plate stretches to the title it is about to carry (content_box.h), exactly as a real dialog's
			// does, so the preview keeps showing what a window actually looks like
			draw_content_box(target, kit, native,
			                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
			                                   .label_min_width = content_box_title_plate_width(
			                                       kit, m_context.dialog_font_title,
			                                       lang::get("settings.preview_window_title")),
			                                   .bottom_ornament = true});
			draw_content_box_title(target, kit, native, m_context.dialog_font_title,
			                       lang::get("settings.preview_window_title"));
			for (int i = 0; i < 3; ++i)
			{
				const int ry = native.y + 64 + i * 34;
				dialog_body.draw_text(target, lang::get("settings.preview_sample_row"), native.x + 28, ry,
				                      ui_colors::gold_label);
				target.fill_rect(rect{native.x + 200, ry - 3, 130, 20}, color{30, 28, 34, 235});
			}
			target.pop_scale();
		}

		// the action bar at action_bar_scale - the wooden bar plus the portrait + status inset, at the in-game
		// bottom-centre footprint (hud_background is drawn first, then the inset pieces positioned within it)
		const rect b = preview_bar_rect();
		sprite& hud = m_context.ui_widgets[ui_widgets::hud];
		const float bs = b.width / 640.0f; // HUD-local -> preview-bar scale (the HUD is authored 640 wide)
		hud.draw_scaled(target, ui_widgets::hud_background, b);
		const auto inset = [&](int local_x, int local_y, std::size_t frame) {
			const hb::shared::sprite_sheet::sprite_frame f = hud.get_frame(frame);
			hud.draw_scaled(target, frame,
			                rect{b.x + static_cast<int>(local_x * bs), b.y + static_cast<int>(local_y * bs),
			                     static_cast<int>(f.logical_width() * bs), static_cast<int>(f.logical_height() * bs)});
		};
		inset(29, 12, ui_widgets::hud_portrait_frame);
		inset(257, 21, ui_widgets::hud_status_area);

		// label the action bar (the sample window already carries its own title plate)
		body.draw_text_shadowed(target, lang::get("settings.preview_action_bar"), b.x, b.y - line_h - 2,
		                        ui_colors::gold_title, ui_colors::text_shadow);

		// the two track bars in a dim strip near the top (kept on top so they stay legible over the scene)
		target.fill_rect(rect{0, title_y + 22, ui_w, control_h + 12}, color{14, 16, 22, 210});
		m_preview_bar.set_bounds(preview_slider_rect(0));
		m_preview_ui.set_bounds(preview_slider_rect(1));
		const auto track = [&](slider& s, std::string_view text) {
			const rect bnd = s.bounds();
			body.draw_text_shadowed(target, text, bnd.x - 122, bnd.y + (control_h - line_h) / 2,
			                        ui_colors::gold_label, ui_colors::text_shadow);
			s.render(target, kit, body);
		};
		// the two track bars name the same two settings as the rows they mirror, so they use those labels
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
		m_scroll.set_viewport(panel_inner_rect());
		m_scroll.set_content_height(rows_height(rows));
		// content_rect() is the viewport minus the scrollbar column (when overflowing), so the rows reflow
		// rather than sitting under the bar; the scroll offset shifts them up
		const rect content = m_scroll.content_rect();
		layout_rows(rect{content.x, content.y - m_scroll.scroll_offset(), content.width, content.height}, rows);
	}

	//-----------------------------------------------------------------------------
	// events
	//-----------------------------------------------------------------------------

	void settings_screen::handle_event(const event& incoming)
	{
		if (m_preview_mode)
		{
			// the two track bars adjust the scales live, syncing the settings-page slider / dropdown
			m_preview_bar.set_bounds(preview_slider_rect(0));
			m_preview_ui.set_bounds(preview_slider_rect(1));
			bool changed = false;
			if (m_preview_bar.handle_event(incoming, changed))
			{
				if (changed)
				{
					m_context.graphics.action_bar_scale = m_preview_bar.value();
					sync_preview_row(settings_catalog::setting_id::bar_scale); // persists (that row's apply)
				}
				return;
			}
			if (m_preview_ui.handle_event(incoming, changed))
			{
				if (changed)
				{
					m_context.graphics.ui_scale = m_preview_ui.value();
					// re-bakes the dialog fonts (so the sample window stays crisp), re-applies the renderer,
					// then persists - the ui_scale row's own declared applies, in run_applies' order
					sync_preview_row(settings_catalog::setting_id::ui_scale);
				}
				return;
			}
			if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
			{
				m_preview_mode = false;
				return;
			}
			if (incoming.type == event_type::mouse_move)
			{
				m_done_hover = preview_done_rect().contains(incoming.x, incoming.y) ? 1 : 0;
				return;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
			    preview_done_rect().contains(incoming.x, incoming.y))
			{
				m_context.audio.play_ui_click();
				m_preview_mode = false;
				return;
			}
			return; // swallow everything else while previewing
		}

		layout_current();

		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			go_back();
			return;
		}

		// route the selected category's controls first (an open list must win over the nav / Back behind it)
		const std::vector<setting_row> rows = category_rows(m_selected);
		if (route_rows(incoming, rows))
		{
			return;
		}
		if (any_popup_open(rows))
		{
			return; // a list is open: a click-away just closed it; swallow the rest
		}

		// the panel's own scrolling (wheel over it, scrollbar drag) - after the controls, so a slider or an
		// open list still wins the event
		if (m_scroll.handle_event(incoming))
		{
			return;
		}

		// an inline "Preview" button (the scale rows) opens the full-screen scale preview. Its rect is derived
		// from the row's control, so it scrolls with the row and needs the same viewport gate route_rows applies
		// - otherwise a press on the backdrop where a scrolled-out Preview button now sits opens the preview.
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_scroll.viewport().contains(incoming.x, incoming.y))
		{
			for (const setting_row& row : rows)
			{
				if (row.has_preview && preview_btn_rect(row).contains(incoming.x, incoming.y))
				{
					m_context.audio.play_ui_click();
					m_preview_mode = true;
					m_preview_bar.set_value(m_context.graphics.action_bar_scale); // sync the track bars to current
					m_preview_ui.set_value(m_context.graphics.ui_scale);
					return;
				}
			}
		}

		if (incoming.type == event_type::mouse_move)
		{
			m_back_hover = back_button_rect().contains(incoming.x, incoming.y) ? 1 : 0;
			return;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (back_button_rect().contains(incoming.x, incoming.y))
			{
				m_context.audio.play_ui_click();
				go_back();
				return;
			}
			const std::span<const category> cats = settings_catalog::active_categories();
			for (std::size_t i = 0; i < cats.size(); ++i)
			{
				if (sidebar_item_rect(i).contains(incoming.x, incoming.y))
				{
					m_selected = cats[i];
					// a new category starts at its top; carrying the old scroll over can open a short page
					// already scrolled past its own content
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
		// Dwell timing for the hover hint. layout_rows resolves WHICH label is under the cursor, and it runs
		// from both render and event handling, so the candidate is already current here; this only times how
		// long it has been the same one. Moving to another label restarts the clock.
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
		const float scale = static_cast<float>(out_h) / static_cast<float>(view_height);
		const float area_ratio =
			static_cast<float>(out_w) * static_cast<float>(out_h) / (640.0f * static_cast<float>(view_height));
		particle_config dust;
		dust.bounds = rect{0, 0, out_w, out_h};
		dust.count = static_cast<int>(40.0f * area_ratio + 0.5f);
		dust.drift_x = -34.0f * scale;
		dust.swirl_amplitude = 12.0f * scale;
		dust.swirl_frequency = 0.014f / scale;
		dust.size_min = 1.1f * scale;
		dust.size_max = 2.8f * scale;
		dust.edge_fade = 70.0f * scale;
		dust.trail_spacing = 2.5f * scale;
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

		int out_w = 0, out_h = 0;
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
		target.fill_output(color{6, 8, 12, scrim_opacity});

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
		font& body = m_context.font_regular;
		const int ui_w = m_context.target.ui_width();

		// the title plate, centred at the top, and the Back button at the bottom
		draw_standalone_title_plate(target, kit, m_context.font_title, lang::get("settings.title"), ui_w / 2,
		                            title_y + content_box_label_height(kit), 0);
		draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.font_label, back_button_rect(),
		                lang::get("settings.back"), ui_widgets::kit_btn_l_normal, m_back_hover != 0, false);

		// the left category nav: the selected entry lit with a gold edge. Order and membership come from the
		// catalog (System first, Debug last and dev-only), so the nav matches the in-game window's tab strip.
		const std::span<const category> cats = settings_catalog::active_categories();
		for (std::size_t i = 0; i < cats.size(); ++i)
		{
			const rect item = sidebar_item_rect(i);
			const bool on = cats[i] == m_selected;
			target.fill_rect(item, on ? color{60, 52, 40, 220} : color{24, 22, 28, 170});
			target.fill_rect(rect{item.x, item.y, 3, item.height}, on ? ui_colors::gold_label : color{50, 46, 54, 180});
			body.draw_text_shadowed(target, lang::get(settings_catalog::label_of(cats[i])), item.x + 12,
			                        item.y + (item.height - body.get_line_height()) / 2,
			                        on ? ui_colors::gold_title : ui_colors::panel_body, ui_colors::text_shadow);
		}

		// the wide panel with the selected category's rows
		const rect panel = panel_rect();
		draw_content_box(target, kit, panel,
		                 content_box_style{.thick_frame = true, .header = 0, .show_label = false,
		                                   .bottom_ornament = false});
		const std::vector<setting_row> rows = category_rows(m_selected);
		// the rows draw CLIPPED to the panel and offset by the scroll, so a long category (Graphics already
		// overflows) stays inside its frame instead of spilling over the border and the Back button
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
		font& body = m_context.font_label;
		body.draw_text_shadowed(target, std::format("colour emoji ({})", codepoints.size()), side_margin, y,
		                        ui_colors::gold_label, ui_colors::text_shadow);
		y += body.get_line_height() + emoji_probe_gap / 2;

		// A short SAMPLE at the shipped size. The probe exists to prove the colour path works and that
		// data/emoji.json reached the atlas - the count in the heading above already reports the whole
		// set, so drawing all of it (or one row per size) only buried the settings panel behind emoji.
		// The colour face has no pinned binding (nothing draws emoji in a release build yet), so the probe
		// mints it through the LAZY path - which is the path chat emoji will use too, so this exercises it.
		font& emoji = m_context.fonts.at(font_face::emoji, emoji_store::emoji_face_height);
		int x = side_margin;
		for (const int codepoint : codepoints.first(std::min(emoji_probe_sample_count, codepoints.size())))
		{
			emoji.draw_emoji(target, codepoint, x, y);
			x += emoji.measure_emoji(codepoint) + emoji_probe_gap / 2;
		}
		y += emoji.get_line_height() + emoji_probe_gap;

		// the monochrome icon face on the row beneath, as the side-by-side control: it shares the sparse
		// bake path, so if text and icons are right and only the emoji are wrong, the colour path is at fault
		body.draw_text_shadowed(target, "icons", side_margin, y, ui_colors::gold_label, ui_colors::text_shadow);
		y += body.get_line_height() + emoji_probe_gap / 2;
		font& icons = m_context.font_icon;
		x = side_margin;
		for (const int codepoint : ui_icons::baked_codepoints())
		{
			icons.draw_icon(target, codepoint, x, y, ui_colors::panel_body);
			x += icons.measure_icon(codepoint) + emoji_probe_gap / 2;
		}
	}

	namespace
	{

		// A stable widget id for one settings row, derived from the lang.json id the row already carries: the
		// last dotted segment, with a layout-flavoured prefix dropped - "settings.row_ui_scale" -> "ui_scale",
		// "settings.hint_sound_music" -> "sound_music". Derived rather than hand-listed because a second table
		// beside a 45-row catalog is a table that drifts, and the catalog's label id is already the one thing
		// per row that is unique, stable and reviewed. The cost is that renaming a lang key renames a widget
		// id, which is contract - so a rename there is a rename here.
		[[nodiscard]] std::string widget_id_from_lang_id(std::string_view lang_id)
		{
			std::string_view leaf = lang_id;
			if (const std::size_t dot = leaf.rfind('.'); dot != std::string_view::npos)
			{
				leaf = leaf.substr(dot + 1);
			}
			constexpr std::array<std::string_view, 3> layout_prefixes{"row_", "hint_", "tab_"};
			for (const std::string_view prefix : layout_prefixes)
			{
				if (leaf.starts_with(prefix))
				{
					leaf.remove_prefix(prefix.size());
					break;
				}
			}
			return std::string(leaf);
		}

		// Does the laid-out control fall within the panel's scroll viewport at all? The rows are positioned at
		// content.y - scroll_offset, so a scrolled-away row keeps a rect - one that is off the panel entirely.
		// The widget report is "what is on screen right now", so those are left out and the caller wheels the
		// panel to reach them, exactly as a player would.
		[[nodiscard]] bool intersects(const rect& a, const rect& b)
		{
			return a.x <= b.x + b.width && b.x <= a.x + a.width && a.y <= b.y + b.height && b.y <= a.y + a.height;
		}

	} // namespace

	std::vector<agent_widget> settings_screen::agent_widgets()
	{
		std::vector<agent_widget> out;

		// The full-screen scale PREVIEW swallows everything else while it is up, so it is the whole report.
		if (m_preview_mode)
		{
			add_widget(out, "settings.preview_done", widget_kind::button, lang::get("settings.back"),
			           preview_done_rect());
			add_widget_value(out, "settings.preview_bar_scale", widget_kind::slider,
			                 lang::get("settings.row_bar_scale"), preview_slider_rect(0),
			                 std::format("{}", m_preview_bar.value()));
			add_widget_value(out, "settings.preview_ui_scale", widget_kind::slider,
			                 lang::get("settings.row_ui_scale"), preview_slider_rect(1),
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
			// a catalog row names itself by its label id; a generated Sound row has no catalog entry, so it
			// names itself by its hint id (which is per-channel and just as stable)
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
