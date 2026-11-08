#include "ui_stage_cells.h"

#include "font.h"
#include "item_text.h" // grouped_number
#include "panel.h"     // draw_outline
#include "screen.h"    // screen_context
#include "ui_colors.h"
#include "ui_gold_price.h" // amount_width - a size's width, memoised per bake
#include "ui_icons.h"
#include "ui_layout.h" // draw_pane_box

#include <algorithm>
#include <cmath>
#include <numbers>

namespace hb::client
{
	namespace
	{
		constexpr double ring_grow_start = 0.2; // the rings widen over this stretch of the Burst
		constexpr double ring_grow_end = 0.6;
		constexpr int alpha_whole = 255;

		[[nodiscard]] double clamp01(double value)
		{
			return std::clamp(value, 0.0, 1.0);
		}

		// 0 before `start`, 1 after `end`, linear between
		[[nodiscard]] double phase(double t, double start, double end)
		{
			return clamp01((t - start) / (end - start));
		}

		[[nodiscard]] double ease_out(double t)
		{
			const double inverse = 1.0 - t;
			return 1.0 - inverse * inverse * inverse;
		}

		[[nodiscard]] std::uint8_t channel_mix(std::uint8_t from, std::uint8_t to, double t)
		{
			return static_cast<std::uint8_t>(std::lround(from + (to - from) * t));
		}

		[[nodiscard]] color mix(const color& from, const color& to, double t)
		{
			return color{channel_mix(from.r, to.r, t), channel_mix(from.g, to.g, t), channel_mix(from.b, to.b, t),
			             channel_mix(from.a, to.a, t)};
		}

		// the colour at `fraction` (0..1) of its own alpha
		[[nodiscard]] color faded(const color& base, double fraction)
		{
			return color{base.r, base.g, base.b,
			             static_cast<std::uint8_t>(std::lround(base.a * clamp01(fraction)))};
		}
	}

	void stage_cells::set_stages(std::span<const int> slots, int bought_stage)
	{
		m_slots.assign(slots.begin(), slots.end());
		const int last = std::max(0, static_cast<int>(m_slots.size()) - 1);
		m_bought = std::clamp(bought_stage, 0, last);
		if (m_burst_stage > last)
		{
			m_burst_stage = 0; // the stage the Burst was playing is gone
		}
	}

	void stage_cells::start_burst(int stage)
	{
		if (stage <= 0 || stage >= static_cast<int>(m_slots.size()))
		{
			return;
		}
		m_burst_stage = stage;
		m_burst_seconds = 0.0;
	}

	void stage_cells::update(double step_seconds)
	{
		if (m_burst_stage <= 0)
		{
			return;
		}
		m_burst_seconds += step_seconds;
		if (m_burst_seconds >= burst_seconds)
		{
			m_burst_stage = 0;
			m_burst_seconds = 0.0;
		}
	}

	int stage_cells::owned_shown() const
	{
		int total = 0;
		for (int stage = 0; stage <= m_bought && stage < static_cast<int>(m_slots.size()); ++stage)
		{
			total += m_slots[static_cast<std::size_t>(stage)];
		}
		if (m_burst_stage <= 0 || m_burst_stage > m_bought)
		{
			return total;
		}
		const int added = m_slots[static_cast<std::size_t>(m_burst_stage)];
		const double ticked = ease_out(phase(burst_progress(), tick_start, tick_end));
		return total - added + static_cast<int>(std::lround(added * ticked));
	}

	bool stage_cells::count_lit() const
	{
		const double progress = burst_progress();
		return m_burst_stage > 0 && progress > tick_start && progress < count_lit_end;
	}

	int stage_cells::height(std::size_t cell_count)
	{
		const int rows = static_cast<int>((cell_count + cells_per_row_max - 1) / cells_per_row_max);
		return rows <= 0 ? 0 : rows * cell_height + (rows - 1) * cell_gap;
	}

