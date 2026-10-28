#include "in_game_screen.h"

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_cache.h"
#include "lang.h"
#include "shared/game/tile_flags.h"
#include "shared/util/log.h"
#include "tile_editor_dialog.h"
#include "world_colors.h"
#include "yes_no_dialog.h"

#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>

// HB-0753 / HB-0754: the in-game tile editor's glue - the streamed teleport tiles and the blocked grid with the
// client-side overrides laid on, the table request, the world pick and the clear confirm. The dialog itself is
// tile_editor_dialog and the override model tile_overrides. Members declared in in_game_screen.h.
namespace hb::client
{

	namespace game = hb::shared::game;

	namespace
	{
		constexpr int blocked_outline_inset = 2; // px: a blocked edit's outline sits inside a teleport's
	} // namespace

	void in_game_screen::note_streamed_teleport(int x, int y, bool present)
	{
		if (present)
		{
			m_teleport_streamed.insert(pack_tile(x, y));
		}
		else
		{
			m_teleport_streamed.erase(pack_tile(x, y));
		}
		refresh_teleport_tile(x, y);
	}

	void in_game_screen::refresh_teleport_tile(int x, int y)
	{
		const std::uint32_t key = pack_tile(x, y);
		const bool streamed = m_teleport_streamed.contains(key);
		const bool present = (streamed && !m_tile_overrides.is_removed(m_map_name, x, y)) ||
		                     m_tile_overrides.added_at(m_map_name, x, y) != nullptr;
		if (present == m_teleport_tiles.contains(key))
		{
			return;
		}
		if (present)
		{
			m_teleport_tiles.insert(key);
		}
		else
		{
			m_teleport_tiles.erase(key);
		}
		m_teleport_smoke.invalidate();
		note_path_tile_changed(x, y);
	}

	void in_game_screen::rebuild_teleport_tiles()
	{
		std::unordered_set<std::uint32_t> next;
		for (const std::uint32_t key : m_teleport_streamed)
		{
			const int x = static_cast<int>(key >> tile_key_y_bits);
			const int y = static_cast<int>(key & tile_key_y_mask);
			if (!m_tile_overrides.is_removed(m_map_name, x, y))
			{
				next.insert(key);
			}
		}
		for (const teleport_override_op* add : m_tile_overrides.added_on(m_map_name))
		{
			next.insert(pack_tile(add->x, add->y));
		}
		// the pathfinder learns every tile that flipped
		for (const std::uint32_t key : m_teleport_tiles)
		{
			if (!next.contains(key))
			{
				note_path_tile_changed(static_cast<int>(key >> tile_key_y_bits), static_cast<int>(key & tile_key_y_mask));
			}
		}
		for (const std::uint32_t key : next)
		{
			if (!m_teleport_tiles.contains(key))
			{
				note_path_tile_changed(static_cast<int>(key >> tile_key_y_bits), static_cast<int>(key & tile_key_y_mask));
			}
		}
		m_teleport_tiles = std::move(next);
		m_teleport_smoke.invalidate();
	}

	void in_game_screen::reset_teleport_tiles()
	{
		m_teleport_streamed.clear();
		m_teleport_tiles.clear();
		for (const teleport_override_op* add : m_tile_overrides.added_on(m_map_name))
		{
			m_teleport_tiles.insert(pack_tile(add->x, add->y));
		}
		m_teleport_smoke.invalidate();
	}

	void in_game_screen::apply_tile_overrides()
	{
		rebuild_teleport_tiles();
		apply_blocked_overrides(false);
		apply_server_tile_flags(); // refills the plane from the server's rows, then lays the flag overrides on it
	}

	void in_game_screen::apply_flag_overrides()
	{
		for (const flag_override_op& op : m_tile_overrides.flag_ops())
		{
			if (op.map_name != m_map_name)
			{
				continue;
			}
			if (!m_map.in_bounds(op.x, op.y))
			{
				hb::log::warning("tile overrides: flag ({},{}) is off the map {}; the entry is skipped", op.x, op.y,
				                 op.map_name);
				continue;
			}
			if (op.what == flag_override_op::kind::add)
			{
				game::set_tile_flag(m_map, op.x, op.y, op.flag);
			}
			else
			{
				game::clear_tile_flag(m_map, op.x, op.y, op.flag);
			}
		}
	}

	tile_flag_report in_game_screen::tile_flag_state(int x, int y) const
	{
		tile_flag_report report;
		if (!m_map.in_bounds(x, y))
		{
			return report;
		}
		report.no_damage = game::has_tile_flag(m_map, x, y, game::tile_flag::no_damage);
		report.farm = game::has_tile_flag(m_map, x, y, game::tile_flag::farm);
		if (m_map_id != 0)
		{
			for (const hb::shared::net::map_tile_flag_cache_row& row : m_context.content.map_tile_flags_of(m_map_id))
			{
				if (row.x != x || row.y != y)
				{
					continue;
				}
				report.server_no_damage = report.server_no_damage || row.flag_id == static_cast<std::uint8_t>(game::tile_flag::no_damage);
				report.server_farm = report.server_farm || row.flag_id == static_cast<std::uint8_t>(game::tile_flag::farm);
			}
		}
		return report;
	}

