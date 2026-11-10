#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "lang.h"

#include "shared/game/localization.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// The in-game screen's path NPC (HB-0629): the choice window, its request and the result.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace net = hb::shared::net;
	namespace loc = hb::shared::game::localization;

	void in_game_screen::open_path_choice(std::uint32_t npc_ucid)
	{
		const content_cache& content = m_context.content;
		m_path_entries.clear();
		m_path_default_index = 0;
		for (const net::archetype_cache_row& row : content.archetypes())
		{
			if (row.granted_at_creation())
			{
				continue; // the creation set is never offered
			}
			path_choice_entry entry;
			entry.archetype_id = row.id;
			entry.internal_name = row.internal_name;
			entry.name = content.localization().resolve(loc::ns_archetype, row.internal_name, loc::field_name,
			                                            row.internal_name);
			for (const net::archetype_item_cache_row& item : row.items)
			{
				entry.items.push_back(make_catalog_item(item.item_id, item.count));
			}
			for (const std::uint16_t spell_id : row.spell_ids)
			{
				// the pool the server grants from; a spell the cache lacks shows its id rather than vanishing
				const net::spell_cache_row* spell = content.spell_of(spell_id);
				const std::string internal = spell != nullptr ? spell->spell_name : std::to_string(spell_id);
				entry.spells.push_back(
					content.localization().resolve(loc::ns_spell, internal, loc::field_name, internal));
			}
			if (row.internal_name == default_path_name)
			{
				m_path_default_index = m_path_entries.size();
			}
			m_path_entries.push_back(std::move(entry));
		}
		if (m_path_entries.empty())
		{
			// the offering arrived before the archetypes cache: nothing to choose from yet
			hb::log::warning("path choice: no paths in the archetypes cache (npc {})", npc_ucid);
			m_status_feed.push(status_kind::warning, "path.unavailable");
			return;
		}
		m_path_npc_ucid = npc_ucid;
		// the window replaces the conversation bar, as the shop's does; closing it leaves the NPC
		if (m_npc_bar.active() && m_npc_bar.npc_ucid() == npc_ucid)
		{
			m_npc_bar.close();
		}
		m_dialogs.open(dialog_id::path_choice);
	}

	std::unique_ptr<dialog> in_game_screen::make_path_choice_dialog()
	{
		std::string heading = m_context.content.localization().resolve(std::string(path_heading_key), path_heading_key);
		return std::make_unique<path_choice_dialog>(
			std::move(heading), m_path_entries, m_path_default_index, m_player.look().sex,
			[this](std::uint8_t archetype_id) { return send_path_choice_request(archetype_id); },
			[this]() { m_status_feed.push(status_kind::warning, "path.failed"); }); // no result in time
	}

	bool in_game_screen::send_path_choice_request(std::uint8_t archetype_id)
	{
		if (!m_networked || m_path_npc_ucid == 0)
		{
			return false;
		}
		net::path_choice_request request;
		request.npc_ucid = m_path_npc_ucid;
		request.archetype_id = archetype_id;
		m_connection.queue(request.serialize());
		return true;
	}

	void in_game_screen::handle_path_choice_result(const net::message& incoming)
	{
		const auto result = net::path_choice_result::deserialize(incoming);
		if (!result.has_value())
		{
			return;
		}
		auto* window = m_dialogs.find_as<path_choice_dialog>(dialog_id::path_choice);
		const net::archetype_cache_row* path = m_context.content.archetype_of(result->archetype_id);
		const std::string path_name =
			path != nullptr ? m_context.content.localization().resolve(loc::ns_archetype, path->internal_name,
			                                                           loc::field_name, path->internal_name)
			                : std::string();
		switch (result->result)
		{
		case net::path_choice_outcome::granted:
			m_archetype_id = result->archetype_id;
			// only the spells this grant added: a rollback must never take one the player already knew
			m_path_granted_spells.clear();
			for (const std::uint16_t spell_id : result->spell_ids)
			{
				if (m_learned_spells.insert(spell_id).second)
				{
					m_path_granted_spells.push_back(spell_id);
					m_spell_book_dirty = true;
				}
			}
			m_status_feed.push(status_kind::progress, "path.granted", {path_name});
			m_dialogs.close_by_id(dialog_id::path_choice); // update() then leaves the NPC
			break;
		case net::path_choice_outcome::already_chosen:
			m_archetype_id = result->archetype_id;
			m_status_feed.push(status_kind::warning, "path.already_chosen");
			m_dialogs.close_by_id(dialog_id::path_choice);
			break;
		case net::path_choice_outcome::bag_full:
			m_status_feed.push(status_kind::warning, "path.bag_full");
			if (window != nullptr)
			{
				window->choice_refused(); // free space and confirm again
			}
			break;
		case net::path_choice_outcome::failed:
		default:
			if (result->archetype_id == 0 && m_archetype_id != 0)
			{
				// a grant the database refused afterwards: its spells go, and the offering shows again
				for (const std::uint16_t spell_id : m_path_granted_spells)
				{
					if (m_learned_spells.erase(spell_id) > 0)
					{
						m_spell_book_dirty = true;
					}
				}
				m_path_granted_spells.clear();
				m_archetype_id = 0;
			}
			m_status_feed.push(status_kind::warning, "path.failed");
			if (window != nullptr)
			{
				window->choice_refused();
			}
			break;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "path_choice_result", [&](journal_fields& fields)
		{
			fields.add("result", static_cast<int>(result->result))
				.add("archetype", static_cast<int>(result->archetype_id))
				.add("spells", result->spell_ids.size());
		});
#endif
	}

} // namespace hb::client
