#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/chat_command_parse.h"
#include "shared/game/dialogue.h"
#include "shared/game/profession.h"
#include "shared/game/skill_curve.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// The world runtime's professions (HB-0645): the roster, the character's learned rows, the one gain path, and the
// trainer's learn and the anywhere unlearn. Members declared in world_runtime.h.

namespace hb::server
{

	void world_runtime::load_profession_roster(hb::shared::db::database& world)
	{
		m_profession_roster.clear();
		const hb::shared::db::row_set rows = world.select_rows(
			"professions", {"id", "internal_name", "kind", "skill_max", "top_step_cost", "learn_cost_gold"}, {});
		if (world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			throw std::runtime_error("professions: the roster could not be read (world migration 0112 required)");
		}
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t id = row.int64(0);
			profession_definition definition;
			definition.internal_name = std::string(row.text(1));
			const std::int64_t kind = row.int64(2);
			definition.skill_max = static_cast<int>(row.int64(3));
			definition.top_step_cost = static_cast<int>(row.int64(4));
			definition.learn_cost_gold = row.int64(5);
			if (id < 1 || id > std::numeric_limits<std::uint16_t>::max() || definition.top_step_cost <= 0 ||
			    definition.skill_max < hb::shared::game::profession_skill_start ||
			    definition.skill_max > hb::shared::game::profession_skill_max || definition.learn_cost_gold < 0 ||
			    kind < hb::shared::game::profession_kind_first || kind > hb::shared::game::profession_kind_last)
			{
				throw std::runtime_error(std::format("professions: '{}' (id {}) is outside the ranges the server applies "
				                                     "(id 1..65535, kind {}..{}, skill_max {}..{}, top_step_cost > 0, "
				                                     "cost >= 0)",
				                                     definition.internal_name, id, hb::shared::game::profession_kind_first,
				                                     hb::shared::game::profession_kind_last,
				                                     hb::shared::game::profession_skill_start,
				                                     hb::shared::game::profession_skill_max));
			}
			definition.kind = static_cast<hb::shared::game::profession_kind>(kind);
			definition.id = static_cast<std::uint16_t>(id);
			m_profession_roster.push_back(std::move(definition));
		}
		std::ranges::sort(m_profession_roster, {}, &profession_definition::id);
		for (const auto& [item_id, item] : m_items.definitions())
		{
			if (item.profession_id != 0 && profession_of(item.profession_id) == nullptr)
			{
				throw std::runtime_error(std::format("items: '{}' (id {}) names profession_id {}, which professions has "
				                                     "no row for",
				                                     item.item_name, item_id, item.profession_id));
			}
		}
		for (const auto& [gameobject_id, definition] : m_maps.gameobjects().definitions())
		{
			if (definition.resource.has_value() && profession_of(definition.resource->profession_id) == nullptr)
			{
				throw std::runtime_error(std::format("gameobject_resource_rules: id {} names profession_id {}, which "
				                                     "professions has no row for",
				                                     gameobject_id, definition.resource->profession_id));
			}
		}
		log::info("professions: {} profession(s) loaded", m_profession_roster.size());
	}

	const world_runtime::profession_definition* world_runtime::profession_of(std::int64_t profession_id) const
	{
		const auto found = std::ranges::find(m_profession_roster, profession_id,
		                                     [](const profession_definition& row) { return std::int64_t{row.id}; });
		return found != m_profession_roster.end() ? &*found : nullptr;
	}

	void world_runtime::load_character_professions(client_session& session,
	                                               const std::vector<stored_profession>& professions)
	{
		session.professions.clear();
		session.professions_unsaved.clear();
		session.professions_unsent = false;
		for (const stored_profession& row : professions)
		{
			if (profession_of(row.profession_id) == nullptr)
			{
				log::warning("professions: character {} holds profession id {}, which the roster did not load - kept in "
				             "the table, not served",
				             session.character_id, row.profession_id);
				continue;
			}
			session.professions.push_back(hb::shared::net::profession_skill_entry{
				.profession_id = static_cast<std::uint16_t>(row.profession_id),
				.skill = static_cast<std::uint16_t>(std::clamp<std::int64_t>(
					row.skill, hb::shared::game::profession_skill_start, profession_of(row.profession_id)->skill_max)),
				.progress = static_cast<std::uint32_t>(
					std::clamp<std::int64_t>(row.progress, 0, std::numeric_limits<std::uint32_t>::max()))});
		}
		std::ranges::sort(session.professions, {}, &hb::shared::net::profession_skill_entry::profession_id);
	}

	void world_runtime::send_profession_skills(client_session& session)
	{
		hb::shared::net::profession_skills message;
		message.professions = session.professions;
		for (hb::shared::net::profession_skill_entry& entry : message.professions)
		{
			const profession_definition* definition = profession_of(entry.profession_id);
			const bool at_top = definition != nullptr && entry.skill >= definition->skill_max;
			entry.step_cost =
				definition == nullptr || at_top
					? 0
					: hb::shared::game::skill_step_cost(hb::shared::game::profession_curve_of(definition->skill_max),
				                                        entry.skill, definition->top_step_cost) *
				          hb::shared::game::profession_progress_scale;
		}
		session.conn.queue_message(message.serialize());
	}

	hb::shared::net::profession_skill_entry* world_runtime::learned_profession(client_session& session,
	                                                                           std::int64_t profession_id)
	{
		const auto found = std::ranges::find(session.professions, profession_id,
		                                     [](const hb::shared::net::profession_skill_entry& entry)
		                                     { return std::int64_t{entry.profession_id}; });
		return found != session.professions.end() ? &*found : nullptr;
	}

	bool world_runtime::raise_profession(client_session& session, std::int64_t profession_id, std::uint32_t hundredths)
	{
		const profession_definition* definition = profession_of(profession_id);
		hb::shared::net::profession_skill_entry* held = learned_profession(session, profession_id);
		if (hundredths == 0 || definition == nullptr || held == nullptr)
		{
			return false;
		}
		const hb::shared::game::skill_advance after = hb::shared::game::advance_skill(
			hb::shared::game::profession_curve_of(definition->skill_max), held->skill, held->progress, hundredths,
			definition->top_step_cost);
		if (after.value == held->skill && after.progress == held->progress)
		{
			return false; // at the top: nothing moved, nothing to send
		}
		held->skill = static_cast<std::uint16_t>(after.value);
		held->progress = after.progress;
		session.professions_unsaved.insert(held->profession_id);
		session.professions_unsent = true;
		return true;
	}

	void world_runtime::flush_profession_sends()
	{
		for (client_session& session : m_clients)
		{
			if (session.professions_unsent)
			{
				session.professions_unsent = false;
				send_profession_skills(session);
			}
		}
	}

	void world_runtime::take_profession_progress(client_session& session, write_unit& unit)
	{
		for (const hb::shared::net::profession_skill_entry& held : session.professions)
		{
			if (session.professions_unsaved.contains(held.profession_id))
			{
				unit.ops.push_back(profession_row_update(session.character_id, held.profession_id, held.skill,
				                                         static_cast<std::int64_t>(held.progress)));
			}
		}
		session.professions_unsaved.clear();
	}

	void world_runtime::flush_profession_progress()
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || session.character_id == 0 || session.professions_unsaved.empty())
			{
				continue;
			}
			write_unit unit = atomic_unit(unit_profession_progress);
			take_profession_progress(session, unit);
			enqueue_player_unit(session.character_id, std::move(unit));
		}
	}

	bool world_runtime::path_may_learn_professions(const client_session& session) const
	{
		if (effective_role(session) >= hb::shared::game::gm_role_level)
		{
			return true; // a GM bypasses restrictions; the price still applies
		}
		if (session.archetype_id == no_path_chosen)
		{
			return false;
		}
		const auto chosen = std::ranges::find(m_archetype_roster, session.archetype_id,
		                                      &hb::shared::net::archetype_cache_row::id);
		return chosen != m_archetype_roster.end() && chosen->internal_name != traveler_archetype_name; // unknown fails closed
	}

	void world_runtime::handle_profession_learn(client_session& session,
	                                            const hb::shared::net::profession_learn_request& request)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::profession_outcome;
		const auto answer = [&session, &request](profession_outcome result)
		{
			hb::shared::net::profession_learn_result reply;
			reply.result = result;
			reply.profession_id = request.profession_id;
			session.conn.queue_message(reply.serialize());
		};
		const profession_definition* definition = profession_of(request.profession_id);
		if (session.dead || definition == nullptr)
		{
			answer(profession_outcome::failed);
			return;
		}
		// The trainer: an open conversation with this NPC, and an offering of this profession on its creature.
		const npc* trainer = session.talk_npc_guid != 0 && session.talk_npc_guid == request.npc_guid
		                         ? find_npc(request.npc_guid)
		                         : nullptr;
		const bool teaches =
			trainer != nullptr && !trainer->dead &&
			std::ranges::any_of(m_dialogue.offerings_of(trainer->creature_id),
			                    [&request](const npc_offering& offering)
			                    {
				                    return offering.kind == static_cast<int>(game::offering_kind::profession_trainer) &&
				                           offering.profession_id == request.profession_id;
			                    });
		if (!teaches)
		{
			answer(profession_outcome::not_a_trainer);
			return;
		}
		if (learned_profession(session, request.profession_id) != nullptr)
		{
			answer(profession_outcome::already_learned);
			return;
		}
		// A Traveler (or a character with no path yet) learns no profession, Mining included (HB-0661); a GM is never
		// refused. Ahead of the gold: a refusal takes nothing and writes no row.
		if (!path_may_learn_professions(session))
		{
			answer(profession_outcome::path_required);
			return;
		}
		if (!items_may_leave(session, "profession learn")) // HB-0845: never paid from gold a unit still to land added
		{
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			answer(profession_outcome::failed);
			return;
		}
		// The debit and the row are one atomic unit: they land together or not at all (as a spell's learn).
		const std::optional<std::vector<gold_debit_step>> debit =
			plan_currency_debit(session, m_items.gold_item_id(), definition->learn_cost_gold);
		if (!debit.has_value() || !ledger_covers(bag_of(session.character_id), m_items.gold_item_id(),
		                                         definition->learn_cost_gold, cause_of(ledger_sink::profession_learn)))
		{
			answer(profession_outcome::cannot_afford);
			return;
		}
		write_unit unit = atomic_unit(unit_profession_learn);
		const hb::shared::util::unix_seconds now_seconds = hb::shared::util::now_unix_seconds();
		// HB-0845: a refused learn gives the gold back and forgets the profession and the starters it recorded
		const bag_mark before = mark_bag(session);
		const std::vector<std::int64_t> recipes_before = session.known_recipe_ids;
		queue_gold_debit(*debit, now_seconds, unit);
		ledger_burn(unit, bag_of(session.character_id), m_items.gold_item_id(), definition->learn_cost_gold,
		            ledger_sink::profession_learn); // HB-0887
		unit.ops.push_back(profession_row_insert(session.character_id, definition->id, game::profession_skill_start, 0,
		                                         hb::shared::util::to_db(now_seconds)));
		// HB-0834 C.6: the starters land with the learn; a relearn finds them still known (G: unlearn keeps the book).
		static_cast<void>(record_missing_starters(session, definition->id, unit));
		apply_gold_debit(session, *debit);
		statistics_note_gold_spent(session, m_items.gold_item_id(), definition->learn_cost_gold); // HB-0794
		const auto at = std::ranges::upper_bound(session.professions, definition->id, {},
		                                         &hb::shared::net::profession_skill_entry::profession_id);
		session.professions.insert(at, hb::shared::net::profession_skill_entry{
			                               .profession_id = definition->id,
			                               .skill = static_cast<std::uint16_t>(game::profession_skill_start)});
		undo_bag_on_refusal(unit, session, before);
		undo_learning_on_refusal(unit, session.character_id,
		                         learned_undo{.professions = {definition->id},
		                                      .recipes = recipes_added_since(recipes_before, session)});
		enqueue_player_unit(session.character_id, std::move(unit));
		if (definition->learn_cost_gold > 0)
		{
			send_inventory_snapshot(session); // the debit rides inventory_update, ahead of the result
		}
		answer(profession_outcome::done);
		send_profession_skills(session);
		if (profession_has_private_recipes(definition->id))
		{
			send_known_recipes(session, definition->id, hb::shared::net::recipe_learned_how::starter, 0);
		}
		log::info("professions: character {} learned '{}' for {} gold", session.character_id, definition->internal_name,
		          definition->learn_cost_gold);
	}

	void world_runtime::handle_profession_unlearn(client_session& session,
	                                              const hb::shared::net::profession_unlearn_request& request)
	{
		using hb::shared::net::profession_outcome;
		hb::shared::net::profession_unlearn_result reply;
		reply.profession_id = request.profession_id;
		const auto held = std::ranges::find(session.professions, request.profession_id,
		                                    &hb::shared::net::profession_skill_entry::profession_id);
		if (held == session.professions.end())
		{
			reply.result = profession_outcome::not_learned;
			session.conn.queue_message(reply.serialize());
			return;
		}
		if (request.profession_id == hb::shared::game::profession_alchemy_id)
		{
			interrupt_brewing(session); // HB-0834: the brew in hand ends now, ahead of the result
		}
		const int forgotten_skill = held->skill;
		session.professions.erase(held);
		session.professions_unsaved.erase(request.profession_id); // the row goes: no progress update after it
		// HB-0834 (G, F.10 overridden): character_recipes stays, so the book is unchanged and nothing is sent for it.
		write_unit unit = atomic_unit(unit_profession_unlearn);
		unit.ops.push_back(profession_row_remove(session.character_id, request.profession_id));
		enqueue_player_unit(session.character_id, std::move(unit));
		reply.result = profession_outcome::done;
		session.conn.queue_message(reply.serialize());
		send_profession_skills(session);
		log::info("professions: character {} unlearned profession {} at skill {}", session.character_id,
		          request.profession_id, forgotten_skill);
	}

} // namespace hb::server
