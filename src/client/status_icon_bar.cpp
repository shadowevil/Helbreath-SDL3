#include "status_icon_bar.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING (journal_status)
#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect / fill_pie_sweep / cursor_overlay_bounds
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "lang.h"
#include "renderer.h"
#include "spell_text.h" // weave / wrap_spans / duration_text - the SHARED description substituter
#include "tooltip_style.h"
#include "ui_colors.h" // status_pie_veil - the countdown wedge's shade
#include "world_assets.h" // the session-held icon sheet

#include "shared/game/localization.h"   // the 'status_effect.<entity>.<field>' key shape
#include "shared/game/spell_magnitude.h" // status_tick_roll_min - the low end of every tick's roll
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace loc = hb::shared::game::localization;
	namespace ts = tooltip_style;
	namespace units = hb::shared::units;

	bool status_icon_bar::bound_symbol(std::string_view internal_name, std::size_t& symbol_frame)
	{
		const auto found = std::find_if(icon_bindings.begin(), icon_bindings.end(),
		                                [internal_name](const icon_binding& binding)
		                                { return binding.internal_name == internal_name; });
		if (found == icon_bindings.end())
		{
			return false;
		}
		symbol_frame = found->symbol_frame;
		return true;
	}

	// reads the aged copy, never the wire snapshot, so every printed time agrees with the pie
	int status_icon_bar::remaining_ms_of(double remaining_seconds)
	{
		const double milliseconds = remaining_seconds * units::milliseconds_per_second;
		return static_cast<int>(std::clamp(milliseconds, 0.0, max_remaining_ms));
	}

	status_icon_bar::status_icon_bar(screen_context& context)
		: m_context(context), m_sheet(context.world.status_icon_sheet)
	{
	}

	std::vector<std::string_view> status_icon_bar::bound_status_names()
	{
		std::vector<std::string_view> names;
		names.reserve(icon_bindings.size());
		for (const icon_binding& binding : icon_bindings)
		{
			names.emplace_back(binding.internal_name);
		}
		return names;
	}

	bool status_icon_bar::load()
	{
		if (m_sheet.slot_count() > 0)
		{
			return true; // an earlier entry this session loaded it
		}
		// drawn at a fraction of its dense bake, so each icon is resampled sharp to its slot's pixels (HB-0295)
		if (!m_sheet.load_sharp_group(m_context.target, m_context.archives, icon_sheet_group, 0,
		                              status_icons::bake_density, m_context.resampler, nullptr))
		{
			log::warning("status icons: sprites/status_icons failed to load - the status row draws nothing");
			return false;
		}
		return true;
	}

	void status_icon_bar::layout(const rect& bar_area,
	                             std::span<const hb::shared::net::active_status_entry> statuses,
	                             std::chrono::steady_clock::time_point received_at)
	{
		// the previous row is the clock's memory: an id already there keeps its ceiling, a new one starts fresh
		const std::vector<slot> previous = std::move(m_slots);
		m_slots.clear();
		const auto previously_seen = [&previous](std::uint16_t status_effect_id) -> const slot*
		{
			const auto seen = std::find_if(previous.begin(), previous.end(),
			                               [status_effect_id](const slot& past)
			                               { return past.entry.status_effect_id == status_effect_id; });
			return seen == previous.end() ? nullptr : &*seen;
		};

		sprite& sheet = m_sheet[0];
		const auto plate = sheet.get_frame(status_icons::backing);
		const int icon_w = static_cast<int>(plate.logical_width());
		const int icon_h = static_cast<int>(plate.logical_height());
		if (icon_w <= 0 || icon_h <= 0)
		{
			return; // the sheet never loaded; draw nothing rather than dividing by a zero pitch below
		}

		// split by the cache row's `positive` column; a status whose row has not arrived is skipped, not guessed
		std::vector<slot> left;  // positive
		std::vector<slot> right; // negative
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			const hb::shared::net::status_effect_cache_row* row =
				m_context.content.status_effect_of(live.status_effect_id);
			if (row == nullptr)
			{
				continue;
			}
			slot made;
			made.entry = live;
			made.positive = row->positive != 0;
			made.has_symbol = bound_symbol(row->internal_name, made.symbol_frame);
			// the packet's number is authoritative and replaces the aged clock; 0 = no duration, no pie
			const double fresh_seconds = static_cast<double>(live.remaining_ms) / units::milliseconds_per_second;
			made.expires_at = received_at + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			                                   std::chrono::duration<double>(fresh_seconds));
			made.remaining_seconds = fresh_seconds;
			const slot* before = previously_seen(live.status_effect_id);
			// raise-only, so the arc never jumps back to full; a new instance's first sight is its full duration
			made.ceiling_seconds = before == nullptr ? fresh_seconds
			                                        : std::max(before->ceiling_seconds, fresh_seconds);
