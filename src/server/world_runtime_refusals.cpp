#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <set>
#include <utility>
#include <vector>

// HB-0845: a refused unit leaves the database as it was, so memory goes back to it. Each grant, craft or gather unit
// marks the bag before its change; a refusal withdraws exactly that change row by row (a later unit's change kept, as
// it computed its absolute writes on the memory that held this one) and writes the rows it corrects. Piles a refused
// unit placed leave memory.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	world_runtime::bag_mark world_runtime::mark_bag(const client_session& session) const
	{
		bag_mark mark;
		mark.character_id = session.character_id;
		mark.rows.reserve(session.inventory.size());
		for (const hb::shared::net::inventory_item& held : session.inventory)
		{
			mark.rows.emplace(held.id, bag_copy_of(session, held));
		}
		return mark;
	}

	std::vector<world_runtime::bag_row_change> world_runtime::bag_changes_since(const bag_mark& before,
	                                                                            const client_session& session)
	{
		std::vector<bag_row_change> changes;
		for (const hb::shared::net::inventory_item& held : session.inventory)
		{
			const auto was = before.rows.find(held.id);
			if (was == before.rows.end())
			{
				changes.push_back({.row_id = held.id, .minted = true});
				continue;
			}
			const std::int64_t quantity_delta =
				static_cast<std::int64_t>(held.quantity) - static_cast<std::int64_t>(was->second.item.quantity);
			const int durability_delta =
				static_cast<int>(held.current_durability) - static_cast<int>(was->second.item.current_durability);
			if (quantity_delta != 0 || durability_delta != 0)
			{
				changes.push_back(
					{.row_id = held.id, .quantity_delta = quantity_delta, .durability_delta = durability_delta});
			}
		}
		for (const auto& [row_id, copy] : before.rows)
		{
			const bool kept = std::ranges::any_of(session.inventory, [row_id](const hb::shared::net::inventory_item& held)
			                                      { return held.id == row_id; });
			if (!kept)
			{
				changes.push_back({.row_id = row_id, .removed = copy});
			}
		}
		return changes;
	}

	void world_runtime::undo_bag_on_refusal(write_unit& unit, const client_session& session, const bag_mark& before)
	{
		std::vector<bag_row_change> changes = bag_changes_since(before, session);
		if (changes.empty())
		{
			return;
		}
		world_runtime* const runtime = this;
		const std::int64_t character_id = before.character_id;
		persistence_completion earlier = std::move(unit.on_refused);
		// Ahead of any earlier handler: a watched hand-off's verdict reads after memory is put back.
		unit.on_refused = [runtime, character_id, changes = std::move(changes), earlier]()
		{
			runtime->withdraw_bag_changes(character_id, changes);
			if (earlier)
			{
				earlier();
			}
		};
		unit.atomic = true; // only an atomic unit is told of its refusal
		// Until it lands or is put back no later unit may be built on what it changed (a sale of units that may never
		// land would be paid and kept).
		unit.holds_items = true;
	}

	void world_runtime::withdraw_bag_changes(std::int64_t character_id, const std::vector<bag_row_change>& changes)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return; // offline: the refused rows never landed, and the next load reads what the database kept
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		write_unit fix = atomic_unit(unit_refusal_fix);
		const bag_mark corrected_from = mark_bag(*session);
		for (const bag_row_change& change : changes)
		{
			if (change.minted)
			{
				forget_bag_row(*session, change.row_id); // its insert never landed
				continue;
			}
			const auto held = find_inventory_item(*session, change.row_id);
			if (change.removed.has_value())
			{
				if (held == session->inventory.end())
				{
					restore_bag_copy(character_id, *change.removed, fix); // its removal never landed
				}
				continue;
			}
			if (held == session->inventory.end())
			{
				continue; // a later unit took the row: its own write stands
			}
			const std::int64_t quantity = static_cast<std::int64_t>(held->quantity) - change.quantity_delta;
			if (quantity <= 0)
			{
				// later units spent what this one added: the row holds nothing once its share is out
				fix.ops.push_back(item_row_remove(change.row_id));
				forget_bag_row(*session, change.row_id);
				continue;
			}
			const int durability = std::clamp(static_cast<int>(held->current_durability) - change.durability_delta, 0,
			                                  static_cast<int>(held->max_durability));
			held->quantity = static_cast<std::uint32_t>(quantity);
			held->current_durability = static_cast<std::uint16_t>(durability);
			fix.ops.push_back(item_row_update(change.row_id, {{"quantity", quantity},
			                                                  {"current_durability", static_cast<std::int64_t>(durability)},
			                                                  {"last_updated", now}}));
		}
		guard_correction(fix, corrected_from);
		enqueue_player_unit(character_id, std::move(fix));
		if (session->entered)
		{
			send_inventory_snapshot(*session);
		}
	}

	world_runtime::bag_mark world_runtime::mark_bag_of(std::int64_t character_id) const
	{
		if (const client_session* session = find_session_by_character(character_id))
		{
			return mark_bag(*session);
		}
		return bag_mark{.character_id = character_id, .online = false};
	}

	void world_runtime::forget_bag_row(client_session& session, std::uint64_t row_id)
	{
		const auto held = find_inventory_item(session, row_id);
		if (held == session.inventory.end())
		{
			return;
		}
		if (held->location == location_equipped)
		{
			unequip_item(session, *held, unequip_cause::removed);
		}
		session.item_affixes.erase(row_id);
		session.item_usage_counts.erase(row_id);
		session.worn_item_row_ids.erase(row_id);
		session.durability_unsent.erase(row_id);
		erase_inventory_item(session, row_id, item_departure::removed);
	}

	void world_runtime::guard_correction(write_unit& fix, const bag_mark& before)
	{
		std::vector<corrected_row> rows;
		const client_session* session = before.online ? find_session_by_character(before.character_id) : nullptr;
		if (session != nullptr)
		{
			for (const bag_row_change& change : bag_changes_since(before, *session))
			{
				corrected_row row{.row_id = change.row_id,
				                  .minted = change.minted,
				                  .removed = change.removed.has_value(),
				                  .added = std::max<std::int64_t>(0, change.quantity_delta)};
				const auto held = std::ranges::find(session->inventory, change.row_id, &hb::shared::net::inventory_item::id);
				if (held != session->inventory.end())
				{
					row.quantity = static_cast<std::int64_t>(held->quantity);
					row.durability = static_cast<int>(held->current_durability);
					row.added = change.minted ? row.quantity : row.added;
				}
				rows.push_back(row);
			}
		}
		guard_corrected_rows(fix, before.character_id, session != nullptr, std::move(rows), correction_retries);
	}

	void world_runtime::guard_corrected_rows(write_unit& fix, std::int64_t character_id, bool online,
	                                         std::vector<corrected_row> rows, int retries_left)
	{
		fix.atomic = true;      // only an atomic unit is told of its refusal
		fix.holds_items = true; // nothing leaves the bag on rows the database may not hold yet
		world_runtime* const runtime = this;
		persistence_completion earlier = std::move(fix.on_refused);
		fix.on_refused = [runtime, character_id, online, rows = std::move(rows), retries_left, earlier]()
		{
			runtime->refuse_correction(character_id, online, rows, retries_left);
			if (earlier)
			{
				earlier();
			}
		};
	}

	void world_runtime::refuse_correction(std::int64_t character_id, bool online, const std::vector<corrected_row>& rows,
	                                      int retries_left)
	{
		if (!online)
		{
			// the stacks it parked are not what the database holds: forgotten, so no later refund builds on them
			log::error("refusals: a correction for offline character {} was refused - its parked stacks are forgotten "
			           "(a loss, never a copy)",
			           character_id);
			m_mail_parked.erase(character_id);
			m_mail_parked_slots.erase(character_id);
			return;
		}
		client_session* session = find_session_by_character(character_id);
		const auto held_row = [session](std::uint64_t row_id) -> hb::shared::net::inventory_item*
		{
			if (session == nullptr)
			{
				return nullptr;
			}
			const auto held = find_inventory_item(*session, row_id);
			return held != session->inventory.end() ? &*held : nullptr;
		};
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		write_unit retry = atomic_unit(unit_refusal_fix);
		std::vector<corrected_row> written;
		std::int64_t lost = 0;
		for (const corrected_row& row : rows)
		{
			hb::shared::net::inventory_item* held = held_row(row.row_id);
			if (row.minted)
			{
				if (held != nullptr)
				{
					lost += static_cast<std::int64_t>(held->quantity);
					forget_bag_row(*session, row.row_id); // the database may not hold it: out of play, never sold twice
				}
				continue;
			}
			if (row.removed)
			{
				retry.ops.push_back(item_row_remove(row.row_id));
				written.push_back({.row_id = row.row_id, .removed = true});
				continue;
			}
			if (held == nullptr)
			{
				if (session == nullptr)
				{
					// gone: the logout save wrote the row as play left it; the fix's snapshot is older and never written
					log::error("refusals: character {} left before its correction was refused - row {} keeps what the "
					           "logout save wrote",
					           character_id, row.row_id);
				}
				continue; // online, a later unit took the row: its own write stands
			}
			const std::int64_t quantity = static_cast<std::int64_t>(held->quantity) - row.added;
			const int durability = static_cast<int>(held->current_durability);
			lost += row.added;
			if (quantity <= 0)
			{
				retry.ops.push_back(item_row_remove(row.row_id));
				written.push_back({.row_id = row.row_id, .removed = true});
				forget_bag_row(*session, row.row_id);
				continue;
			}
			held->quantity = static_cast<std::uint32_t>(quantity);
			retry.ops.push_back(item_row_update(row.row_id, {{"quantity", quantity},
			                                                 {"current_durability", static_cast<std::int64_t>(durability)},
			                                                 {"last_updated", now}}));
			written.push_back({.row_id = row.row_id, .quantity = quantity, .durability = durability});
		}
		log::error("refusals: the database refused a correction for character {} - {} unit(s) it gave back left play (a "
		           "loss, never a copy); {} row(s) written again, {} retries left",
		           character_id, lost, written.size(), retries_left);
		if (session != nullptr && session->entered)
		{
			send_inventory_snapshot(*session);
		}
		if (retry.ops.empty())
		{
			return;
		}
		if (retries_left <= 0)
		{
			for (const corrected_row& row : written)
			{
				log::error("refusals: character {} row {} could not be corrected - the database may hold more than play "
				           "(in play: {})",
				           character_id, row.row_id, row.removed ? std::int64_t{0} : row.quantity);
			}
			return;
		}
		guard_corrected_rows(retry, character_id, true, std::move(written), retries_left - 1);
		enqueue_player_unit(character_id, std::move(retry));
	}

	bool world_runtime::economy_paused(const client_session& session, std::string_view what) const
	{
		const persistence_stats& stats = m_persistence.stats();
		double offline_seconds = stats.unreachable ? stats.unreachable_seconds : 0.0;
#ifdef DEF_CLAUDE_TESTING
		if (m_forced_offline_seconds.has_value())
		{
			offline_seconds = *m_forced_offline_seconds;
		}
#endif
		if (offline_seconds < m_economy_pause_seconds)
		{
			return false;
		}
		// Saves are only held, never dropped, while it is out: a change now would widen what a crash rolls back.
		log::info("persistence: '{}' (character {}) {} refused - the database has been out of reach {:.0f} s; try again",
		          session.name, session.character_id, what, offline_seconds);
		return true;
	}

	std::vector<std::int64_t> world_runtime::recipes_added_since(const std::vector<std::int64_t>& before,
	                                                            const client_session& session)
	{
		std::vector<std::int64_t> added;
		std::ranges::set_difference(session.known_recipe_ids, before, std::back_inserter(added));
		return added;
	}

	void world_runtime::undo_learning_on_refusal(write_unit& unit, std::int64_t character_id, learned_undo learned)
	{
		if (learned.spells.empty() && learned.professions.empty() && learned.recipes.empty())
		{
			return;
		}
		world_runtime* const runtime = this;
		persistence_completion earlier = std::move(unit.on_refused);
		unit.on_refused = [runtime, character_id, learned = std::move(learned), earlier]()
		{
			if (earlier)
			{
				earlier(); // the bag first: the charge comes back before the book is told
			}
			runtime->withdraw_learning(character_id, learned);
		};
		unit.atomic = true;
	}

	void world_runtime::withdraw_learning(std::int64_t character_id, const learned_undo& learned)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return; // offline: the next load reads the book the database kept
		}
		if (!learned.spells.empty())
		{
			hb::shared::net::spell_forgotten forgotten;
			for (const int spell_id : learned.spells)
			{
				std::erase(session->known_spells, spell_id);
				forgotten.spell_ids.push_back(static_cast<std::uint16_t>(spell_id));
			}
			if (std::ranges::find(learned.spells, session->cast_spell_id) != learned.spells.end() &&
			    !has_spell(*session, session->cast_spell_id))
			{
				cancel_cast(*session, hb::shared::net::notice_code::spell_not_known, m_now_seconds);
			}
			session->conn.queue_message(forgotten.serialize());
		}
		for (const std::int64_t profession_id : learned.professions)
		{
			std::erase_if(session->professions, [profession_id](const hb::shared::net::profession_skill_entry& held)
			              { return held.profession_id == profession_id; });
			session->professions_unsaved.erase(static_cast<std::uint16_t>(profession_id));
		}
		if (!learned.professions.empty())
		{
			send_profession_skills(*session);
		}
		std::set<std::int64_t> books;
		for (const std::int64_t recipe_id : learned.recipes)
		{
			std::erase(session->known_recipe_ids, recipe_id);
			if (const recipe_definition* recipe = m_recipes.find(recipe_id))
			{
				books.insert(recipe->profession_id);
			}
		}
		for (const std::int64_t profession_id : books)
		{
			// a profession forgotten above has no book to show
			if (learned_profession(*session, profession_id) != nullptr && profession_has_private_recipes(profession_id))
			{
				send_known_recipes(*session, profession_id, hb::shared::net::recipe_learned_how::sync, 0);
			}
		}
		log::warning("refusals: character {} forgot {} spell(s), {} profession(s) and {} recipe(s) a refused unit taught",
		             character_id, learned.spells.size(), learned.professions.size(), learned.recipes.size());
	}

	void world_runtime::undo_piles_on_refusal(write_unit& unit, std::uint32_t first_id)
	{
		const std::uint32_t end_id = m_next_ground_item_id;
		if (end_id == first_id)
		{
			return;
		}
		world_runtime* const runtime = this;
		persistence_completion earlier = std::move(unit.on_refused);
		unit.on_refused = [runtime, first_id, end_id, earlier]()
		{
			for (std::uint32_t id = first_id; id != end_id; ++id)
			{
				const bool present = std::ranges::any_of(runtime->m_ground_items,
				                                         [id](const ground_item& pile) { return pile.instance_id == id; });
				if (present)
				{
					// its insert never landed; a pile already picked up went with its own unit
					runtime->forget_ground_item(id);
					runtime->broadcast_ground_item_vanished(id);
				}
			}
			if (earlier)
			{
				earlier();
			}
		};
		unit.atomic = true;
	}

} // namespace hb::server
