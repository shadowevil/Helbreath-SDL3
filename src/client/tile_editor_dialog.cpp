#include "tile_editor_dialog.h"

#ifdef DEF_CLAUDE_TESTING

#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_slots.h"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{

	namespace
	{
		constexpr int dropdown_h = 20;
		constexpr int max_coordinate = 9999; // a typed coordinate is clamped here, then checked against the map
		constexpr std::string_view reason_separator = ", ";

		// one template argument as text: a number in decimal, a string as itself
		std::string as_text(std::string_view value)
		{
			return std::string(value);
		}
		template <std::integral number>
		std::string as_text(number value)
		{
			return std::to_string(value);
		}

		// a lang.json template with its arguments (lang::format: a malformed translation never throws)
		template <typename... arguments>
		std::string formatted(std::string_view key, const arguments&... values)
		{
			return lang::format(key, {std::string_view(as_text(values))...});
		}

		int chebyshev(int ax, int ay, int bx, int by)
		{
			return std::max(std::abs(ax - bx), std::abs(ay - by));
		}
	} // namespace

	tile_editor_dialog::tile_editor_dialog()
		: closable_dialog(dialog_id::tile_editor, std::string(lang::get("tile_editor.title")), dialog_tier::normal)
	{
		set_size(placeholder_width, placeholder_height);
	}

	std::vector<std::string> tile_editor_dialog::tab_labels() const
	{
		return {std::string(lang::get("tile_editor.mode_teleports")), std::string(lang::get("tile_editor.mode_flags"))};
	}

	void tile_editor_dialog::configure(host wiring)
	{
		m_host = std::move(wiring);
		refresh();
	}

	void tile_editor_dialog::ensure_controls(screen_context& ctx)
	{
		if (m_x_box)
		{
			return;
		}
		m_x_box = std::make_unique<text_box>(rect{}, ctx.dialog_font_regular, false, coordinate_digits);
		m_y_box = std::make_unique<text_box>(rect{}, ctx.dialog_font_regular, false, coordinate_digits);
		m_x_box->set_digits_only(true);
		m_y_box->set_digits_only(true);
	}

	bool tile_editor_dialog::table_ready() const
	{
		return m_host.table != nullptr && m_host.table->received && m_host.overrides != nullptr &&
		       m_host.map_name != nullptr;
	}

	const effective_teleport* tile_editor_dialog::teleport_at(int x, int y) const
	{
		const auto found = std::ranges::find_if(m_effective, [&](const effective_teleport& teleport)
		                                        { return teleport.x == x && teleport.y == y; });
		return found != m_effective.end() ? &*found : nullptr;
	}

	std::string tile_editor_dialog::map_label(std::uint32_t map_id) const
	{
		const auto* found = m_host.table != nullptr ? m_host.table->find_map(map_id) : nullptr;
		return found != nullptr ? found->name : std::to_string(map_id);
	}

	std::string tile_editor_dialog::destination_text(const effective_teleport& teleport) const
	{
		const std::string map = map_label(teleport.dest_map_id);
		if (teleport.dest_x == hb::shared::net::debug_teleport_spawn_coord ||
		    teleport.dest_y == hb::shared::net::debug_teleport_spawn_coord)
		{
			return formatted("teleport_editor.leads_to_spawn", map);
		}
		return formatted("teleport_editor.leads_to", map, teleport.dest_x, teleport.dest_y);
	}

	teleport_destination tile_editor_dialog::destination_of(const effective_teleport& teleport) const
	{
		teleport_destination dest;
		dest.map_name = map_label(teleport.dest_map_id);
		dest.map_id = teleport.dest_map_id;
		dest.x = teleport.dest_x;
		dest.y = teleport.dest_y;
		return dest;
	}

	std::optional<teleport_destination> tile_editor_dialog::server_destination_at(int x, int y) const
	{
		if (m_host.table == nullptr)
		{
			return std::nullopt;
		}
		const auto row = std::ranges::find_if(m_host.table->rows, [&](const hb::shared::net::debug_teleport_row& entry)
		                                       { return entry.x == x && entry.y == y; });
		if (row == m_host.table->rows.end())
		{
			return std::nullopt;
		}
		return destination_of({row->x, row->y, row->dest_map_id, row->dest_x, row->dest_y});
	}

	void tile_editor_dialog::deactivate_boxes()
	{
		if (m_x_box)
		{
			m_x_box->set_active(false);
			m_y_box->set_active(false);
		}
	}

	void tile_editor_dialog::rebuild_suggestions()
	{
		m_suggestions.clear();
		if (m_pick.has_value())
		{
			for (const effective_teleport& teleport : m_effective)
			{
				if (teleport.x == m_pick->first && teleport.y == m_pick->second)
				{
					continue;
				}
				if (chebyshev(teleport.x, teleport.y, m_pick->first, m_pick->second) > suggestion_radius)
				{
					continue;
				}
				teleport_destination dest = destination_of(teleport);
				const bool known = std::ranges::any_of(m_suggestions, [&](const teleport_destination& other)
				                                       { return other.map_id == dest.map_id && other.x == dest.x &&
				                                                other.y == dest.y; });
				if (!known)
				{
					m_suggestions.push_back(std::move(dest));
				}
			}
		}
		std::vector<std::string> options;
		options.emplace_back(lang::get(m_suggestions.empty() ? "tile_editor.no_suggestions"
		                                                     : "tile_editor.suggestion_prompt"));
		for (const teleport_destination& dest : m_suggestions)
		{
			effective_teleport as_teleport{0, 0, dest.map_id, dest.x, dest.y};
			options.push_back(destination_text(as_teleport));
		}
		m_suggestion_list.set_options(std::move(options));
		m_suggestion_list.set_selected(prompt_index);
	}

	void tile_editor_dialog::rebuild_map_options()
	{
		std::vector<std::string> names;
		int selected = 0;
		if (m_host.table != nullptr)
		{
			const int previous = m_map_list.selected();
			for (const auto& entry : m_host.table->maps)
			{
				names.push_back(entry.name);
			}
			selected = names.empty() ? 0 : std::clamp(previous, 0, static_cast<int>(names.size()) - 1);
		}
		m_map_list.set_options(std::move(names));
		m_map_list.set_selected(selected);
	}

	void tile_editor_dialog::update_range_text()
	{
		const auto* chosen = (m_host.table != nullptr && m_map_list.selected() >= 0 &&
		                      m_map_list.selected() < static_cast<int>(m_host.table->maps.size()))
		                         ? &m_host.table->maps[static_cast<std::size_t>(m_map_list.selected())]
		                         : nullptr;
		m_range_text = chosen != nullptr ? formatted("teleport_editor.range", chosen->width, chosen->height)
		                                 : std::string{};
	}

	void tile_editor_dialog::fill_fields(const teleport_destination& dest)
	{
		if (!m_x_box || m_host.table == nullptr)
		{
			return;
		}
		const auto& maps = m_host.table->maps;
		const auto found = std::ranges::find(maps, dest.map_id, &hb::shared::net::debug_map_entry::map_id);
		if (found != maps.end())
		{
			m_map_list.set_selected(static_cast<int>(found - maps.begin()));
		}
		m_spawn.set_value(dest.to_spawn());
		m_x_box->set_value(dest.to_spawn() ? std::string{} : std::to_string(dest.x));
		m_y_box->set_value(dest.to_spawn() ? std::string{} : std::to_string(dest.y));
		update_range_text();
	}

	void tile_editor_dialog::prefill_fields()
	{
		const effective_teleport* here = m_pick.has_value() ? teleport_at(m_pick->first, m_pick->second) : nullptr;
		if (here != nullptr)
		{
			fill_fields(destination_of(*here));
			return;
		}
		// not a teleport: start on this map with empty coordinates
		m_spawn.set_value(false);
		m_x_box->set_value({});
		m_y_box->set_value({});
		const auto& maps = m_host.table->maps;
		const auto mine = std::ranges::find_if(maps, [&](const hb::shared::net::debug_map_entry& entry)
		                                       { return entry.name == *m_host.map_name; });
		if (mine != maps.end())
		{
			m_map_list.set_selected(static_cast<int>(mine - maps.begin()));
		}
		update_range_text();
	}

	void tile_editor_dialog::describe_blocked_tile()
	{
		m_note_text.clear();
		m_info_text.clear();
		if (!m_pick.has_value() || !m_host.block_report || m_host.overrides == nullptr || m_host.map_name == nullptr)
		{
			return;
		}
		const tile_block_report report = m_host.block_report(m_pick->first, m_pick->second);
		const bool override_blocks = report.forced_on; // only an override in force counts; a stale entry is a no-op
		const bool override_opens = report.forced_off;
		std::string reasons;
		const auto add_reason = [&](std::string_view key)
		{
			if (!reasons.empty())
			{
				reasons += reason_separator;
			}
			reasons += lang::get(key);
		};
		if (report.terrain_blocked && !override_blocks)
		{
			add_reason("tile_editor.reason_map");
		}
		if (report.terrain_blocked && override_blocks)
		{
			add_reason("tile_editor.reason_override");
		}
		if (report.object_blocked)
		{
			add_reason("tile_editor.reason_object");
			m_note_text = std::string(lang::get("tile_editor.object_refused"));
		}
		if (reasons.empty())
		{
			m_info_text = std::string(lang::get(override_opens ? "tile_editor.open_by_override" : "tile_editor.not_blocked"));
			return;
		}
		m_info_text = formatted("tile_editor.blocked_by", reasons);
	}

	void tile_editor_dialog::refresh()
	{
		m_effective.clear();
		const bool have_map = m_host.table != nullptr && m_host.map_name != nullptr && m_host.overrides != nullptr;
		if (have_map && m_host.table->received)
		{
			m_effective = effective_teleports(*m_host.table, *m_host.overrides, *m_host.map_name);
		}
		const std::string map = m_host.map_name != nullptr ? *m_host.map_name : std::string{};
		const std::uint32_t map_id = m_host.table != nullptr ? m_host.table->map_id : 0;
		m_heading = formatted("teleport_editor.map", map, map_id);

		const effective_teleport* here = m_pick.has_value() ? teleport_at(m_pick->first, m_pick->second) : nullptr;
		if (m_pick.has_value())
		{
			m_pick_text = formatted("teleport_editor.tile", m_pick->first, m_pick->second);
		}
		else
		{
			m_pick_text = std::string(lang::get("teleport_editor.no_tile"));
		}

		rebuild_map_options();
		if (m_prefill_pending && table_ready() && m_x_box)
		{
			prefill_fields();
			m_prefill_pending = false;
		}
		rebuild_suggestions();
		update_range_text();

		m_note_text.clear();
		if (have_map && !m_host.table->received)
		{
			m_info_text = std::string(lang::get("teleport_editor.waiting"));
		}
		else if (flags_mode())
		{
			describe_blocked_tile();
		}
		else if (m_move_pending)
		{
			m_info_text = std::string(lang::get("teleport_editor.move_prompt"));
		}
		else if (here != nullptr)
		{
			m_info_text = destination_text(*here);
		}
		else if (m_pick.has_value())
		{
			m_info_text = std::string(lang::get("teleport_editor.not_teleport"));
		}
		else
		{
			m_info_text.clear();
		}
		refresh_buttons();
	}

	void tile_editor_dialog::refresh_buttons()
	{
		const bool ready = table_ready() && m_pick.has_value();
		const bool is_teleport = ready && teleport_at(m_pick->first, m_pick->second) != nullptr;
		m_move.set_enabled(is_teleport);
		m_remove.set_enabled(is_teleport && !m_move_pending);
		m_add.set_enabled(ready && !is_teleport && !m_move_pending);
		m_edit.set_enabled(is_teleport && !m_move_pending);
		tile_block_report report;
		if (ready && m_host.block_report)
		{
			report = m_host.block_report(m_pick->first, m_pick->second);
		}
		m_block_add.set_enabled(ready && !report.terrain_blocked && !report.object_blocked);
		m_block_remove.set_enabled(ready && report.terrain_blocked && !report.object_blocked);
		m_no_damage.set_enabled(ready && static_cast<bool>(m_host.flag_report));
		m_farm.set_enabled(ready && static_cast<bool>(m_host.flag_report));
		if (ready && m_host.flag_report)
		{
			const tile_flag_report flags = m_host.flag_report(m_pick->first, m_pick->second);
			m_no_damage.set_value(flags.no_damage);
			m_farm.set_value(flags.farm);
		}
		else
		{
			m_no_damage.set_value(false);
			m_farm.set_value(false);
		}
		m_clear.set_enabled(m_host.overrides != nullptr && !m_host.overrides->empty());
	}

	void tile_editor_dialog::say(std::string_view lang_key)
	{
		m_status = std::string(lang::get(lang_key));
	}

	void tile_editor_dialog::switch_mode()
	{
		m_move_pending = false;
		m_status.clear();
		m_suggestion_list.close();
		m_map_list.close();
		deactivate_boxes();
		refresh();
	}

	void tile_editor_dialog::sync_mode()
	{
		if (m_shown_mode == active_page())
		{
			return;
		}
		m_shown_mode = active_page();
		switch_mode();
	}

	bool tile_editor_dialog::read_destination(teleport_destination& out)
	{
		const int map_index = m_map_list.selected();
		if (m_host.table == nullptr || map_index < 0 || map_index >= static_cast<int>(m_host.table->maps.size()))
		{
			say("teleport_editor.no_map");
			return false;
		}
		const auto& map = m_host.table->maps[static_cast<std::size_t>(map_index)];
		out.map_name = map.name;
		out.map_id = map.map_id;
		if (m_spawn.value())
		{
			out.x = hb::shared::net::debug_teleport_spawn_coord;
			out.y = hb::shared::net::debug_teleport_spawn_coord;
			return true;
		}
		if (m_x_box->get_value().empty() || m_y_box->get_value().empty())
		{
			m_status = formatted("teleport_editor.bad_coordinate", map.width, map.height);
			return false;
		}
		out.x = m_x_box->number_value(0, max_coordinate);
		out.y = m_y_box->number_value(0, max_coordinate);
		if (out.x >= static_cast<int>(map.width) || out.y >= static_cast<int>(map.height))
		{
			m_status = formatted("teleport_editor.bad_coordinate", map.width, map.height);
			return false;
		}
		return true;
	}

	void tile_editor_dialog::persist_and_apply()
	{
		std::string error;
		if (m_host.overrides->save(error))
		{
			say("teleport_editor.saved");
		}
		else
		{
			m_status = formatted("teleport_editor.save_failed", error);
		}
		if (m_host.on_changed)
		{
			m_host.on_changed();
		}
		refresh();
	}

	void tile_editor_dialog::do_add()
	{
		teleport_destination dest;
		if (!m_pick.has_value() || m_host.overrides == nullptr || !read_destination(dest))
		{
			return;
		}
		m_host.overrides->record_add(*m_host.map_name, m_host.table->map_id, m_pick->first, m_pick->second,
		                             std::move(dest));
		persist_and_apply();
	}

	void tile_editor_dialog::do_edit()
	{
		teleport_destination dest;
		const effective_teleport* here = m_pick.has_value() ? teleport_at(m_pick->first, m_pick->second) : nullptr;
		if (here == nullptr || m_host.overrides == nullptr || !read_destination(dest))
		{
			return;
		}
		// an add on the same tile: it replaces the server's destination, or updates the override's own in place
		m_host.overrides->record_add(*m_host.map_name, m_host.table->map_id, here->x, here->y, std::move(dest));
		persist_and_apply();
	}

	void tile_editor_dialog::do_remove()
	{
		const effective_teleport* here = m_pick.has_value() ? teleport_at(m_pick->first, m_pick->second) : nullptr;
		if (here == nullptr || m_host.overrides == nullptr)
		{
			return;
		}
		const std::optional<teleport_destination> original = server_destination_at(here->x, here->y);
		m_host.overrides->record_remove(*m_host.map_name, m_host.table->map_id, here->x, here->y,
		                                original.has_value() ? original : destination_of(*here), original.has_value());
		persist_and_apply();
	}

	void tile_editor_dialog::do_move_button()
	{
		m_move_pending = !m_move_pending; // a second press cancels
		m_status.clear();
		refresh();
	}

	void tile_editor_dialog::do_block_add()
	{
		if (!m_pick.has_value() || !table_ready() || !m_host.block_report)
		{
			return;
		}
		const tile_block_report report = m_host.block_report(m_pick->first, m_pick->second);
		if (report.object_blocked)
		{
			say("tile_editor.object_refused");
			return;
		}
		if (report.terrain_blocked)
		{
			return;
		}
		m_host.overrides->record_block(*m_host.map_name, m_host.table->map_id, m_pick->first, m_pick->second,
		                               report.forced_off);
		persist_and_apply();
	}

	void tile_editor_dialog::do_block_remove()
	{
		if (!m_pick.has_value() || !table_ready() || !m_host.block_report)
		{
			return;
		}
		const tile_block_report report = m_host.block_report(m_pick->first, m_pick->second);
		if (report.object_blocked)
		{
			say("tile_editor.object_refused");
			return;
		}
		if (!report.terrain_blocked)
		{
			return;
		}
		m_host.overrides->record_unblock(*m_host.map_name, m_host.table->map_id, m_pick->first, m_pick->second,
		                                 report.forced_on);
		persist_and_apply();
	}

	void tile_editor_dialog::do_flag_toggle(hb::shared::game::tile_flag flag, bool want_on)
	{
		if (!m_pick.has_value() || !table_ready() || !m_host.flag_report)
		{
			return;
		}
		const tile_flag_report report = m_host.flag_report(m_pick->first, m_pick->second);
		const bool server_has = flag == hb::shared::game::tile_flag::farm ? report.server_farm : report.server_no_damage;
		m_host.overrides->record_flag(*m_host.map_name, m_host.table->map_id, m_pick->first, m_pick->second, flag, want_on,
		                              server_has);
		persist_and_apply();
	}

	void tile_editor_dialog::do_clear()
	{
		if (m_host.on_clear_request)
		{
			m_host.on_clear_request();
		}
	}

	void tile_editor_dialog::finish_move(int x, int y)
	{
		const effective_teleport* source = m_pick.has_value() ? teleport_at(m_pick->first, m_pick->second) : nullptr;
		if (source == nullptr)
		{
			m_move_pending = false;
			refresh();
			return;
		}
		if (teleport_at(x, y) != nullptr)
		{
			say("teleport_editor.tile_taken"); // the move stays pending: click another tile
			return;
		}
		const effective_teleport origin = *source;
		teleport_destination dest;
		if (!read_destination(dest))
		{
			return;
		}
		const std::optional<teleport_destination> original = server_destination_at(origin.x, origin.y);
		m_host.overrides->record_remove(*m_host.map_name, m_host.table->map_id, origin.x, origin.y,
		                                original.has_value() ? original : destination_of(origin), original.has_value());
		m_host.overrides->record_add(*m_host.map_name, m_host.table->map_id, x, y, std::move(dest));
		m_move_pending = false;
		m_pick = std::make_pair(x, y);
		persist_and_apply();
	}

	void tile_editor_dialog::clear_pick()
	{
		m_pick.reset();
		m_move_pending = false;
		m_prefill_pending = true;
		m_status.clear();
		refresh();
	}

	void tile_editor_dialog::pick_tile(int x, int y)
	{
		if (!table_ready())
		{
			refresh();
			return;
		}
		if (m_move_pending && !flags_mode())
		{
			finish_move(x, y);
			return;
		}
		m_pick = std::make_pair(x, y);
		m_prefill_pending = true;
		m_status.clear();
		refresh();
	}

	int tile_editor_dialog::place_rows(const rect& area, screen_context& ctx)
	{
		const int label_h = ctx.dialog_font_label.get_line_height();
		const int button_h = m_add.frame_size().height;
		const int field_x = area.x + pad;
		const int field_w = area.width - 2 * pad;
		int y = area.y + pad;
		m_heading_line = rect{area.x, y, area.width, label_h};
		y += label_h + line_gap;
		m_pick_line = rect{area.x, y, area.width, label_h};
		y += label_h + line_gap;
		m_info_line = rect{area.x, y, area.width, label_h};
		y += label_h + line_gap;

		// the two modes share the action row's place
		std::array<kit_button*, 2> teleport_actions{&m_move, &m_remove};
		kit_button::place_centred_row(std::span<kit_button* const>(teleport_actions), area, y, kit_button::pair_gap);
		std::array<kit_button*, 2> blocked_actions{&m_block_add, &m_block_remove};
		kit_button::place_centred_row(std::span<kit_button* const>(blocked_actions), area, y, kit_button::pair_gap);
		y += button_h + line_gap;
		std::array<kit_button*, 2> destination_actions{&m_add, &m_edit};
		kit_button::place_centred_row(std::span<kit_button* const>(destination_actions), area, y, kit_button::pair_gap);
		y += button_h + line_gap;

		// the Tile flags tab seats its two toggles where the destination fields sit on the Teleports tab
		m_no_damage.set_bounds(rect{field_x, y, field_w, row_h});
		m_farm.set_bounds(rect{field_x, y + row_h + line_gap, field_w, row_h});
		y += label_h + line_gap; // the suggestions label, drawn above its list
		m_suggestion_list.set_bounds(rect{field_x, y, field_w, dropdown_h});
		y += row_h + line_gap;
		y += label_h + line_gap; // the destination label, drawn above its list
		m_map_list.set_bounds(rect{field_x, y, field_w, dropdown_h});
		y += row_h + line_gap;

		int x = field_x;
		m_x_label = rect{x, y, coordinate_label_w, row_h};
		x += coordinate_label_w;
		ensure_controls(ctx);
		m_x_box->set_bounds(rect{x, y, coordinate_box_w, row_h});
		x += coordinate_box_w + pad;
		m_y_label = rect{x, y, coordinate_label_w, row_h};
		x += coordinate_label_w;
		m_y_box->set_bounds(rect{x, y, coordinate_box_w, row_h});
		x += coordinate_box_w + pad;
		m_spawn.set_bounds(rect{x, y, area.x + area.width - pad - x, row_h});
		y += row_h + line_gap;

		m_range_line = rect{area.x, y, area.width, label_h};
		y += label_h + line_gap;
		m_status_line = rect{area.x, y, area.width, label_h};
		y += label_h + line_gap;

		std::array<kit_button*, 2> footer{&m_clear, &m_close};
		kit_button::place_centred_row(std::span<kit_button* const>(footer), area, y, kit_button::pair_gap);
		return y + button_h + pad;
	}

	void tile_editor_dialog::on_open(screen_context& ctx)
	{
		ensure_controls(ctx);
		m_content_h = place_rows(rect{0, 0, content_w, 0}, ctx);
		set_content_size(content_w, m_content_h, ctx);
		m_prefill_pending = true;
		refresh();
	}

	void tile_editor_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		sync_mode();
		if (m_x_box)
		{
			m_x_box->update(step_seconds);
			m_y_box->update(step_seconds);
		}
	}

	bool tile_editor_dialog::page_is_capturing() const
	{
		return (m_x_box && m_x_box->is_active()) || (m_y_box && m_y_box->is_active());
	}

	bool tile_editor_dialog::page_has_open_popup(int /*page*/) const
	{
		return m_suggestion_list.is_open() || m_map_list.is_open();
	}

	int tile_editor_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h;
	}

	void tile_editor_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		place_rows(area, ctx);
	}

	void tile_editor_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;
		const bool flags = flags_mode();

		label.draw_text_centered(target, m_heading, area.x, area.width, m_heading_line.y, ui_colors::panel_hint);
		label.draw_text_centered(target, m_pick_text, area.x, area.width, m_pick_line.y, ui_colors::panel_body);
		label.draw_text_centered(target, m_info_text, area.x, area.width, m_info_line.y, ui_colors::panel_hint);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		if (flags)
		{
			label.draw_text_centered(target, m_note_text, area.x, area.width, m_range_line.y, ui_colors::panel_hint);
			m_no_damage.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body,
			                   lang::get("tile_editor.flag_no_damage"));
			m_farm.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body, lang::get("tile_editor.flag_farm"));
			m_block_add.render(target, buttons, ctx.dialog_button_faces(), lang::get("tile_editor.block_add"));
			m_block_remove.render(target, buttons, ctx.dialog_button_faces(), lang::get("tile_editor.block_remove"));
		}
		else
		{
			draw_field_label_above(target, body, lang::get("tile_editor.suggestions"), m_suggestion_list.bounds());
			m_suggestion_list.render_closed(target, label);
			draw_field_label_above(target, body, lang::get("teleport_editor.destination"), m_map_list.bounds());
			m_map_list.render_closed(target, label);
			draw_field_label(target, body, lang::get("teleport_editor.x"), m_x_box->bounds(), m_x_label.x);
			draw_field_label(target, body, lang::get("teleport_editor.y"), m_y_box->bounds(), m_y_label.x);
			m_x_box->render(target);
			m_y_box->render(target);
			m_spawn.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body,
			               lang::get("teleport_editor.map_spawn"));
			label.draw_text_centered(target, m_range_text, area.x, area.width, m_range_line.y, ui_colors::panel_hint);
			m_move.render(target, buttons, ctx.dialog_button_faces(),
			              lang::get(m_move_pending ? "teleport_editor.cancel_move" : "teleport_editor.move"));
			m_remove.render(target, buttons, ctx.dialog_button_faces(), lang::get("teleport_editor.remove"));
			m_add.render(target, buttons, ctx.dialog_button_faces(), lang::get("teleport_editor.add"));
			m_edit.render(target, buttons, ctx.dialog_button_faces(), lang::get("tile_editor.edit_destination"));
		}
		label.draw_text_centered(target, m_status, area.x, area.width, m_status_line.y, ui_colors::panel_hint);
		m_clear.render(target, buttons, ctx.dialog_button_faces(), lang::get("teleport_editor.clear"));
		m_close.render(target, buttons, ctx.dialog_button_faces(), lang::get("teleport_editor.close"));
	}

	void tile_editor_dialog::render_page_overlay(renderer& target, int /*page*/, screen_context& ctx)
	{
		if (!flags_mode())
		{
			m_suggestion_list.render_popup(target, ctx.dialog_font_label);
			m_map_list.render_popup(target, ctx.dialog_font_label);
		}
	}

	bool tile_editor_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		ensure_controls(ctx);

		sync_mode();
		// the open lists come first: their popups overlap the rows below
		bool changed = false;
		const bool flags = flags_mode();
		if (!flags && m_suggestion_list.handle_event(incoming, changed))
		{
			if (m_suggestion_list.is_open())
			{
				m_map_list.close();
			}
			const int chosen = m_suggestion_list.selected() - 1;
			if (changed && chosen >= 0 && chosen < static_cast<int>(m_suggestions.size()))
			{
				fill_fields(m_suggestions[static_cast<std::size_t>(chosen)]); // the fields stay editable
				m_status.clear();
			}
			return true;
		}
		if (!flags && m_map_list.handle_event(incoming, changed))
		{
			if (m_map_list.is_open())
			{
				m_suggestion_list.close();
			}
			if (changed)
			{
				update_range_text();
			}
			return true;
		}

		bool activated = false;
		const auto press = [&](kit_button& button, void (tile_editor_dialog::*action)())
		{
			if (!button.handle_event(incoming, ctx.audio, activated))
			{
				return false;
			}
			deactivate_boxes(); // a button press ends keyboard capture
			if (activated)
			{
				(this->*action)();
			}
			return true;
		};
		const bool mode_pressed =
			flags ? (press(m_block_add, &tile_editor_dialog::do_block_add) ||
			           press(m_block_remove, &tile_editor_dialog::do_block_remove))
			        : (press(m_move, &tile_editor_dialog::do_move_button) || press(m_remove, &tile_editor_dialog::do_remove) ||
			           press(m_add, &tile_editor_dialog::do_add) || press(m_edit, &tile_editor_dialog::do_edit));
		if (mode_pressed || press(m_clear, &tile_editor_dialog::do_clear) ||
		    press(m_close, &tile_editor_dialog::request_close))
		{
			return true;
		}

		if (flags)
		{
			bool toggled = false;
			if (m_no_damage.handle_event(incoming, toggled))
			{
				if (toggled)
				{
					do_flag_toggle(hb::shared::game::tile_flag::no_damage, m_no_damage.value());
				}
				return true;
			}
			if (m_farm.handle_event(incoming, toggled))
			{
				if (toggled)
				{
					do_flag_toggle(hb::shared::game::tile_flag::farm, m_farm.value());
				}
				return true;
			}
		}
		else
		{
			if (m_spawn.handle_event(incoming, changed))
			{
				return true;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				const bool in_x = m_x_box->contains(incoming.x, incoming.y);
				const bool in_y = m_y_box->contains(incoming.x, incoming.y);
				m_x_box->set_active(in_x);
				m_y_box->set_active(in_y);
				if (in_x || in_y)
				{
					m_spawn.set_value(false); // typing a coordinate leaves the map spawn point
					(in_x ? *m_x_box : *m_y_box).begin_mouse_selection(incoming.x);
					return true;
				}
			}
			for (text_box* box : {m_x_box.get(), m_y_box.get()})
			{
				if (box->is_active())
				{
					box->handle_event(incoming);
					return is_mouse_event(incoming) || incoming.type == event_type::key_down ||
					       incoming.type == event_type::key_up || incoming.type == event_type::text_input;
				}
			}
		}
		return false;
	}

	void tile_editor_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		ensure_controls(ctx);
		if (flags_mode())
		{
			add_widget_value(out, "no_damage", widget_kind::checkbox, lang::get("tile_editor.flag_no_damage"),
			                 m_no_damage.bounds(), std::string(checkbox_value(m_no_damage.value())));
			add_widget_value(out, "farm", widget_kind::checkbox, lang::get("tile_editor.flag_farm"), m_farm.bounds(),
			                 std::string(checkbox_value(m_farm.value())));
			add_widget(out, "block_add", widget_kind::button, lang::get("tile_editor.block_add"), m_block_add.bounds(),
			           m_block_add.enabled());
			add_widget(out, "block_remove", widget_kind::button, lang::get("tile_editor.block_remove"),
			           m_block_remove.bounds(), m_block_remove.enabled());
		}
		else
		{
			add_widget(out, "move", widget_kind::button,
			           lang::get(m_move_pending ? "teleport_editor.cancel_move" : "teleport_editor.move"), m_move.bounds(),
			           m_move.enabled());
			add_widget(out, "remove", widget_kind::button, lang::get("teleport_editor.remove"), m_remove.bounds(),
			           m_remove.enabled());
			add_widget(out, "add", widget_kind::button, lang::get("teleport_editor.add"), m_add.bounds(), m_add.enabled());
			add_widget(out, "edit", widget_kind::button, lang::get("tile_editor.edit_destination"), m_edit.bounds(),
			           m_edit.enabled());
			add_widget_value(out, "suggestions", widget_kind::dropdown, lang::get("tile_editor.suggestions"),
			                 m_suggestion_list.bounds(), std::string(m_suggestion_list.selected_text()));
			add_widget_value(out, "map", widget_kind::dropdown, lang::get("teleport_editor.destination"),
			                 m_map_list.bounds(), std::string(m_map_list.selected_text()));
			add_widget_value(out, "x", widget_kind::text_field, lang::get("teleport_editor.x"), m_x_box->bounds(),
			                 m_x_box->get_value());
			add_widget_value(out, "y", widget_kind::text_field, lang::get("teleport_editor.y"), m_y_box->bounds(),
			                 m_y_box->get_value());
			add_widget_value(out, "spawn", widget_kind::checkbox, lang::get("teleport_editor.map_spawn"),
			                 m_spawn.bounds(), std::string(checkbox_value(m_spawn.value())));
		}
		add_widget(out, "clear", widget_kind::button, lang::get("teleport_editor.clear"), m_clear.bounds(),
		           m_clear.enabled());
		add_widget(out, "done", widget_kind::button, lang::get("teleport_editor.close"), m_close.bounds());
	}

	void tile_editor_dialog::cancel_page_press()
	{
		m_move.cancel_press();
		m_remove.cancel_press();
		m_add.cancel_press();
		m_edit.cancel_press();
		m_block_add.cancel_press();
		m_block_remove.cancel_press();
		m_clear.cancel_press();
		m_close.cancel_press();
		m_spawn.cancel_press();
		m_no_damage.cancel_press();
		m_farm.cancel_press();
		if (m_x_box)
		{
			m_x_box->cancel_press();
			m_y_box->cancel_press();
		}
	}

} // namespace hb::client

#endif