	tile_block_report in_game_screen::tile_block_state(int x, int y) const
	{
		tile_block_report report;
		if (!m_map.in_bounds(x, y))
		{
			return report;
		}
		report.terrain_blocked =
			(m_map.attributes[m_map.index(x, y)] & hb::shared::game::map_flags::blocked) != 0;
		report.object_blocked = m_map.is_object_blocked(x, y);
		report.forced_on = m_blocked_forced_on.contains(pack_tile(x, y));
		report.forced_off = m_blocked_forced_off.contains(pack_tile(x, y));
		return report;
	}

	void in_game_screen::apply_blocked_overrides(bool map_is_new)
	{
		if (!map_is_new && m_blocked_forced_on.empty() && m_blocked_forced_off.empty() &&
		    m_tile_overrides.blocked_ops().empty())
		{
			return; // nothing laid, nothing to lay (an object landing on an ordinary map)
		}
		constexpr auto block_bit = static_cast<std::uint8_t>(hb::shared::game::map_flags::blocked);
		std::vector<std::uint32_t> touched;
		const auto set_bit = [&](std::uint32_t key, bool blocked)
		{
			const int x = static_cast<int>(key >> tile_key_y_bits);
			const int y = static_cast<int>(key & tile_key_y_mask);
			std::uint8_t& attributes = m_map.attributes[m_map.index(x, y)];
			attributes = blocked ? static_cast<std::uint8_t>(attributes | block_bit)
			                     : static_cast<std::uint8_t>(attributes & ~block_bit);
			touched.push_back(key);
		};
		// the last application is undone first; a new map arrives without it
		if (!map_is_new)
		{
			for (const std::uint32_t key : m_blocked_forced_on)
			{
				set_bit(key, false);
			}
			for (const std::uint32_t key : m_blocked_forced_off)
			{
				set_bit(key, true);
			}
		}
		m_blocked_forced_on.clear();
		m_blocked_forced_off.clear();
		if (map_is_new)
		{
			m_blocked_skip_logged.clear();
		}
		for (const blocked_override_op& op : m_tile_overrides.blocked_ops())
		{
			if (op.map_name != m_map_name)
			{
				continue;
			}
			if (!m_map.in_bounds(op.x, op.y))
			{
				hb::log::warning("tile overrides: ({},{}) is off the map {}; the entry is skipped", op.x, op.y, op.map_name);
				continue;
			}
			if (m_map.is_object_blocked(op.x, op.y))
			{
				// object footprints block from data, never from an override
				if (m_blocked_skip_logged.insert(pack_tile(op.x, op.y)).second)
				{
					hb::log::warning("tile overrides: ({},{}) on {} is held by an object footprint; the entry is skipped",
					                 op.x, op.y, op.map_name);
				}
				continue;
			}
			const std::uint32_t key = pack_tile(op.x, op.y);
			const bool terrain_blocked = tile_block_state(op.x, op.y).terrain_blocked;
			if (op.what == blocked_override_op::kind::add && !terrain_blocked)
			{
				set_bit(key, true);
				m_blocked_forced_on.insert(key);
			}
			else if (op.what == blocked_override_op::kind::remove && terrain_blocked)
			{
				set_bit(key, false);
				m_blocked_forced_off.insert(key);
			}
		}
		if (map_is_new)
		{
			return; // the path regions are built from the map right after
		}
		for (const std::uint32_t key : touched)
		{
			note_path_tile_changed(static_cast<int>(key >> tile_key_y_bits), static_cast<int>(key & tile_key_y_mask));
		}
	}

	std::unique_ptr<dialog> in_game_screen::make_tile_editor_dialog()
	{
		auto editor = std::make_unique<tile_editor_dialog>();
		tile_editor_dialog::host wiring;
		wiring.overrides = &m_tile_overrides;
		wiring.table = &m_teleport_table;
		wiring.map_name = &m_map_name;
		wiring.block_report = [this](int x, int y) { return tile_block_state(x, y); };
		wiring.flag_report = [this](int x, int y) { return tile_flag_state(x, y); };
		wiring.on_changed = [this]() { apply_tile_overrides(); };
		wiring.on_clear_request = [this]() { ask_teleport_clear(); };
		editor->configure(std::move(wiring));
		return editor;
	}

