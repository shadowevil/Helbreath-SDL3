#include "server/scripts/script_text.h"

#include "server/scripts/script_entry.h"

#include <algorithm>
#include <utility>

namespace hb::server::scripts
{

	namespace net = hb::shared::net;

	void script_text_layer::set_subtitle(std::uint32_t creature_guid, const script_entry& caller, std::string_view key,
	                                     std::optional<subtitle_colour> colour)
	{
		const std::optional<net::subtitle_slot> slot = slot_of(caller.type());
		if (!slot.has_value())
		{
			return;
		}
		const std::optional<std::uint16_t> id = m_strings.resolve(caller.file_stem(), key);
		if (!id.has_value())
		{
			return; // past the script's raw cap: warned once by the table, the line is dropped
		}
		net::subtitle_line line;
		line.subtitle_id = *id;
		if (colour.has_value())
		{
			line.has_colour = 1;
			line.r = colour->r;
			line.g = colour->g;
			line.b = colour->b;
		}
		write_line(creature_guid, *slot, line);
	}

	void script_text_layer::clear_subtitle(std::uint32_t creature_guid, const script_entry& caller)
	{
		const std::optional<net::subtitle_slot> slot = slot_of(caller.type());
		if (slot.has_value() && m_lines.contains(creature_guid))
		{
			write_line(creature_guid, *slot, net::subtitle_line{});
		}
	}

	void script_text_layer::notify(std::uint32_t player_id, const script_entry& caller, std::string_view key)
	{
		const std::optional<std::uint16_t> id = m_strings.resolve(caller.file_stem(), key);
		if (id.has_value())
		{
			m_notices.push_back({.player_id = player_id, .string_id = *id, .audience = net::script_text_audience::notify});
		}
	}

	void script_text_layer::announce(const script_entry& caller, std::string_view key)
	{
		const std::optional<std::uint16_t> id = m_strings.resolve(caller.file_stem(), key);
		if (id.has_value())
		{
			m_notices.push_back({.player_id = 0, .string_id = *id, .audience = net::script_text_audience::announce});
		}
	}

	void script_text_layer::creature_removed(std::uint32_t creature_guid)
	{
		if (m_lines.erase(creature_guid) == 0)
		{
			return;
		}
		std::erase_if(m_changes, [creature_guid](const line_change& change)
		              { return change.creature_guid == creature_guid; });
	}

	script_text_layer::subtitle_lines script_text_layer::appear_lines(std::uint32_t creature_guid) const
	{
		subtitle_lines lines{};
		const auto found = m_lines.find(creature_guid);
		if (found == m_lines.end())
		{
			return lines;
		}
		for (std::size_t slot = 0; slot < lines.size(); ++slot)
		{
			if (m_strings.published(found->second[slot].subtitle_id))
			{
				lines[slot] = found->second[slot];
			}
		}
		return lines;
	}

	net::subtitle_line script_text_layer::line_of(std::uint32_t creature_guid, net::subtitle_slot slot) const
	{
		const auto found = m_lines.find(creature_guid);
		if (found == m_lines.end())
		{
			return {};
		}
		return found->second[static_cast<std::size_t>(slot)];
	}

	std::vector<script_text_layer::line_change> script_text_layer::take_line_changes()
	{
		return std::exchange(m_changes, {});
	}

	std::vector<script_text_layer::notice> script_text_layer::take_notices()
	{
		return std::exchange(m_notices, {});
	}

	std::optional<net::subtitle_slot> script_text_layer::slot_of(script_type type)
	{
		switch (type)
		{
		case script_type::entity:
			return net::subtitle_slot::entity;
		case script_type::entity_modifier:
			return net::subtitle_slot::entity_modifier;
		case script_type::behavior:
			return net::subtitle_slot::behavior;
		case script_type::item:
		case script_type::map:
		case script_type::global_event:
			break;
		}
		return std::nullopt;
	}

	void script_text_layer::write_line(std::uint32_t creature_guid, net::subtitle_slot slot,
	                                   const net::subtitle_line& line)
	{
		subtitle_lines& lines = m_lines[creature_guid];
		net::subtitle_line& held = lines[static_cast<std::size_t>(slot)];
		if (held == line)
		{
			return;
		}
		held = line;
		const bool queued = std::any_of(m_changes.begin(), m_changes.end(), [creature_guid, slot](const line_change& change)
		                                { return change.creature_guid == creature_guid && change.slot == slot; });
		if (!queued)
		{
			m_changes.push_back({.creature_guid = creature_guid, .slot = slot});
		}
		const bool empty = std::all_of(lines.begin(), lines.end(), [](const net::subtitle_line& each)
		                               { return each.subtitle_id == script_strings::no_string; });
		if (empty)
		{
			m_lines.erase(creature_guid); // the change stays queued: watching clients still need the clear
		}
	}

} // namespace hb::server::scripts