#ifdef DEF_CLAUDE_TESTING
			if (before == nullptr)
			{
				journal_status("status_started", made, fresh_seconds);
			}
			// the local clock's drift from a re-stated value (a refresh is reported apart); includes one-way latency
			if (before != nullptr && before->ceiling_seconds > 0.0)
			{
				const double drift_ms = (before->remaining_seconds - fresh_seconds) * units::milliseconds_per_second;
				const bool refreshed = fresh_seconds > before->remaining_seconds + drift_refresh_threshold_seconds;
				log::debug("status clock: id {} aged {:.3f}s server {:.3f}s {} {:.1f} ms", live.status_effect_id,
				           before->remaining_seconds, fresh_seconds, refreshed ? "refreshed by" : "drift",
				           refreshed ? -drift_ms : drift_ms);
				if (refreshed)
				{
					journal_status("status_refreshed", made, fresh_seconds);
				}
			}
#endif
			(made.positive ? left : right).push_back(made);
		}
#ifdef DEF_CLAUDE_TESTING
		// a running instance absent now was retired by the server: our countdown's reading is its lifetime error
		// (latency and a late expiry check both push it negative, so a positive reading is the interesting one)
		for (const slot& past : previous)
		{
			const auto still_here = std::find_if(statuses.begin(), statuses.end(),
			                                     [&past](const hb::shared::net::active_status_entry& live)
			                                     { return live.status_effect_id == past.entry.status_effect_id; });
			if (still_here != statuses.end())
			{
				continue;
			}
			// read the deadline here: update() ran before the network pump, so the cached value is a frame stale
			const double left_on_our_clock = std::chrono::duration<double>(past.expires_at - received_at).count();
			journal_status("status_ended", past, past.ceiling_seconds > 0.0 ? left_on_our_clock : 0.0);
			if (past.ceiling_seconds > 0.0)
			{
				log::debug("status clock: id {} retired by server with {:.1f} ms still on the local clock "
				           "(over a {:.1f}s life)",
				           past.entry.status_effect_id, left_on_our_clock * units::milliseconds_per_second,
				           past.ceiling_seconds);
			}
		}
