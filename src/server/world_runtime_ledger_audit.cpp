#include "world_runtime.h"

#include "persistence_character.h"
#include "persistence_ledger.h"
#include "persistence_player.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// HB-0889: the stack ledger's server-wide audit and orphan sweep (contract sect. 4.10). Each read is a job on the
// persistence queue, so it sees every unit queued before it and nothing after; the database sums, the tick folds.
// Ledger-only in grace and enforce alike: no stack is ever changed here. A cycle always finishes, so the sweep runs.

namespace hb::server
{

	void world_runtime::step_ledger_audit()
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		if (m_ledger_audit_closed)
		{
			return;
		}
		if (cycle.job != ledger_audit_job::none)
		{
			if (m_now_seconds - cycle.job_since >= ledger_audit_job_timeout_seconds)
			{
				expire_ledger_audit_job();
			}
			return;
		}
		if (m_now_seconds < cycle.resume_at)
		{
			return;
		}
		if (!cycle.running)
		{
			cycle.running = true;
			cycle.listed = false;
			cycle.swept_held = false;
			cycle.types.clear();
			cycle.tries.clear();
			cycle.list_tries = 0;
			cycle.rewrite_wait_since.reset();
			cycle.orphan_kinds = {ledger_holder::bag, ledger_holder::storage, ledger_holder::letter, ledger_holder::buyback};
			cycle.orphan_holders = 0;
			cycle.orphan_balances = 0;
			cycle.orphan_units = 0;
		}
		if (!cycle.listed)
		{
			enqueue_ledger_audit_types();
			return;
		}
		if (!cycle.types.empty() && !m_ledger_rewrite.empty())
		{
			// A refused re-write is backing off: the table does not yet hold what the mirror does. Wait, but not for good.
			if (!cycle.rewrite_wait_since.has_value())
			{
				cycle.rewrite_wait_since = m_now_seconds;
			}
			if (m_now_seconds - *cycle.rewrite_wait_since < ledger_audit_rewrite_wait_max_seconds)
			{
				return;
			}
			log::warning("ledger: a refused re-write has held the audit {} s - {} type(s) wait for the next cycle",
			             ledger_audit_rewrite_wait_max_seconds, cycle.types.size());
			cycle.types.clear();
		}
		cycle.rewrite_wait_since.reset();
		if (!cycle.types.empty())
		{
			const std::int64_t item_id = cycle.types.front();
			cycle.types.pop_front();
			enqueue_ledger_audit_type(item_id);
			return;
		}
		if (!cycle.swept_held)
		{
			cycle.swept_held = true;
			sweep_held_orphans();
		}
		if (!cycle.orphan_kinds.empty())
		{
			const ledger_holder kind = cycle.orphan_kinds.front();
			cycle.orphan_kinds.pop_front();
			enqueue_ledger_orphan_sweep(kind);
			return;
		}
		end_ledger_audit_cycle();
	}

	std::uint64_t world_runtime::start_ledger_audit_job(ledger_audit_job job, std::int64_t item_id)
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		cycle.job = job;
		cycle.job_type = item_id;
		cycle.job_since = m_now_seconds;
		return ++cycle.job_serial;
	}

	bool world_runtime::end_ledger_audit_job(std::uint64_t serial)
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		if (serial != cycle.job_serial || cycle.job == ledger_audit_job::none)
		{
			return false; // given up on already: a later read has its place
		}
		cycle.job = ledger_audit_job::none;
		return !m_ledger_audit_closed;
	}

	void world_runtime::expire_ledger_audit_job()
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		const ledger_audit_job lost = cycle.job;
		log::warning("ledger: an audit read has had no answer for {} s - given up on", ledger_audit_job_timeout_seconds);
		cycle.job = ledger_audit_job::none;
		++cycle.job_serial; // its completion, should it still come, counts for nothing
		if (lost == ledger_audit_job::types)
		{
			retry_ledger_audit_types();
		}
		else if (lost == ledger_audit_job::type)
		{
			retry_ledger_audit_type(cycle.job_type);
		}
		// a lost orphan read: that kind waits for the next cycle
	}

	void world_runtime::enqueue_ledger_audit_types()
	{
		const std::uint64_t serial = start_ledger_audit_job(ledger_audit_job::types);
		world_runtime* const owner = this;
		m_persistence.enqueue(read_job{
			std::string(job_ledger_audit_types),
			[owner, serial](hb::shared::db::connection& connection) -> persistence_completion
			{
				// `owner` is only copied into the completion, which runs on the tick. A throw past the read is a failure.
				std::optional<std::vector<std::int64_t>> types;
				try
				{
					connection_row_source source(connection);
					types = read_ledger_audit_types(source);
				}
				catch (const std::exception& error)
				{
					log::error("ledger: the audit's type list read threw: {}", error.what());
				}
				return [owner, serial, types = std::move(types)]() { owner->finish_ledger_audit_types(serial, types); };
			}});
	}

	void world_runtime::enqueue_ledger_audit_type(std::int64_t item_id)
	{
		const std::uint64_t serial = start_ledger_audit_job(ledger_audit_job::type, item_id);
		world_runtime* const owner = this;
		const std::uint64_t refusals = m_ledger_refusals;
		m_persistence.enqueue(read_job{
			std::string(job_ledger_audit_type),
			[owner, serial, item_id, refusals](hb::shared::db::connection& connection) -> persistence_completion
			{
				std::optional<ledger_audit_finding> finding;
				try
				{
					connection_row_source source(connection);
					finding = read_ledger_audit_type(source, item_id);
				}
				catch (const std::exception& error)
				{
					log::error("ledger: the audit read of item {} threw: {}", item_id, error.what());
				}
				return [owner, serial, item_id, refusals, finding = std::move(finding)]()
				{ owner->finish_ledger_audit_type(serial, item_id, refusals, finding); };
			}});
	}

	void world_runtime::enqueue_ledger_orphan_sweep(ledger_holder kind)
	{
		const std::uint64_t serial = start_ledger_audit_job(ledger_audit_job::orphans);
		world_runtime* const owner = this;
		const std::int64_t earliest_opening = ledger_earliest_opening();
		// A holder loaded now may be written after the read: its rows as read could be stale, so it is left alone.
		std::set<std::int64_t> loaded = m_ledger.loaded_of(kind);
		const std::uint64_t writes = m_write_serial;
		m_persistence.enqueue(read_job{
			std::string(job_ledger_orphans),
			[owner, serial, kind, earliest_opening, writes,
			 loaded = std::move(loaded)](hb::shared::db::connection& connection) mutable -> persistence_completion
			{
				std::optional<ledger_orphan_read> read;
				try
				{
					connection_row_source source(connection);
					read = read_ledger_orphans(source, kind, earliest_opening);
				}
				catch (const std::exception& error)
				{
					log::error("ledger: the orphan sweep read threw: {}", error.what());
				}
				// the job runs once: what it captured moves on into the completion
				return [owner, serial, kind, writes, loaded = std::move(loaded), read = std::move(read)]()
				{ owner->finish_ledger_orphan_sweep(serial, kind, loaded, writes, read); };
			}});
	}

	void world_runtime::finish_ledger_audit_types(std::uint64_t serial,
	                                              const std::optional<std::vector<std::int64_t>>& types)
	{
		if (!end_ledger_audit_job(serial))
		{
			return;
		}
		ledger_audit_cycle& cycle = m_ledger_audit;
		if (!types.has_value())
		{
			log::warning("ledger: the audit's type list could not be read");
			retry_ledger_audit_types();
			return;
		}
		cycle.listed = true;
		cycle.types.assign(types->begin(), types->end());
	}

	void world_runtime::finish_ledger_audit_type(std::uint64_t serial, std::int64_t item_id,
	                                             std::uint64_t refusals_at_enqueue,
	                                             const std::optional<ledger_audit_finding>& finding)
	{
		if (!end_ledger_audit_job(serial))
		{
			return;
		}
		// A refused ledger write reached the tick while the read was queued: a later unit may have counted its delta,
		// so this read may show a drift the re-write is about to close. Read the type again once that has landed.
		if (!finding.has_value() || refusals_at_enqueue != m_ledger_refusals)
		{
			if (!finding.has_value())
			{
				log::warning("ledger: the audit of item {} could not be read", item_id);
			}
			retry_ledger_audit_type(item_id);
			return;
		}
		if (finding->drift() != 0)
		{
			post_ledger_drift(*finding);
		}
	}

	void world_runtime::retry_ledger_audit_type(std::int64_t item_id)
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		const int tries = ++cycle.tries[item_id];
		if (tries >= ledger_audit_type_tries_max)
		{
			log::warning("ledger: the audit of item {} gave up after {} tries this cycle - it is read again next cycle",
			             item_id, tries);
			return;
		}
		cycle.types.push_front(item_id);
		cycle.resume_at = m_now_seconds + ledger_refusal_backoff_seconds;
	}

	void world_runtime::retry_ledger_audit_types()
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		const int tries = ++cycle.list_tries;
		if (tries >= ledger_audit_type_tries_max)
		{
			log::warning("ledger: the audit's type list gave up after {} tries - this cycle only sweeps", tries);
			cycle.listed = true;
			cycle.types.clear();
			return;
		}
		cycle.resume_at = m_now_seconds + ledger_refusal_backoff_seconds; // the list is queued again then
	}

	void world_runtime::post_ledger_drift(const ledger_audit_finding& finding)
	{
		const std::int64_t drift = finding.drift();
		// More minted than destroyed and held: units left with no sink, so the sink takes them. Fewer: units appeared
		// with no source, so the source takes them. Either way the next audit reads 0.
		const ledger_account counter =
			drift > 0 ? sink_account(ledger_sink::adjustment) : source_account(ledger_source::adjustment);
		const std::int64_t raise = drift > 0 ? drift : -drift;
		const ledger_key key{.account = counter, .item_id = finding.item_id};
		const std::int64_t after = m_ledger.balance(key) + raise;
		const std::int64_t now = ledger_now_db();
		write_unit unit = atomic_unit(unit_ledger_audit);
		m_ledger.set_balance(key, after);
		unit.ops.push_back(balance_row_write(key, after, now));
		unit.ledger.push_back({.holder_kind = static_cast<std::int64_t>(counter.kind), .holder_id = counter.id,
		                       .item_id = finding.item_id, .delta = raise});
		unit.ops.push_back(ledger_audit_insert(m_ledger_audit_ids.take(), finding, now));
		log::warning("ledger: audit item {}: minted {} destroyed {} held {} drift {} - the {} adjustment takes {}",
		             finding.item_id, finding.minted, finding.destroyed, finding.held, drift,
		             drift > 0 ? "sink" : "source", raise);
		m_persistence.enqueue(std::move(unit));
	}

	void world_runtime::burn_orphan_holder(write_unit& unit, ledger_account account)
	{
		bool burned = false;
		for (const auto& [item_id, quantity] : m_ledger.balances_of(account))
		{
			ledger_apply(unit, account, sink_account(ledger_sink::holder_gone), static_cast<int>(item_id), quantity);
			++m_ledger_audit.orphan_balances;
			m_ledger_audit.orphan_units += quantity;
			burned = true;
		}
		if (burned)
		{
			++m_ledger_audit.orphan_holders;
		}
	}

	bool world_runtime::ledger_balance_predates(const stored_balance& balance, std::int64_t created_at) const
	{
		const auto opened = m_ledger_types.find(balance.key.item_id);
		const std::optional<std::int64_t> opened_at =
			opened != m_ledger_types.end() ? std::optional<std::int64_t>(opened->second) : std::nullopt;
		return balance_predates_holder(balance, created_at, opened_at);
	}

	std::int64_t world_runtime::ledger_earliest_opening() const
	{
		std::int64_t earliest = std::numeric_limits<std::int64_t>::max();
		for (const auto& [item_id, opened_at] : m_ledger_types)
		{
			earliest = std::min(earliest, opened_at);
		}
		return earliest;
	}

	bool world_runtime::burn_predating_balances(write_unit& unit, const std::vector<stored_balance>& balances,
	                                            ledger_account holder, std::int64_t created_at)
	{
		std::int64_t burned = 0;
		std::int64_t units = 0;
		for (const stored_balance& stored : balances)
		{
			if (stored.key.account != holder || !ledger_balance_predates(stored, created_at))
			{
				continue;
			}
			const std::int64_t held = m_ledger.balance(stored.key);
			const std::size_t posted = unit.ledger.size();
			ledger_apply(unit, holder, sink_account(ledger_sink::holder_gone), static_cast<int>(stored.key.item_id), held);
			if (unit.ledger.size() > posted)
			{
				// HB-0891: the holder side (ledger_apply's first) keeps the row's time if the burn is refused
				unit.ledger[posted].stamp_kept = true;
				unit.ledger[posted].stamp_before = stored.updated_at;
			}
			++burned;
			units += held;
		}
		if (burned > 0)
		{
			log::warning("ledger: {} {} was created at {} but holds {} balance(s) ({} unit(s)) written over {} s before - a "
			             "reused id; burned to holder_gone", holder.kind == ledger_holder::bag ? "character" : "account",
			             holder.id, created_at, burned, units, ledger_reused_id_margin_seconds);
		}
		return burned > 0;
	}

	void world_runtime::sweep_held_orphans()
	{
		write_unit unit = atomic_unit(unit_ledger_audit);
		std::unordered_set<std::int64_t> piles;
		for (const ground_item& pile : m_ground_items)
		{
			piles.insert(static_cast<std::int64_t>(pile.instance_id));
		}
		for (const std::int64_t id : m_ledger.holders_of(ledger_holder::ground_pile))
		{
			if (!piles.contains(id))
			{
				burn_orphan_holder(unit, {.kind = ledger_holder::ground_pile, .id = id});
			}
		}
		for (const std::int64_t id : m_ledger.holders_of(ledger_holder::treasury))
		{
			if (!m_town_treasuries.contains(static_cast<hb::shared::game::faction>(id)))
			{
				burn_orphan_holder(unit, {.kind = ledger_holder::treasury, .id = id});
			}
		}
		if (!unit.ops.empty())
		{
			m_persistence.enqueue(std::move(unit));
		}
	}

	bool world_runtime::ledger_sweep_skips(ledger_account account, const std::set<std::int64_t>& loaded_at_enqueue,
	                                       std::uint64_t writes_at_enqueue) const
	{
		// Loaded then or now: it may have been written after the read, so the rows read could be stale.
		if (loaded_at_enqueue.contains(account.id) || m_ledger.is_loaded(account))
		{
			return true;
		}
		if (account.kind != ledger_holder::bag)
		{
			return false;
		}
		// An entry that read the same rows burns them itself (a reserved preload), or one has come and gone since
		// (a unit of it queued after the read was): either way this burn would count them twice.
		return m_pending.has_character(account.id) || written_since(account.id, writes_at_enqueue);
	}

	void world_runtime::finish_ledger_orphan_sweep(std::uint64_t serial, ledger_holder kind,
	                                               const std::set<std::int64_t>& loaded_at_enqueue,
	                                               std::uint64_t writes_at_enqueue,
	                                               const std::optional<ledger_orphan_read>& read)
	{
		if (!end_ledger_audit_job(serial))
		{
			return;
		}
		if (!read.has_value())
		{
			log::warning("ledger: the orphan sweep of holder kind {} could not be read - it waits for the next cycle",
			             static_cast<std::int64_t>(kind));
			return;
		}
		const auto untouched = [&](ledger_account account)
		{ return account.kind == kind && !ledger_sweep_skips(account, loaded_at_enqueue, writes_at_enqueue); };
		std::set<ledger_account> gone;
		for (const stored_balance& stored : read->gone)
		{
			if (untouched(stored.key.account))
			{
				m_ledger.set_balance(stored.key, stored.quantity);
				gone.insert(stored.key.account);
			}
		}
		std::map<ledger_account, std::vector<stored_balance>> suspects;
		for (const stored_balance& stored : read->suspects)
		{
			if (untouched(stored.key.account) && read->created_at.contains(stored.key.account.id))
			{
				suspects[stored.key.account].push_back(stored);
			}
		}
		if (gone.empty() && suspects.empty())
		{
			return;
		}
		write_unit unit = atomic_unit(unit_ledger_audit);
		std::vector<std::int64_t> characters;
		for (const ledger_account account : gone)
		{
			m_ledger.mark_loaded(account);
			burn_orphan_holder(unit, account);
			m_ledger.forget_holder(account); // gone for good; a refusal leaves its rows for the next sweep
			if (account.kind == ledger_holder::bag)
			{
				characters.push_back(account.id);
			}
		}
		for (const auto& [account, balances] : suspects)
		{
			// only the rows from before the holder was created; its own stay in the table, never loaded here
			m_ledger.mark_loaded(account);
			for (const stored_balance& stored : balances)
			{
				m_ledger.set_balance(stored.key, stored.quantity);
			}
			const bool burned =
				burn_predating_balances(unit, balances, account, read->created_at.at(account.id));
			m_ledger.forget_holder(account); // its next load reads the table as the unit leaves it
			if (burned && account.kind == ledger_holder::bag)
			{
				characters.push_back(account.id); // a suspect whose rows all prove its own is not written
			}
		}
		// Counted as each burned character's write: a preload read queued before this burn has read the rows it
		// removes, so answer_preload reads that character again behind it.
		if (unit.ops.empty())
		{
			return;
		}
		enqueue_characters_unit(std::move(unit), characters);
		if (!characters.empty())
		{
			prune_character_writes(std::move(characters), m_write_serial);
		}
	}

	void world_runtime::prune_character_writes(std::vector<std::int64_t> characters, std::uint64_t serial)
	{
		// R10 (b): a swept character's entry would otherwise stay for the run. Completions apply in queue order, so by
		// this one every barrier queued before `serial` has been answered; an entry still at `serial` then decides
		// nothing a later barrier would not decide the same way without it.
		m_persistence.enqueue(read_job{
			std::string(job_write_prune),
			[this, characters = std::move(characters), serial](hb::shared::db::connection&) -> persistence_completion
			{
				// `this` is only copied into the completion, which runs on the tick (R5).
				return [this, characters, serial] { forget_character_writes(characters, serial); };
			}});
	}

	void world_runtime::forget_character_writes(const std::vector<std::int64_t>& characters, std::uint64_t serial)
	{
		for (const std::int64_t character : characters)
		{
			const auto found = m_character_last_write.find(character);
			if (found != m_character_last_write.end() && found->second == serial)
			{
				m_character_last_write.erase(found); // a later write keeps its entry
			}
		}
	}

	void world_runtime::end_ledger_audit_cycle()
	{
		ledger_audit_cycle& cycle = m_ledger_audit;
		if (cycle.orphan_holders > 0)
		{
			log::info("ledger: orphan sweep - {} holder(s) gone, {} balance(s), {} unit(s) to holder_gone",
			          cycle.orphan_holders, cycle.orphan_balances, cycle.orphan_units);
		}
		cycle.running = false;
		cycle.resume_at = m_now_seconds + static_cast<double>(m_ledger_audit_minutes) * hb::shared::units::seconds_per_minute;
	}

	void world_runtime::raise_ground_ids_past_balances()
	{
		for (const std::int64_t id : m_ledger.holders_of(ledger_holder::ground_pile))
		{
			const auto named = static_cast<std::uint32_t>(id);
			if (named >= m_next_ground_item_id)
			{
				m_next_ground_item_id = named + 1;
			}
		}
	}

} // namespace hb::server