	void in_game_screen::ask_teleport_table()
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return;
		}
		m_teleport_table = teleport_table{}; // the old map's rows are not this map's
		m_teleport_table_map = m_map_name;
		const hb::shared::net::debug_teleport_query query;
		m_connection.queue(query.serialize());
		if (auto* editor = m_dialogs.find_as<tile_editor_dialog>(dialog_id::tile_editor))
		{
			editor->clear_pick();
		}
	}

	void in_game_screen::on_teleport_table(const hb::shared::net::debug_teleport_table& table)
	{
		// a table asked for on the map just left lands late: it is not this map's
		const auto mine = std::ranges::find_if(table.maps, [&](const hb::shared::net::debug_map_entry& entry)
		                                        { return entry.name == m_map_name; });
		if (mine == table.maps.end() || mine->map_id != table.map_id)
		{
			return;
		}
		m_teleport_table.received = true;
		m_teleport_table.map_id = table.map_id;
		m_teleport_table.rows = table.rows;
		m_teleport_table.maps = table.maps;
		if (auto* editor = m_dialogs.find_as<tile_editor_dialog>(dialog_id::tile_editor))
		{
			editor->refresh();
		}
	}

	void in_game_screen::teleport_editor_watch()
	{
		const bool on = m_context.game.debug_teleport_editor;
		if (on && !m_teleport_editor_was_on)
		{
			// the H tile tints are the view of the pads: the editor turns them on, and off again on close
			if (!m_context.game.debug_tints)
			{
				m_context.game.debug_tints = true;
				m_teleport_editor_forced_tints = true;
			}
			if (!m_dialogs.is_open(dialog_id::tile_editor))
			{
				m_dialogs.open(dialog_id::tile_editor);
			}
			ask_teleport_table();
		}
		else if (!on && m_teleport_editor_was_on)
		{
			m_dialogs.close_by_id(dialog_id::tile_editor);
			m_dialogs.close_by_id(dialog_id::tile_clear_confirm);
			if (m_teleport_editor_forced_tints)
			{
				m_context.game.debug_tints = false;
				m_teleport_editor_forced_tints = false;
			}
		}
		else if (on && m_phase == phase::entered && m_teleport_table_map != m_map_name)
		{
			ask_teleport_table(); // each map change asks again
		}
		m_teleport_editor_was_on = on;
	}

	void in_game_screen::pick_teleport_tile(int x, int y)
	{
		if (!m_dialogs.is_open(dialog_id::tile_editor))
		{
			m_dialogs.open(dialog_id::tile_editor);
		}
		if (auto* editor = m_dialogs.find_as<tile_editor_dialog>(dialog_id::tile_editor))
		{
			editor->pick_tile(x, y);
		}
	}

	void in_game_screen::ask_teleport_clear()
	{
		m_dialogs.open(dialog_id::tile_clear_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::tile_clear_confirm))
		{
			confirm->set_message(lang::localized("teleport_editor.clear_message"),
			                     {std::to_string(m_tile_overrides.count())});
		}
	}

	void in_game_screen::on_teleport_clear_confirm(bool confirmed)
	{
		if (!confirmed)
		{
			return;
		}
		m_tile_overrides.clear();
		std::string error;
		const bool saved = m_tile_overrides.save(error);
		apply_tile_overrides();
		if (auto* editor = m_dialogs.find_as<tile_editor_dialog>(dialog_id::tile_editor))
		{
			editor->set_status(saved ? std::string(lang::get("teleport_editor.cleared"))
			                         : std::vformat(lang::get("teleport_editor.save_failed"), std::make_format_args(error)));
			editor->refresh();
		}
	}

	void in_game_screen::draw_teleport_override_marks(renderer& target)
	{
		for (const teleport_override_op& op : m_tile_overrides.ops())
		{
			if (op.map_name != m_map_name)
			{
				continue;
			}
			draw_tile_outline(target, op.x, op.y,
			                  op.what == teleport_override_op::kind::add ? world_colors::debug_teleport_added
			                                                             : world_colors::debug_teleport_removed,
			                  0);
		}
		// blocked edits sit inset, so they never read as a teleport's outline
		for (const blocked_override_op& op : m_tile_overrides.blocked_ops())
		{
			if (op.map_name != m_map_name)
			{
				continue;
			}
			draw_tile_outline(target, op.x, op.y,
			                  op.what == blocked_override_op::kind::add ? world_colors::debug_block_added
			                                                            : world_colors::debug_block_removed,
			                  blocked_outline_inset);
		}
		const auto* editor = m_dialogs.find_as<tile_editor_dialog>(dialog_id::tile_editor);
		if (editor != nullptr && editor->picked().has_value())
		{
			draw_tile_outline(target, editor->picked()->first, editor->picked()->second, world_colors::debug_teleport_pick,
			                  0);
		}
	}

} // namespace hb::client

#endif
