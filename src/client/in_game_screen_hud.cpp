#include "in_game_screen.h"

#include "content_cache.h" // status_effect_of - the HP bar reads the live status names
#include "font_cache.h" // the glyph-atlas size cache: post-scaled text takes its atlas from here
#include "game_settings.h"
#include "lang.h"
#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

// The in-game screen's HUD: action bar geometry and fit, the HUD transform, bar values and numbers.
// Members declared in in_game_screen.h.

namespace hb::client
{
	rect in_game_screen::hud_bar_rect()
	{
		return rect{hud_x, hud_y, hud_width, hud_height};
	}

	rect in_game_screen::hud_stance_rect()
	{
		return rect{hud_x + hud_stance_x, hud_y + hud_stance_y, hud_stance_size, hud_stance_size};
	}

	rect in_game_screen::hud_action_cell_rect(int index)
	{
		const int col = index % hud_grid_cols;
		const int row = index / hud_grid_cols;
		return rect{hud_x + hud_grid_x + col * hud_cell_pitch, hud_y + hud_grid_y + row * hud_cell_pitch,
		            hud_cell_pitch, hud_cell_pitch};
	}

	int in_game_screen::hud_action_cell_at(int x, int y)
	{
		for (int i = 0; i < hud_grid_cols * hud_grid_rows; ++i)
		{
			if (hud_action_cell_rect(i).contains(x, y))
			{
				return i;
			}
		}
		return -1;
	}

	rect in_game_screen::fit_action_cell_art(const rect& slot, const hb::shared::sprite_sheet::sprite_frame& art)
	{
		if (art.width == 0 || art.height == 0)
		{
			return slot;
		}
		// contain-fit: the art's own aspect, never stretched to the square slot (its circles stay round)
		const double aspect = static_cast<double>(art.width) / static_cast<double>(art.height);
		int w = slot.width;
		int h = static_cast<int>(std::lround(slot.width / aspect));
		if (h > slot.height)
		{
			h = slot.height;
			w = static_cast<int>(std::lround(slot.height * aspect));
		}
		// drawn a touch under the slot so neighbouring cells never overlap; the hit rect is the full slot (HB-0310)
		w = std::max(1, static_cast<int>(std::lround(w * hud_action_cell_art_scale)));
		h = std::max(1, static_cast<int>(std::lround(h * hud_action_cell_art_scale)));
		return rect{slot.x + (slot.width - w) / 2, slot.y + (slot.height - h) / 2, w, h};
	}

	std::string in_game_screen::format_stat_value(int current, int maximum, stat_value_format mode,
	                                              lang::fraction_text& fraction)
	{
		switch (mode)
		{
		case stat_value_format::current_max:
			return fraction.get(current, maximum);
		case stat_value_format::percentage:
			return std::format("{}%", maximum > 0
			                                 ? static_cast<int>(std::lround(percent_scale * current / maximum))
			                                 : 0);
		case stat_value_format::numeric:
		default:
			return std::format("{}", current);
		}
	}

	std::string in_game_screen::format_exp_value(std::uint64_t current, std::uint64_t next, exp_value_format mode,
	                                             lang::fraction_text& fraction)
	{
		if (next == 0)
		{
			return std::string(lang::get("world.exp_max"));
		}
		switch (mode)
		{
		case exp_value_format::next_level:
			return std::format("{}", next);
		case exp_value_format::current_next:
			return fraction.get(static_cast<std::int64_t>(current), static_cast<std::int64_t>(next));
		case exp_value_format::percentage:
		default:
			return std::format("{}%", static_cast<int>(std::lround(percent_scale * static_cast<double>(current) /
			                                                       static_cast<double>(next))));
		}
	}

	float in_game_screen::fitted_action_bar_scale() const
	{
		// the setting whose drawn bar is exactly the window wide: 150% at 640x480 would push the right-hand cells off
		const float fits_window = static_cast<float>(m_context.target.ui_width()) /
		                          (static_cast<float>(hud_width) * action_bar_scale_reference);
		return std::min(m_context.graphics.action_bar_scale, fits_window);
	}

