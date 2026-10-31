#include "statistics_view.h"

#include "content_cache.h"
#include "events.h"
#include "font.h"
#include "item_text.h" // display_name, grouped_number
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_slots.h"

#include "shared/game/localization.h"
#include "shared/game/statistics.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;
	namespace loc = hb::shared::game::localization;

	namespace
	{
		using stat = game::statistic;
		using table = game::statistic_table;

		// how a table row's key becomes a name: a creature / spell / item from the content cache, else "#<id>"
		enum class name_kind : std::uint8_t
		{
			creature,
			spell,
			item,
			map,
		};

		struct stat_def
		{
			stat id;
			std::string_view label_key;
		};
		struct table_def
		{
			table id;
			name_kind names;
			bool duration; // the values are seconds, shown as "31h 12m"
			std::string_view heading_key;
			bool current_map = false; // keyed by map id: the current map's row advances locally between pushes
		};
		struct section_def
		{
			std::string_view title_key;
			std::span<const stat_def> stats;
			std::span<const table_def> tables;
			bool bars; // a thin bar under each table row, against the top value
		};

		// --- the sections' contents, in the order the dropdown lists them ---
		constexpr std::array general_stats{
			stat_def{stat::levels_gained, "statistics.stat.levels_gained"},
			stat_def{stat::stat_points_spent, "statistics.stat.stat_points_spent"},
			stat_def{stat::chat_lines, "statistics.stat.chat_lines"},
			stat_def{stat::mail_sent, "statistics.stat.mail_sent"},
			stat_def{stat::mail_opened, "statistics.stat.mail_opened"},
			stat_def{stat::map_changes, "statistics.stat.map_changes"},
			stat_def{stat::recalls, "statistics.stat.recalls"},
			stat_def{stat::revives, "statistics.stat.revives"}};
		constexpr std::array bestiary_stats{stat_def{stat::creature_kills, "statistics.stat.creature_kills"}};
		constexpr std::array bestiary_tables{
			table_def{table::kills_by_creature, name_kind::creature, false, {}}};
		constexpr std::array combat_stats{
			stat_def{stat::damage_dealt_creatures, "statistics.stat.damage_dealt_creatures"},
			stat_def{stat::damage_dealt_players, "statistics.stat.damage_dealt_players"},
			stat_def{stat::damage_taken_creatures, "statistics.stat.damage_taken_creatures"},
			stat_def{stat::damage_taken_players, "statistics.stat.damage_taken_players"},
			stat_def{stat::physical_hits, "statistics.stat.physical_hits"},
			stat_def{stat::physical_misses, "statistics.stat.physical_misses"},
			stat_def{stat::critical_hits, "statistics.stat.critical_hits"},
			stat_def{stat::blows_dodged, "statistics.stat.blows_dodged"},
			stat_def{stat::blows_blocked, "statistics.stat.blows_blocked"},
			stat_def{stat::player_kills, "statistics.stat.player_kills"},
			stat_def{stat::deaths_by_creature, "statistics.stat.deaths_by_creature"},
			stat_def{stat::deaths_by_player, "statistics.stat.deaths_by_player"},
			stat_def{stat::deaths_other, "statistics.stat.deaths_other"}};
		constexpr std::array spell_tables{table_def{table::spells_cast, name_kind::spell, false, {}}};
		constexpr std::array item_tables{table_def{table::item_uses, name_kind::item, false, {}}};
		constexpr std::array economy_stats{
			stat_def{stat::gold_gained, "statistics.stat.gold_gained"},
			stat_def{stat::gold_picked_up, "statistics.stat.gold_picked_up"},
			stat_def{stat::gold_from_selling, "statistics.stat.gold_from_selling"},
			stat_def{stat::gold_spent, "statistics.stat.gold_spent"},
			stat_def{stat::gold_spent_buying, "statistics.stat.gold_spent_buying"}};
		constexpr std::array profession_stats{
			stat_def{stat::fishing_casts, "statistics.stat.fishing_casts"},
			stat_def{stat::fishing_catches, "statistics.stat.fishing_catches"},
			stat_def{stat::crafts_succeeded, "statistics.stat.crafts_succeeded"},
			stat_def{stat::crafts_failed, "statistics.stat.crafts_failed"}};
		constexpr std::array profession_tables{
			table_def{table::gathered, name_kind::item, false, "statistics.table.gathered"},
			table_def{table::crafted, name_kind::item, false, "statistics.table.crafted"}};
		constexpr std::array travel_stats{stat_def{stat::tiles_traversed, "statistics.stat.tiles_traversed"},
		                                  stat_def{stat::tiles_run, "statistics.stat.tiles_run"}};
		constexpr std::array travel_tables{table_def{table::seconds_on_map, name_kind::map, true, {}, true}};

		constexpr std::array sections{
			section_def{"statistics.section.general", general_stats, {}, false},
			section_def{"statistics.section.bestiary", bestiary_stats, bestiary_tables, true},
			section_def{"statistics.section.combat", combat_stats, {}, false},
			section_def{"statistics.section.spells", {}, spell_tables, false},
			section_def{"statistics.section.items", {}, item_tables, false},
			section_def{"statistics.section.economy", economy_stats, {}, false},
			section_def{"statistics.section.professions", profession_stats, profession_tables, false},
			section_def{"statistics.section.travel", travel_stats, travel_tables, false}};

		constexpr std::array mode_keys{"statistics.mode.session", "statistics.mode.lifetime"};
		constexpr std::array tile_caption_keys{"statistics.tile.time_played", "statistics.tile.experience",
		                                       "statistics.tile.gold", "statistics.tile.tiles"};
		// the three tiles after Time played read their value from one stat each
		constexpr std::array tile_stats{stat::seconds_played, stat::experience_gained, stat::gold_gained,
		                                stat::tiles_traversed};
		constexpr std::size_t time_tile = 0;

		constexpr section_metrics heading_metrics{.heading_h = 16, .gap_above = 6, .rule_gap = 2, .indent = 0};
		constexpr int heading_below = 3; // air under a heading's rule, before its rows
		constexpr double seconds_per_hour_f = 3600.0;
		constexpr std::uint64_t milliseconds_per_second = 1000;
		constexpr std::uint64_t seconds_per_minute = 60;
		constexpr std::uint64_t seconds_per_hour = 3600;

		[[nodiscard]] std::string number_text(std::uint64_t value)
		{
			constexpr auto largest = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
			return item_text::grouped_number(static_cast<std::int64_t>(std::min(value, largest)));
		}

		[[nodiscard]] std::string duration_of(std::uint64_t seconds)
		{
			const std::uint64_t hours = seconds / seconds_per_hour;
			const std::uint64_t minutes = (seconds % seconds_per_hour) / seconds_per_minute;
			if (hours > 0)
			{
				return lang::format("statistics.duration.hours_minutes", {std::to_string(hours), std::to_string(minutes)});
			}
			if (minutes > 0)
			{
				// the seconds are zero-padded so the readout does not jitter as it counts
				return lang::format("statistics.duration.minutes_seconds",
				                    {std::to_string(minutes), std::format("{:02}", seconds % seconds_per_minute)});
			}
			return lang::format("statistics.duration.seconds", {std::to_string(seconds)});
		}

		// the name a table row's key resolves to; an id the cache does not know shows "#<id>"
		[[nodiscard]] std::string name_of(const content_cache& content, name_kind kind, std::uint32_t key)
		{
			const std::string unknown = std::format("#{}", key);
			// the cache ids are u16: a larger key names nothing and must never alias another id
			if (key > std::numeric_limits<std::uint16_t>::max() && kind != name_kind::map)
			{
				return unknown;
			}
			const auto id = static_cast<std::uint16_t>(key);
			switch (kind)
			{
			case name_kind::creature:
				if (const net::creature_cache_row* row = content.creature_of(id))
				{
					return content.localization().resolve(loc::ns_creature, row->internal_name, loc::field_name,
					                                      row->internal_name);
				}
				break;
			case name_kind::spell:
				if (const net::spell_cache_row* row = content.spell_of(id))
				{
					return content.localization().resolve(loc::ns_spell, row->spell_name, loc::field_name,
					                                      row->spell_name);
				}
				break;
			case name_kind::item:
				if (const net::item_cache_row* row = content.item_of(id))
				{
					return item_text::display_name(content, row->item_name);
				}
				break;
			case name_kind::map:
				// id -> raw internal name (map_roster) -> loc_map; the raw name when un-localized
				if (const std::string* raw = content.map_name_of(key))
				{
					return content.localization().resolve(loc::ns_map, *raw, loc::field_name, *raw);
				}
				break;
			}
			return unknown;
		}
	}

	void statistics_view::set_snapshot(const net::statistics_snapshot* latest, std::uint64_t revision)
	{
		if (latest == nullptr)
		{
			if (m_have_data)
			{
				m_have_data = false;
				m_data = {};
				m_revision = never_taken;
				m_rows_dirty = true;
				m_tiles_second = never_taken;
			}
			return;
		}
		if (m_have_data && revision == m_revision)
		{
			return;
		}
		m_data = *latest;
		m_have_data = true;
		m_revision = revision;
		m_rows_dirty = true;
		m_tiles_second = never_taken;
	}

	statistics_view::time_anchor statistics_view::anchor_from(const net::statistics_snapshot& first,
	                                                          std::uint64_t server_now_ms)
	{
		// the server's offline branch sends both blocks empty: that is no play time to anchor to
		if (first.session.stats.empty() && first.lifetime.stats.empty())
		{
			return time_anchor{};
		}
		const auto played = [](const net::statistics_block& from)
		{
			const auto found = std::ranges::find(from.stats, static_cast<std::uint8_t>(stat::seconds_played),
			                                     &net::statistics_stat_entry::id);
			return found != from.stats.end() ? found->value : std::uint64_t{0};
		};
		return time_anchor{true, played(first.session), played(first.lifetime), server_now_ms};
	}

	const net::statistics_block& statistics_view::block() const
	{
		return m_mode_pick.selected() == mode_lifetime ? m_data.lifetime : m_data.session;
	}

	std::uint64_t statistics_view::stat_value(stat id) const
	{
		const auto wanted = static_cast<std::uint8_t>(id);
		for (const net::statistics_stat_entry& entry : block().stats)
		{
			if (entry.id == wanted)
			{
				return entry.value; // a zero is not sent: missing reads as 0 below
			}
		}
		return 0;
	}

	std::uint64_t statistics_view::seconds_played() const
	{
		if (!m_anchor.set)
		{
			return stat_value(stat::seconds_played);
		}
		const std::uint64_t base = m_mode_pick.selected() == mode_lifetime ? m_anchor.lifetime_seconds
		                                                                   : m_anchor.session_seconds;
		const std::uint64_t elapsed_ms = m_server_now_ms > m_anchor.at_ms ? m_server_now_ms - m_anchor.at_ms : 0;
		return base + elapsed_ms / milliseconds_per_second;
	}

	void statistics_view::measure(screen_context& ctx)
	{
		std::vector<std::string> modes;
		for (const char* key : mode_keys)
		{
			modes.push_back(lang::localized(key));
		}
		m_mode_pick.set_options(std::move(modes));
		m_mode_pick.set_selected(mode_session); // This session is the default
		m_mode_pick.set_widths(segment_widths::selected_wide);
		m_mode_pick.measure(ctx.dialog_font_label);

		std::vector<std::string> titles;
		for (const section_def& section : sections)
		{
			titles.push_back(lang::localized(section.title_key));
		}
		m_section_pick.set_options(std::move(titles));
		m_section_pick.set_visible_count(static_cast<int>(sections.size()));

		for (std::size_t i = 0; i < tile_count; ++i)
		{
			m_tile_captions[i] = lang::localized(tile_caption_keys[i]);
		}
		m_loading_line = lang::localized("statistics.loading");
		m_empty_line = lang::localized("statistics.empty");
		m_tile_height = stat_tile_height(ctx.dialog_font_label, ctx.dialog_font_bold, ctx.dialog_font_label);
		m_row_height = 2 * row_pad_y + ctx.dialog_font_label.get_line_height();
		m_bar_band = thin_bar_height + 2 * bar_rim_thickness + bar_air;
	}

	void statistics_view::refresh_tiles()
	{
		const std::uint64_t played = seconds_played();
		m_tiles_second = played;
		for (std::size_t i = 0; i < tile_count; ++i)
		{
			tile_text& tile = m_tiles[i];
			if (!m_have_data)
			{
				tile = tile_text{lang::localized("statistics.value_unknown"), {}};
				continue;
			}
			if (i == time_tile)
			{
				tile.value = duration_of(played);
				const std::uint64_t sessions = stat_value(stat::sessions);
				tile.sub = m_mode_pick.selected() != mode_lifetime ? lang::localized("statistics.sub.this_session")
				           : sessions == 1                          ? lang::localized("statistics.sub.session_one")
				                                                    : lang::format("statistics.sub.sessions",
				                                                                   {number_text(sessions)});
				continue;
			}
			const std::uint64_t value = stat_value(tile_stats[i]);
			tile.value = number_text(value);
			// the per-hour rate, derived here; hidden until some time has been played
			tile.sub = played == 0
			               ? std::string{}
			               : lang::format("statistics.sub.per_hour",
			                              {number_text(static_cast<std::uint64_t>(std::llround(
											  static_cast<double>(value) * seconds_per_hour_f /
											  static_cast<double>(played))))});
		}
	}

	void statistics_view::rebuild_rows(screen_context& ctx)
	{
		m_rows.clear();
		const section_def& section = sections[static_cast<std::size_t>(m_section_pick.selected())];
		m_rows_have_bars = section.bars;
		if (m_have_data)
		{
			for (const stat_def& def : section.stats)
			{
				const std::uint64_t value = stat_value(def.id);
				m_rows.push_back(row_text{.label = lang::localized(def.label_key), .value = number_text(value)});
			}
			for (const table_def& def : section.tables)
			{
				const auto wanted = static_cast<std::uint8_t>(def.id);
				const auto found = std::ranges::find(block().tables, wanted, &net::statistics_table_entry::table_id);
				const std::uint64_t live = def.current_map ? live_seconds() : 0;
				if ((found == block().tables.end() || found->rows.empty()) && live == 0)
				{
					continue;
				}
				std::vector<net::statistics_row> ordered;
				if (found != block().tables.end())
				{
					ordered = found->rows;
				}
				// highest first; the key keeps equal values in a steady order
				std::ranges::sort(ordered, [](const net::statistics_row& a, const net::statistics_row& b)
				                  { return a.value != b.value ? a.value > b.value : a.key < b.key; });
				if (live > 0)
				{
					// the current map row counts on after the sort, so the order holds until the next snapshot
					const auto current = std::ranges::find(ordered, m_current_map_id, &net::statistics_row::key);
					if (current != ordered.end())
					{
						current->value += live;
					}
					else
					{
						ordered.push_back(net::statistics_row{m_current_map_id, live});
					}
				}
				if (section.tables.size() > 1)
				{
					m_rows.push_back(row_text{.label = lang::localized(def.heading_key), .heading = true});
				}
				const double top =
					static_cast<double>(std::ranges::max_element(ordered, {}, &net::statistics_row::value)->value);
				for (const net::statistics_row& entry : ordered)
				{
					m_rows.push_back(row_text{
						.label = name_of(ctx.content, def.names, entry.key),
						.value = def.duration ? duration_of(entry.value) : number_text(entry.value),
						.fraction = top > 0.0 ? static_cast<double>(entry.value) / top : 0.0,
						.bar = section.bars});
				}
			}
		}
		// each row's place in the list, and the heading band's height
		const int heading_height = heading_metrics.gap_above + ctx.dialog_font_bold.get_line_height() +
		                           heading_metrics.rule_gap + section_rule_thickness + heading_below;
		int top = 0;
		for (row_text& row : m_rows)
		{
			row.top = top;
			row.height = row.heading ? heading_height : m_row_height + (row.bar ? m_bar_band : 0);
			top += row.height;
		}
		m_live_built = live_seconds();
		m_rows_dirty = false;
	}

	std::uint64_t statistics_view::live_seconds() const
	{
		if (m_current_map_id == 0 || m_snapshot_at_ms == 0 || m_server_now_ms <= m_snapshot_at_ms)
		{
			return 0;
		}
		return (m_server_now_ms - m_snapshot_at_ms) / milliseconds_per_second;
	}

	bool statistics_view::section_ticks_live() const
	{
		const section_def& section = sections[static_cast<std::size_t>(m_section_pick.selected())];
		return std::ranges::any_of(section.tables, [](const table_def& def) { return def.current_map; });
	}

	void statistics_view::layout(const rect& area, screen_context& ctx)
	{
		int y = area.y;
		m_mode_pick.set_bounds(rect{area.x, y, area.width, switch_height});
		y += switch_height + section_gap;
		const int tile_width = (area.width - tile_gap) / tile_columns;
		for (std::size_t i = 0; i < tile_count; ++i)
		{
			const int column = static_cast<int>(i) % tile_columns;
			const int row = static_cast<int>(i) / tile_columns;
			const int x = area.x + column * (tile_width + tile_gap);
			// the right column takes any odd pixel, so the pair spans the full width
			const int width = column == tile_columns - 1 ? area.x + area.width - x : tile_width;
			m_tile_boxes[i] = rect{x, y + row * (m_tile_height + tile_gap), width, m_tile_height};
		}
		y += (static_cast<int>(tile_count) / tile_columns) * (m_tile_height + tile_gap) + section_gap - tile_gap;
		m_section_pick.set_bounds(rect{area.x, y, area.width, dropdown_height});
		y += dropdown_height + section_gap;
		m_list_box = rect{area.x, y, area.width, std::max(0, area.y + area.height - y)};

		const std::uint64_t names = ctx.content.generation_of(
			{net::cache_resource::items, net::cache_resource::creatures, net::cache_resource::spells,
			 net::cache_resource::loc_item, net::cache_resource::loc_creature, net::cache_resource::loc_spell,
			 net::cache_resource::map_roster, net::cache_resource::loc_map});
		if (m_rows_dirty || names != m_names_generation || (section_ticks_live() && live_seconds() != m_live_built))
		{
			m_names_generation = names;
			rebuild_rows(ctx);
		}
		m_scroll.set_viewport(rect{m_list_box.x + pane_viewport_inset, m_list_box.y + pane_viewport_inset,
		                           m_list_box.width - 2 * pane_viewport_inset,
		                           m_list_box.height - 2 * pane_viewport_inset});
		const int content = m_rows.empty() ? 0 : m_rows.back().top + m_rows.back().height + 2 * list_pad_y;
		m_scroll.set_content_height(content);
		const rect view = m_scroll.content_rect();
		if (m_rows_have_bars && m_row_meter.stale(view.width))
		{
			// every bar shares x and width, so one measure serves them all (progress-bar.md)
			m_row_meter.set(view.width, measure_progress_bar(rect{row_pad_x, m_row_height, view.width - 2 * row_pad_x,
			                                                      m_bar_band - bar_air},
			                                                 progress_bar_size::thin));
		}
	}

	void statistics_view::draw_row(renderer& target, screen_context& ctx, const row_text& row, const rect& line)
	{
		if (row.heading)
		{
			draw_section_header(target, ctx.dialog_font_bold, row.label, line.x + row_pad_x,
			                    line.y + heading_metrics.gap_above, line.width - 2 * row_pad_x, heading_metrics,
			                    section_ink::shadowed);
			return;
		}
		const label_value_style style{.label_ink = ui_colors::sheet_stat_label, .value_ink = ui_colors::sheet_stat_value,
		                              .shadow = ui_colors::sheet_status_shadow};
		const rect text{line.x + row_pad_x, line.y, line.width - 2 * row_pad_x, m_row_height};
		m_line.draw(target, ctx.dialog_font_label, row.label, ctx.dialog_font_label, row.value, text,
		            text.x + text.width, style);
		if (row.bar)
		{
			draw_progress_bar(target, m_row_meter.on_row(line), row.fraction, mastery_bar_palette);
		}
	}

	void statistics_view::render(renderer& target, screen_context& ctx)
	{
		if (m_tiles_second != seconds_played())
		{
			refresh_tiles();
		}
		m_mode_pick.render(target, ctx.dialog_font_label);
		for (std::size_t i = 0; i < tile_count; ++i)
		{
			draw_stat_tile(target, m_tile_boxes[i], ctx.dialog_font_label, m_tile_captions[i], ctx.dialog_font_bold,
			               m_tiles[i].value, ctx.dialog_font_label, m_tiles[i].sub);
		}
		draw_pane_box(target, m_list_box, ui_colors::pane_fill_faint);
		if (!m_have_data)
		{
			draw_empty_notice(target, m_loading_paragraph, m_loading_line, ctx, m_list_box);
		}
		else if (m_rows.empty())
		{
			draw_empty_notice(target, m_empty_paragraph, m_empty_line, ctx, m_list_box);
		}
		else
		{
			m_scroll.begin(target);
			const rect view = m_scroll.content_rect();
			const int origin = view.y + list_pad_y - m_scroll.scroll_offset();
			const int view_bottom = m_scroll.viewport().y + m_scroll.viewport().height;
			for (const row_text& row : m_rows)
			{
				const rect line{view.x, origin + row.top, view.width, row.height};
				if (line.y + line.height >= m_scroll.viewport().y && line.y <= view_bottom)
				{
					draw_row(target, ctx, row, line);
				}
			}
			m_scroll.end(target, ctx.ui_widgets[ui_widgets::scrollbar]);
		}
		m_section_pick.render_closed(target, ctx.dialog_font_label);
	}

	void statistics_view::render_overlay(renderer& target, screen_context& ctx)
	{
		m_section_pick.render_popup(target, ctx.dialog_font_label);
	}

	void statistics_view::select_changed()
	{
		m_rows_dirty = true;
		m_tiles_second = never_taken;
		m_scroll.snap_to_top();
	}

	bool statistics_view::handle_event(const event& incoming, screen_context& /*ctx*/)
	{
		bool changed = false;
		// an open list gets first refusal (its rows and wheel)
		if (m_section_pick.is_open())
		{
			const bool consumed = m_section_pick.handle_event(incoming, changed);
			if (changed)
			{
				select_changed();
			}
			if (consumed)
			{
				return true;
			}
		}
		if (m_mode_pick.handle_event(incoming, changed))
		{
			if (changed)
			{
				select_changed();
			}
			return true;
		}
		if (!m_section_pick.is_open() && m_section_pick.handle_event(incoming, changed))
		{
			if (changed)
			{
				select_changed();
			}
			return true;
		}
		return is_mouse_event(incoming) && m_scroll.handle_event(incoming);
	}

	void statistics_view::update(double step_seconds)
	{
		m_scroll.update(step_seconds);
		m_mode_pick.update(step_seconds);
	}

	void statistics_view::cancel_press()
	{
		m_scroll.cancel_press();
	}