#endif

		// ordered by id, so a reshuffled wire list never swaps icons under the cursor
		const auto by_id = [](const slot& a, const slot& b)
		{ return a.entry.status_effect_id < b.entry.status_effect_id; };
		std::sort(left.begin(), left.end(), by_id);
		std::sort(right.begin(), right.end(), by_id);

		// anchored on the bar's own edges; each side may take half the bar before it wraps
		const int side_w = bar_area.width / side_width_divisor;
		const int bar_left = bar_area.x;
		const int bar_right = bar_area.x + bar_area.width;
		const int pitch = icon_w + icon_gap;
		const int row_pitch = icon_h + icon_gap;
		// n icons span n*pitch - icon_gap; at least one, so a side narrower than an icon still packs
		const int per_row = std::max(1, (side_w + icon_gap) / pitch);
		// row 0 sits just above the bar; later rows stack upward
		const auto row_y_for = [&bar_area, icon_h, row_pitch](int row)
		{ return bar_area.y - bar_gap - icon_h - row * row_pitch; };

		// one rule for both sides, mirrored by `leftward`; the last row keeps packing rather than drop a status
		const auto place = [&](std::vector<slot>& side, bool leftward)
		{
			for (std::size_t i = 0; i < side.size(); ++i)
			{
				const int index = static_cast<int>(i);
				const int row = std::min(index / per_row, max_icon_rows - 1);
				const int column = index - row * per_row;
				const int offset = column * pitch;
				const int x = leftward ? bar_right - icon_w - offset : bar_left + offset;
				side[i].area = rect{x, row_y_for(row), icon_w, icon_h};
				m_slots.push_back(side[i]);
			}
		};
		place(left, false);
		place(right, true);
	}

	void status_icon_bar::render(renderer& target, const hud_mapper& to_screen)
	{
		if (m_slots.empty() || !to_screen)
		{
			return;
		}
		sprite& sheet = m_sheet[0];
		for (const slot& which : m_slots)
		{
			// plate and symbol share one rect: every symbol is centred on its cell, so no per-symbol offset
			const rect dest = to_screen(which.area);
			sheet.draw_scaled(target, status_icons::backing, dest);
			if (which.has_symbol)
			{
				sheet.draw_scaled(target, which.symbol_frame, dest);
			}
			// the countdown pie, only where there is a duration (a dial that never moves reads as broken)
			if (which.ceiling_seconds > 0.0)
			{
				const double spent = 1.0 - which.remaining_seconds / which.ceiling_seconds;
				// the clip radius follows the destination width, so it tracks the bar scale like the plate
				const int corner = static_cast<int>(std::lround(
					static_cast<float>(dest.width) * status_icons::plate_corner_radius_fraction));
				fill_pie_sweep(target, dest, spent, corner, ui_colors::status_pie_veil);
			}
		}
	}

	int status_icon_bar::slot_at(int hud_local_x, int hud_local_y) const
	{
		// back to front: the last-row overflow can overlap, and the last drawn is the one on top
		for (std::size_t i = m_slots.size(); i > 0; --i)
		{
			if (m_slots[i - 1].area.contains(hud_local_x, hud_local_y))
			{
				return static_cast<int>(i - 1);
			}
		}
		return -1;
	}

	void status_icon_bar::update(double step_seconds, int hovered)
	{
		// countdowns read the wall-clock deadline, not step_seconds; a slot past it holds at 0 until the server removes it
		const auto now = std::chrono::steady_clock::now();
		for (slot& which : m_slots)
		{
			if (which.ceiling_seconds > 0.0)
			{
				which.remaining_seconds =
					std::max(0.0, std::chrono::duration<double>(which.expires_at - now).count());
			}
		}
		if (hovered != m_timed_slot)
		{
			m_timed_slot = hovered;
			m_hover_seconds = 0.0;
			return;
		}
		if (hovered >= 0)
		{
			m_hover_seconds += step_seconds;
		}
	}

	std::string status_icon_bar::status_name(const slot& which) const
	{
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		if (row == nullptr)
		{
			return {};
		}
		// the raw internal name is the fallback: un-localized server content shows raw on purpose
		return m_context.content.localization().resolve(loc::ns_status_effect, row->internal_name,
		                                                loc::field_name, row->internal_name);
	}

	std::string status_icon_bar::with_count(std::string_view lang_id, const std::string& count)
	{
		std::string text(lang::get(lang_id));
		if (const std::size_t at = text.find(count_token); at != std::string::npos)
		{
			text.replace(at, count_token.size(), count);
		}
		return text;
	}

	std::vector<std::pair<std::string, std::string>> status_icon_bar::description_values(const slot& which) const
	{
		// an unlisted token renders verbatim; {status_duration} (the authored full duration) is not known here
		std::vector<std::pair<std::string, std::string>> values;
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		if (row == nullptr)
		{
			return values;
		}
		values.emplace_back("remaining", spell_text::duration_text(remaining_ms_of(which.remaining_seconds)));
		values.emplace_back("defense_bonus", std::to_string(row->defense_bonus));
		// percent stopped, not percent taken (legacy world 0078 inverted the column's meaning)
		values.emplace_back("magic_protection_pct", std::to_string(row->magic_protection_pct));
		values.emplace_back("stacks", std::to_string(static_cast<int>(which.entry.stacks)));
		// the instance's own roll band (spells.md 4.78), bound only when it ticks damage at all
		if (which.entry.magnitude > 0 && which.entry.tick_ms > 0)
		{
			values.emplace_back("tick_min", std::to_string(hb::shared::game::status_tick_roll_min));
			values.emplace_back("tick_max", std::to_string(which.entry.magnitude));
		}
		// {arrow_protection_pct} stays unbound (visibly raw): the status cache blob carries only the magic row
		return values;
	}

	void status_icon_bar::render_tooltip(renderer& target, int hovered) const
	{
		if (hovered < 0 || hovered >= static_cast<int>(m_slots.size()) || m_hover_seconds < tooltip_dwell_seconds)
		{
			return;
		}
		const slot& which = m_slots[static_cast<std::size_t>(hovered)];
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		if (row == nullptr)
		{
			return;
		}

		// the item tooltip's look (body_bold hierarchy): a status is a named thing with a sentence, not a spell title
		const float overlay_scale = target.active_ui_scale();
		const ts::fonts faces = ts::bind_fonts(m_context, overlay_scale, font_face::body_bold,
		                                       ts::item_name_scale, ts::item_stat_scale, ts::item_desc_scale);
		font& name_font = faces.name;
		font& stat_font = faces.stat;
		font& body_font = faces.desc;

		const content_localization& strings = m_context.content.localization();
		const std::string display_name = status_name(which);
		// no fallback sentence: an invented line would hide the gap the raw-interim rule exposes
		const std::string display_desc =
			strings.resolve(loc::ns_status_effect, row->internal_name, loc::field_description, "");

		// the live countdown, and the stack count only where stacking is in play
		std::string remaining_str;
		if (const std::string text = spell_text::duration_text(remaining_ms_of(which.remaining_seconds));
		    !text.empty())
		{
			remaining_str = with_count("status.tooltip.remaining", text);
		}
		std::string stacks_str;
		if (which.entry.stacks > 1)
		{
			stacks_str = with_count("status.tooltip.stacks", std::to_string(static_cast<int>(which.entry.stacks)));
		}

		const std::vector<std::pair<std::string, std::string>> values = description_values(which);
		const std::vector<spell_text::description_span> spans = spell_text::weave(display_desc, values);
		const int desc_wrap_width = static_cast<int>(static_cast<float>(ts::desc_wrap) / ts::item_desc_scale);
		const std::vector<std::vector<spell_text::description_span>> lines =
			spell_text::wrap_spans(spans, desc_wrap_width, spell_text::measure_with(body_font));

		const bool has_name = !display_name.empty();
		const bool has_stats = !remaining_str.empty() || !stacks_str.empty();
		const bool has_desc = !lines.empty();
		if (!has_name && !has_stats && !has_desc)
		{
			return;
		}

		const int name_h = ts::scaled_height(name_font, ts::item_name_scale);
		const int stat_h = ts::scaled_height(stat_font, ts::item_stat_scale);
		const int line_h = ts::scaled_height(body_font, ts::item_desc_scale);

		int content_w = has_name ? ts::scaled_width(name_font, display_name, ts::item_name_scale) : 0;
		content_w = std::max(content_w, ts::scaled_width(stat_font, remaining_str, ts::item_stat_scale));
		content_w = std::max(content_w, ts::scaled_width(stat_font, stacks_str, ts::item_stat_scale));
		for (const std::vector<spell_text::description_span>& line : lines)
		{
			int width = 0;
			for (const spell_text::description_span& run : line)
			{
				width += ts::scaled_width(body_font, run.text, ts::item_desc_scale);
			}
			content_w = std::max(content_w, width);
		}
		content_w = std::min(content_w, ts::max_content_width);

		int box_h = ts::pad_y;
		if (has_name)
		{
			box_h += name_h;
		}
		if (has_stats)
		{
			box_h += (has_name ? ts::section_gap : 0) + (remaining_str.empty() ? 0 : stat_h) +
			         (stacks_str.empty() ? 0 : stat_h);
		}
		if (has_desc)
		{
			box_h += 2 * ts::section_gap + ts::divider_thickness + static_cast<int>(lines.size()) * line_h;
		}
		box_h += ts::pad_y;
		const int box_w = content_w + 2 * ts::pad_x;

		// clamped like the item and spell tooltips; outside any UI-scale scope this is the plain clamp
		const overlay_bounds x_range =
			cursor_overlay_bounds(overlay_scale, m_context.mouse_x, box_w, m_context.target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, m_context.mouse_y, box_h, native_height);
		const int box_x = std::clamp(m_context.mouse_x + ts::cursor_offset, x_range.low, x_range.high);
		// the row sits near the view's bottom, so the box prefers to go up from the pointer
		const int box_y = std::clamp(m_context.mouse_y - box_h - ts::cursor_offset, y_range.low, y_range.high);

		const rect box{box_x, box_y, box_w, box_h};
		fill_rounded_rect(target, box, ts::corner_radius, ts::fill_color);
		stroke_rounded_rect(target, box, ts::corner_radius, ts::border_color);

		const int text_x = box_x + ts::pad_x;
		int y = box_y + ts::pad_y;
		if (has_name)
		{
			name_font.draw_text_scaled(target, display_name, static_cast<float>(text_x), static_cast<float>(y),
			                           ts::item_name_scale, ts::name_color);
			y += name_h;
		}
		if (has_stats)
		{
			y += has_name ? ts::section_gap : 0;
			const auto stat_row = [&](const std::string& text)
			{
				if (text.empty())
				{
					return;
				}
				stat_font.draw_text_scaled(target, text, static_cast<float>(text_x), static_cast<float>(y),
				                           ts::item_stat_scale, ts::stat_color);
				y += stat_h;
			};
			stat_row(remaining_str);
			stat_row(stacks_str);
		}
		if (has_desc)
		{
			y += ts::section_gap;
			target.fill_rect(rect{text_x, y, box_w - 2 * ts::pad_x, ts::divider_thickness}, ts::divider_color);
			y += ts::divider_thickness + ts::section_gap;
			for (const std::vector<spell_text::description_span>& line : lines)
			{
				float x = static_cast<float>(text_x);
				for (const spell_text::description_span& run : line)
				{
					body_font.draw_text_scaled(target, run.text, x, static_cast<float>(y), ts::item_desc_scale,
					                           run.emphasis ? ts::desc_value_color : ts::desc_color);
					x += static_cast<float>(ts::scaled_width(body_font, run.text, ts::item_desc_scale));
				}
				y += line_h;
			}
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void status_icon_bar::journal_status(std::string_view type, const slot& which, double remaining_seconds) const
	{
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		const std::string name = row != nullptr ? row->internal_name : std::string{};
		journal_record(journal_channel::state_player, type, [&](journal_fields& fields)
		{
			// remaining_ms is the countdown at this moment (0 for an untimed status); duration_s is the pie's ceiling
			fields.add("status_effect_id", which.entry.status_effect_id)
				.add("name", name)
				.add("positive", which.positive)
				.add("timed", which.ceiling_seconds > 0.0)
				.add("remaining_ms", remaining_ms_of(remaining_seconds))
				.add("duration_s", which.ceiling_seconds);
		});
	}

	void status_icon_bar::agent_widgets(std::vector<agent_widget>& out, const hud_mapper& to_screen) const
	{
		if (!to_screen)
		{
			return;
		}
		const std::size_t first = out.size();
		for (std::size_t i = 0; i < m_slots.size(); ++i)
		{
			const slot& which = m_slots[i];
			// named as the tooltip resolves it; the value carries polarity and the live countdown
			const std::string label = status_name(which);
			std::string value = which.positive ? "positive" : "negative";
			if (const std::string text = spell_text::duration_text(remaining_ms_of(which.remaining_seconds));
			    !text.empty())
			{
				value.append(", ").append(text);
			}
			// the pie's own numbers, so a test asserts the wedge without pixels; "no timer" is not a 0
			if (which.ceiling_seconds > 0.0)
			{
				const double spent = std::clamp(1.0 - which.remaining_seconds / which.ceiling_seconds, 0.0, 1.0);
				value.append(std::format(", pie {:.2f} of {:.1f}s", spent, which.ceiling_seconds));
			}
			else
			{
				value.append(", no timer");
			}
			if (!which.has_symbol)
			{
				value.append(", no icon"); // the plate drew alone - say so rather than letting it read as art
			}
			add_widget_value(out, std::format("hud.status{}", i), widget_kind::slot, label,
			                 to_screen(which.area), std::move(value));
		}
		set_widget_owner(out, first, "screen:in_game");
	}
#endif

} // namespace hb::client