	in_game_screen::hud_transform in_game_screen::hud_bg_transform() const
	{
		// The HUD background mapped to its on-screen rect, scaled about the bottom-centre; everything anchors inside
		// it.
		const float s = effective_action_bar_scale(fitted_action_bar_scale());
		const float cx = native_width / 2.0f;                                        // the bar is authored around the 640 centre...
		const float win_cx = static_cast<float>(m_context.target.ui_width()) / 2.0f; // ...and re-centred on the
		const float cy = static_cast<float>(native_height);                         // window's bottom-centre
		const float bg_left = win_cx + (static_cast<float>(hud_x) - cx) * s;
		const float bg_top = cy + (static_cast<float>(hud_y) - cy) * s;
		// Round the far edges too; the real scale is rounded size / authored size, so children match the grooves.
		const int bg_x0 = static_cast<int>(std::lround(bg_left));
		const int bg_y0 = static_cast<int>(std::lround(bg_top));
		const int bg_x1 = static_cast<int>(std::lround(bg_left + static_cast<float>(hud_width) * s));
		const int bg_y1 = static_cast<int>(std::lround(bg_top + static_cast<float>(hud_height) * s));
		hud_transform t;
		t.origin_x = bg_x0;
		t.origin_y = bg_y0;
		t.scale_x = static_cast<float>(bg_x1 - bg_x0) / static_cast<float>(hud_width);
		t.scale_y = static_cast<float>(bg_y1 - bg_y0) / static_cast<float>(hud_height);
		return t;
	}