	rect stage_cells::cell_rect(const rect& area, std::size_t index) const
	{
		const std::size_t count = m_slots.size();
		const std::size_t rows = (count + cells_per_row_max - 1) / cells_per_row_max;
		const std::size_t per_row = (count + rows - 1) / rows;
		const int cell_width = (area.width - cell_gap * (static_cast<int>(per_row) - 1)) / static_cast<int>(per_row);
		const int column = static_cast<int>(index % per_row);
		const int row = static_cast<int>(index / per_row);
		return rect{area.x + column * (cell_width + cell_gap), area.y + row * (cell_height + cell_gap), cell_width,
		            cell_height};
	}

	std::string stage_cells::size_text(std::size_t index, int slots)
	{
		const std::string number = item_text::grouped_number(slots);
		return index == 0 ? number : "+" + number; // a stage ADDS slots to the base's own size
	}

	void stage_cells::draw(renderer& target, screen_context& ctx, const rect& area) const
	{
		if (m_slots.empty())
		{
			return;
		}
		const double progress = burst_progress();
		const std::size_t burst_cell = static_cast<std::size_t>(std::max(0, m_burst_stage));
		rect popped{};
		for (std::size_t index = 0; index < m_slots.size(); ++index)
		{
			const rect cell = cell_rect(area, index);
			if (m_burst_stage > 0 && index == burst_cell)
			{
				popped = popped_rect(cell);
				draw_burst_cell(target, popped);
				continue;
			}
			const bool owned = static_cast<int>(index) <= m_bought;
			const bool next = static_cast<int>(index) == m_bought + 1;
			// the gold rim walks on to the next cell once the Burst lands
			const bool rim_arriving = m_burst_stage > 0 && index == burst_cell + 1;
			draw_cell(target, ctx, cell, index, owned, next,
			          rim_arriving ? phase(progress, rim_move_start, rim_move_end) : 1.0);
		}
		if (m_burst_stage > 0)
		{
			draw_burst_effects(target, ctx, cell_rect(area, burst_cell), popped, burst_cell);
		}
	}

	void stage_cells::draw_cell(renderer& target, screen_context& ctx, const rect& cell, std::size_t index, bool owned,
	                            bool next, double rim_mix) const
	{
		const color rim = owned  ? ui_colors::stage_cell_owned_rim
		                  : next ? mix(ui_colors::stage_cell_locked_rim, ui_colors::stage_cell_next_rim, rim_mix)
		                         : ui_colors::stage_cell_locked_rim;
		draw_pane_box(target, cell, owned ? ui_colors::stage_cell_owned_fill : ui_colors::stage_cell_locked_fill, rim);

		font& label = ctx.dialog_font_label;
		font& icons = ctx.dialog_font_icon;
		const std::string text = size_text(index, m_slots[index]);
		const int text_width = gold_price::amount_width(label, text);
		const int text_y = cell.y + (cell.height - label.get_line_height()) / 2;
		if (owned)
		{
			label.draw_text_shadowed(target, text, cell.x + (cell.width - text_width) / 2, text_y,
			                         ui_colors::panel_body, ui_colors::text_shadow);
			return;
		}
		// an unbought cell: the lock, then the size, both greyed (gold on the next one to buy)
		const int lock_w = lock_width(icons);
		const color ink = next ? mix(ui_colors::checkbox_ink_disabled, ui_colors::gold_title, rim_mix)
		                       : ui_colors::checkbox_ink_disabled;
		const int group_width = lock_w + lock_text_gap + text_width;
		const int left = cell.x + (cell.width - group_width) / 2;
		icons.draw_icon(target, ui_icons::lock, left, cell.y + (cell.height - icons.get_line_height()) / 2, ink);
		label.draw_text_shadowed(target, text, left + lock_w + lock_text_gap, text_y, ink, ui_colors::text_shadow);
	}

