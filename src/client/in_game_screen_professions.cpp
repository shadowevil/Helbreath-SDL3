#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "lang.h"
#include "yes_no_dialog.h"

#include "shared/game/profession.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// The in-game screen's professions (HB-0645): the learned skills, the trainer's learn, the Professions tab's unlearn,
// and a resource node's requirement tooltip. Members declared in in_game_screen.h.

namespace hb::client
{
	namespace net = hb::shared::net;
	namespace game = hb::shared::game;

	const net::profession_skill_entry* in_game_screen::profession_entry(std::uint16_t profession_id) const
	{
		const auto found = std::ranges::find_if(m_profession_skills, [profession_id](const net::profession_skill_entry& entry)
		                                        { return entry.profession_id == profession_id; });
		return found != m_profession_skills.end() ? &*found : nullptr;
	}

	void in_game_screen::apply_profession_skills(net::profession_skills skills)
	{
		if (m_profession_skills_known)
		{
			announce_profession_gains(m_profession_skills, skills.professions);
		}
		m_profession_skills_known = true;
		m_profession_skills = std::move(skills.professions);
		++m_profession_skills_revision;
		sync_known_recipe_ids(); // HB-0834: the book hides while Alchemy is unlearned
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "profession_skills", [&](journal_fields& fields)
		{
			fields.add("count", m_profession_skills.size());
			for (const net::profession_skill_entry& entry : m_profession_skills)
			{
				fields.add("profession_" + std::to_string(entry.profession_id), entry.skill);
			}
		});
#endif
	}

	void in_game_screen::announce_profession_gains(const std::vector<net::profession_skill_entry>& before,
	                                               const std::vector<net::profession_skill_entry>& after)
	{
		bool gained = false;
		for (const net::profession_skill_entry& now : after)
		{
			const auto was = std::ranges::find_if(before, [&now](const net::profession_skill_entry& entry)
			                                      { return entry.profession_id == now.profession_id; });
			if (was == before.end() || now.skill <= was->skill)
			{
				continue; // a fresh learn has its own line (handle_profession_learn_result); no rise, no line
			}
			m_status_feed.push(status_kind::progress, "feed.profession_gain",
			                   {m_context.content.profession_name(now.profession_id), std::to_string(now.skill)});
			gained = true;
		}
		if (gained)
		{
			m_context.audio.play(sound_bindings::event("mastery_gain")); // the one skill-up sound (1999 E23)
		}
	}

	void in_game_screen::handle_profession_learn_result(const net::message& incoming)
	{
		const auto result = net::profession_learn_result::deserialize(incoming);
		if (!result.has_value())
		{
			return;
		}
		const std::string name = m_context.content.profession_name(result->profession_id);
		switch (result->result)
		{
		case net::profession_outcome::done:
			m_status_feed.push(status_kind::progress, "feed.profession_learned", {name});
			// user rule, 2026-10-22: learning any skill plays the mastery-up sound (1999 E23)
			m_context.audio.play(sound_bindings::event("mastery_gain"));
			break;
		case net::profession_outcome::already_learned:
			m_status_feed.push(status_kind::warning, "feed.profession_already_learned", {name});
			break;
		case net::profession_outcome::cannot_afford:
			m_status_feed.push(status_kind::warning, "feed.profession_cannot_afford", {name});
			break;
		case net::profession_outcome::path_required:
			m_status_feed.push(status_kind::warning, "feed.profession_path_required", {name});
			break;
		case net::profession_outcome::not_a_trainer:
		case net::profession_outcome::not_learned:
		case net::profession_outcome::failed:
		default:
			m_status_feed.push(status_kind::warning, "feed.profession_learn_failed", {name});
			break;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "profession_learn_result", [&](journal_fields& fields)
		{
			fields.add("result", static_cast<int>(result->result)).add("profession", result->profession_id);
		});
#endif
	}

	void in_game_screen::handle_profession_unlearn_result(const net::message& incoming)
	{
		const auto result = net::profession_unlearn_result::deserialize(incoming);
		if (!result.has_value())
		{
			return;
		}
		const std::string name = m_context.content.profession_name(result->profession_id);
		if (result->result == net::profession_outcome::done)
		{
			m_status_feed.push(status_kind::info, "feed.profession_unlearned", {name});
		}
		else
		{
			m_status_feed.push(status_kind::warning, "feed.profession_unlearn_failed", {name});
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "profession_unlearn_result", [&](journal_fields& fields)
		{
			fields.add("result", static_cast<int>(result->result)).add("profession", result->profession_id);
		});
#endif
	}

	void in_game_screen::ask_profession_learn(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		const net::npc_offering_row* offering = offering_of(npc_guid, offering_id);
		if (offering == nullptr)
		{
			return;
		}
		const auto profession_id = static_cast<std::uint16_t>(offering->ref_id);
		const net::profession_cache_row* row = m_context.content.profession_of(profession_id);
		m_profession_learn_npc_guid = npc_guid;
		m_profession_learn_id = profession_id;
		m_dialogs.open(dialog_id::profession_learn_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::profession_learn_confirm))
		{
			// the price is what the server charges (professions.learn_cost_gold); an unknown row reads 0 until it lands
			confirm->set_message(lang::localized("npc.profession_learn_confirm"),
			                     {m_context.content.profession_name(profession_id),
			                      std::to_string(row != nullptr ? row->learn_cost_gold : 0)});
		}
	}

	void in_game_screen::on_profession_learn_confirm(bool confirmed)
	{
		if (confirmed && m_networked && m_profession_learn_npc_guid != 0)
		{
			net::profession_learn_request request;
			request.npc_guid = m_profession_learn_npc_guid;
			request.profession_id = m_profession_learn_id;
			m_connection.queue(request.serialize());
		}
		m_profession_learn_npc_guid = 0;
		m_profession_learn_id = 0;
	}

	void in_game_screen::ask_profession_unlearn(std::uint16_t profession_id)
	{
		if (!profession_learned(profession_id))
		{
			return;
		}
		m_profession_unlearn_id = profession_id;
		m_dialogs.open(dialog_id::profession_unlearn_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::profession_unlearn_confirm))
		{
			confirm->set_message(lang::localized("charsheet.professions.unlearn_confirm"),
			                     {m_context.content.profession_name(profession_id)});
		}
	}

	void in_game_screen::on_profession_unlearn_confirm(bool confirmed)
	{
		if (confirmed && m_networked && m_profession_unlearn_id != 0)
		{
			net::profession_unlearn_request request;
			request.profession_id = m_profession_unlearn_id;
			m_connection.queue(request.serialize());
		}
		m_profession_unlearn_id = 0;
	}

} // namespace hb::client