	rect in_game_screen::hud_scale_rect(const hud_transform& t, const rect& r) const
	{
		// Map a HUD-local rect inside the background by its real scale, snapping each edge rather than the size.
		const float left = t.origin_x + (static_cast<float>(r.x) - static_cast<float>(hud_x)) * t.scale_x;
		const float top = t.origin_y + (static_cast<float>(r.y) - static_cast<float>(hud_y)) * t.scale_y;
		const int x0 = static_cast<int>(std::lround(left));
		const int y0 = static_cast<int>(std::lround(top));
		const int x1 = static_cast<int>(std::lround(left + static_cast<float>(r.width) * t.scale_x));
		const int y1 = static_cast<int>(std::lround(top + static_cast<float>(r.height) * t.scale_y));
		return rect{x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
	}

	rect in_game_screen::hud_scale_rect(const rect& r) const
	{
		// one-off callers: recompute the frame-constant transform, then map through the overload
		return hud_scale_rect(hud_bg_transform(), r);
	}

	void in_game_screen::draw_hud_number(renderer& target, const hud_transform& t, const rect& anchor,
	                                     hud_number_align align, std::string_view text, font_face face,
	                                     float px, const color& tint, bool additive) const
	{
		// The face is requested AT `px`, so its metrics are already HUD-local and no other face's height is read.
		const float bar_scale = fitted_action_bar_scale();
		const float draw_scale = effective_action_bar_scale(bar_scale);
		// Nearest-sampled atlases are crisp only at their draw density: the bar scale (no UI scale here),
		// requested at the snapped bar scale while the draw stays exact.
		const float snapped_bar_scale =
			hud_number_atlas_scale_quantum * std::round(bar_scale / hud_number_atlas_scale_quantum);
		font& num_font = m_context.fonts.at(face, px, effective_action_bar_scale(snapped_bar_scale));
		const int text_w = num_font.measure_text(text);
		const int text_h = num_font.get_line_height();
		// place the text box inside the anchor per the alignment (each branch mirrors its call site's rounding)
		int local_x = anchor.x + (anchor.width - text_w) / 2;
		int local_y = anchor.y + (anchor.height - text_h) / 2;
		switch (align)
		{
		case hud_number_align::left:
			local_x = anchor.x; // hug the left end (vertical stays span-centred)
			break;
		case hud_number_align::right:
			local_x = anchor.x + anchor.width - text_w; // hug the right end (vertical stays span-centred)
			break;
		case hud_number_align::badge_centred:
			local_x = anchor.x + anchor.width / 2 - text_w / 2; // centre on the mid-point (rounds independently)
			local_y = anchor.y + anchor.height / 2 - text_h / 2;
			break;
		case hud_number_align::centred:
		default:
			break; // the span-centre computed above
		}
		// the bar's bottom is the window's: a line box centred on the thin exp strip would hang its baseline past
		// it, so no number's line box may end below the HUD (HB-0304)
		local_y = std::min(local_y, hud_y + hud_height - text_h);
		const rect on = hud_scale_rect(t, rect{local_x, local_y, text_w, text_h});
		if (additive)
		{
			// a soft additive glow over the bar / medallion
			num_font.draw_text_scaled_additive(target, text, static_cast<float>(on.x), static_cast<float>(on.y),
			                                   draw_scale, tint);
			return;
		}
		// a flat label with the kit drop shadow (only the map-name band takes this path)
		num_font.draw_text_scaled_shadowed(target, text, static_cast<float>(on.x), static_cast<float>(on.y), draw_scale,
		                                   tint, ui_colors::hud_map_name_shadow);
	}

	const hb::shared::net::status_effect_cache_row* in_game_screen::current_hp_bar_status() const
	{
		const hb::shared::net::status_effect_cache_row* found = nullptr;
		for (const hb::shared::net::active_status_entry& live : m_player_statuses)
		{
			const hb::shared::net::status_effect_cache_row* row = m_context.content.status_effect_of(live.status_effect_id);
			if (row == nullptr)
			{
				continue; // the cache row has not arrived yet
			}
			if (has_hp_bar_tint(*row))
			{
				return row;
			}
			if (found == nullptr && !row->hp_bar_fill_frame_name.empty())
			{
				found = row;
			}
		}
		return found;
	}

	const in_game_screen::hp_bar_look& in_game_screen::refreshed_hp_bar_look()
	{
		const hb::shared::net::status_effect_cache_row* row = current_hp_bar_status();
		const std::uint64_t generation =
			m_context.content.generation_of({hb::shared::net::cache_resource::status_effects});
		if (row == m_hp_bar_look.row && generation == m_hp_bar_look.cache_generation)
		{
			return m_hp_bar_look;
		}
		hp_bar_look look;
		look.row = row;
		look.cache_generation = generation;
		const std::string_view fill_name = row != nullptr && !row->hp_bar_fill_frame_name.empty()
			? std::string_view(row->hp_bar_fill_frame_name)
			: hp_bar_default_fill_name;
		// an unknown name draws the default fill
		look.fill_frame = m_hud_bar_frames.resolve(fill_name).value_or(
			ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::health_fill));
		if (row != nullptr && has_hp_bar_tint(*row))
		{
			look.tint_frame = m_hud_bar_frames.resolve(hp_bar_tint_frame_name);
			const auto channel = [&row](std::uint32_t shift)
			{ return static_cast<std::uint8_t>((row->hp_bar_tint >> shift) & hp_bar_channel_mask); };
			look.tint = color{channel(hp_bar_tint_shift_r), channel(hp_bar_tint_shift_g),
			                  channel(hp_bar_tint_shift_b), channel(0)};
		}
		m_hp_bar_look = look;
		return m_hp_bar_look;
	}

	void in_game_screen::hud_local_point(int screen_x, int screen_y, int& local_x, int& local_y) const
	{
		// inverse of hud_scale_rect: screen point back into unscaled HUD-local space for hit-testing.
		const hud_transform t = hud_bg_transform();
		local_x = static_cast<int>(
			std::lround(static_cast<float>(hud_x) + (static_cast<float>(screen_x) - t.origin_x) / t.scale_x));
		local_y = static_cast<int>(
			std::lround(static_cast<float>(hud_y) + (static_cast<float>(screen_y) - t.origin_y) / t.scale_y));
	}
} // namespace hb::client