#ifdef DEF_CLAUDE_TESTING
	void statistics_view::agent_widgets(std::vector<agent_widget>& out)
	{
		for (std::size_t i = 0; i < m_mode_pick.options().size(); ++i)
		{
			add_widget_value(out, std::format("statistics_mode.{}", i), widget_kind::button, m_mode_pick.options()[i],
			                 m_mode_pick.segment_rect(i),
			                 std::string(checkbox_value(static_cast<int>(i) == m_mode_pick.selected())));
		}
		add_widget_value(out, "statistics_section", widget_kind::dropdown, m_section_pick.selected_text(),
		                 m_section_pick.bounds(), std::string(m_section_pick.selected_text()));
		agent_widget& pick = out.back();
		pick.options = m_section_pick.options();
		pick.selected = m_section_pick.selected();
		if (m_section_pick.is_open())
		{
			const auto [first, count] = m_section_pick.visible_option_span();
			pick.option_first = first;
			for (int i = first; i < first + count; ++i)
			{
				pick.option_rects.push_back(m_section_pick.option_bounds(static_cast<std::size_t>(i)));
			}
		}
		// each tile and each row in view, so a test reads what the player reads
		for (std::size_t i = 0; i < tile_count; ++i)
		{
			add_widget_value(out, std::format("statistics_tile.{}", i), widget_kind::list_item, m_tile_captions[i],
			                 m_tile_boxes[i], m_tiles[i].value + (m_tiles[i].sub.empty() ? "" : " | " + m_tiles[i].sub));
		}
		const rect view = m_scroll.content_rect();
		const int origin = view.y + list_pad_y - m_scroll.scroll_offset();
		for (std::size_t i = 0; i < m_rows.size(); ++i)
		{
			const row_text& row = m_rows[i];
			const rect line{view.x, origin + row.top, view.width, row.height};
			if (row.heading || line.y + line.height < view.y || line.y > view.y + view.height)
			{
				continue;
			}
			add_widget_value(out, std::format("statistics_row.{}", i), widget_kind::list_item, row.label, line, row.value);
		}
	}
#endif

} // namespace hb::client