	int stage_cells::lock_width(font& icons) const
	{
		if (!m_lock_stamp.current(icons))
		{
			m_lock_width = icons.measure_icon(ui_icons::lock);
			m_lock_stamp.take(icons);
		}
		return m_lock_width;
	}

	rect stage_cells::popped_rect(const rect& cell) const
	{
		const double scale =
			1.0 + pop_growth * std::sin(std::numbers::pi * phase(burst_progress(), flash_in_start, pop_end));
		const int width = static_cast<int>(std::lround(cell.width * scale));
		const int height = static_cast<int>(std::lround(cell.height * scale));
		return rect{cell.x + (cell.width - width) / 2, cell.y + (cell.height - height) / 2, width, height};
	}

	void stage_cells::draw_burst_cell(renderer& target, const rect& popped) const
	{
		const double progress = burst_progress();
		draw_pane_box(target, popped,
		              mix(ui_colors::stage_cell_locked_fill, ui_colors::stage_cell_owned_fill,
		                  phase(progress, flash_in_end, fill_in_end)),
		              mix(ui_colors::stage_cell_next_rim, ui_colors::stage_cell_owned_rim,
		                  phase(progress, settle_start, settle_end)));
	}

	void stage_cells::draw_burst_effects(renderer& target, screen_context& ctx, const rect& cell, const rect& popped,
	                                     std::size_t index) const
	{
		const double progress = burst_progress();

		const double flash =
			phase(progress, flash_in_start, flash_in_end) * (1.0 - phase(progress, flash_in_end, flash_out_end));
		if (flash > 0.0)
		{
			const rect inner{popped.x + 1, popped.y + 1, popped.width - 2, popped.height - 2};
			target.fill_rect(inner, faded(ui_colors::stage_cell_glow, flash * flash_alpha_max / alpha_whole));
			for (int ring = 0; ring < ring_count; ++ring)
			{
				const int grow =
					static_cast<int>(std::lround((ring + 1) * ring_step * phase(progress, ring_grow_start, ring_grow_end)));
				draw_outline(target, rect{popped.x - grow, popped.y - grow, popped.width + 2 * grow, popped.height + 2 * grow},
				             faded(ui_colors::stage_cell_glow, flash * ring_alpha_max / alpha_whole / (ring + 1)));
			}
		}

		font& label = ctx.dialog_font_label;
		font& icons = ctx.dialog_font_icon;
		const std::string text = size_text(index, m_slots[index]);
		const int text_width = gold_price::amount_width(label, text);
		if (progress < flash_in_end)
		{
			// the lock still shows, fading out as the flash takes the cell
			icons.draw_icon(target, ui_icons::lock, cell.x + (cell.width - lock_width(icons)) / 2,
			                cell.y + (cell.height - icons.get_line_height()) / 2,
			                faded(ui_colors::gold_title, 1.0 - phase(progress, flash_in_start, flash_in_end)));
		}
		else
		{
			label.draw_text_shadowed(target, text, cell.x + (cell.width - text_width) / 2,
			                         cell.y + (cell.height - label.get_line_height()) / 2,
			                         mix(ui_colors::gold_title, ui_colors::panel_body,
			                             phase(progress, settle_start, settle_end)),
			                         ui_colors::text_shadow);
		}

		// "+N" floats up from the cell and fades
		const double rise = phase(progress, float_start, float_end);
		if (rise > 0.0 && rise < 1.0)
		{
			font& bold = ctx.dialog_font_bold;
			const int float_width = gold_price::amount_width(bold, text);
			const int bottom = cell.y - static_cast<int>(std::lround(float_rise * ease_out(rise)));
			bold.draw_text_shadowed(target, text, cell.x + (cell.width - float_width) / 2, bottom - bold.get_line_height(),
			                        faded(ui_colors::gold_title, 1.0 - rise), faded(ui_colors::text_shadow, 1.0 - rise));
		}
	}

} // namespace hb::client
