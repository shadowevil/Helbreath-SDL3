#include "world_runtime.h"

#include "persistence_ledger.h"
#include "persistence_player.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// HB-0887: the stackable ledger. Each stackable move posts both sides' balances in its own unit; once per pass the
// settle checks each touched stack. Grace adopts a mismatch, enforce resets the stack.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	namespace
	{
		[[nodiscard]] std::string_view holder_name(ledger_holder kind)
		{
			switch (kind)
			{
			case ledger_holder::bag:
				return "bag";
			case ledger_holder::storage:
				return "storage";
			case ledger_holder::letter:
				return "letter";
			case ledger_holder::ground_pile:
				return "ground pile";
			case ledger_holder::buyback:
				return "buy-back";
			case ledger_holder::treasury:
				return "treasury";
			case ledger_holder::world_source:
				return "source";
			case ledger_holder::world_sink:
				return "sink";
			}
			return "unknown";
		}
	} // namespace

	// --- accounts ---

	bool world_runtime::is_ledgered_type(int item_id) const
	{
		return m_ledger_types.contains(item_id);
	}

	ledger_account world_runtime::bag_of(std::int64_t character_id)
	{
		return {.kind = ledger_holder::bag, .id = character_id};
	}

	ledger_account world_runtime::letter_of(std::int64_t letter_id)
	{
		return {.kind = ledger_holder::letter, .id = letter_id};
	}

	ledger_account world_runtime::storage_of(std::int64_t account_id)
	{
		return {.kind = ledger_holder::storage, .id = account_id};
	}

	ledger_account world_runtime::ground_of(std::uint32_t instance_id)
	{
		return {.kind = ledger_holder::ground_pile, .id = static_cast<std::int64_t>(instance_id)};
	}

	ledger_account world_runtime::buyback_of(std::int64_t row_id)
	{
		return {.kind = ledger_holder::buyback, .id = row_id};
	}

	ledger_account world_runtime::treasury_of(hb::shared::game::faction town)
	{
		return {.kind = ledger_holder::treasury, .id = static_cast<std::int64_t>(town)};
	}

	// --- postings ---

	void world_runtime::ledger_mint(write_unit& unit, ledger_account to, int item_id, std::int64_t quantity,
	                                ledger_source reason)
	{
		ledger_post(unit, source_account(reason), to, item_id, quantity, cause_of(reason));
	}

	void world_runtime::ledger_burn(write_unit& unit, ledger_account from, int item_id, std::int64_t quantity,
	                                ledger_sink reason)
	{
		ledger_post(unit, from, sink_account(reason), item_id, quantity, cause_of(reason));
	}

	void world_runtime::ledger_move(write_unit& unit, ledger_account from, ledger_account to, int item_id,
	                                std::int64_t quantity, ledger_move_kind kind)
	{
		ledger_post(unit, from, to, item_id, quantity, cause_of(kind));
	}

	void world_runtime::ledger_post(write_unit& unit, ledger_account from, ledger_account to, int item_id,
	                                std::int64_t quantity, std::int64_t cause)
	{
		if (quantity <= 0 || !is_ledgered_type(item_id))
		{
			return;
		}
		for (const ledger_account side : {from, to})
		{
			if (!m_ledger.is_loaded(side))
			{
				// An absolute balance needs the one it replaces: nothing is posted, and the other side's check adopts.
				log::error("ledger: {} {} is not loaded - {} of item {} not posted (cause {})", holder_name(side.kind),
				           side.id, quantity, item_id, cause);
				for (const ledger_account other : {from, to})
				{
					if (!is_world_account(other) && m_ledger.is_loaded(other))
					{
						ledger_touch(other, item_id, cause);
					}
				}
				return;
			}
		}
		ledger_apply(unit, from, to, item_id, quantity);
		for (const ledger_account side : {from, to})
		{
			if (!is_world_account(side))
			{
				ledger_touch(side, item_id, cause);
			}
		}
	}

	void world_runtime::ledger_apply(write_unit& unit, ledger_account from, ledger_account to, int item_id,
	                                 std::int64_t quantity)
	{
		const std::int64_t now = ledger_now_db();
		const ledger_key from_key{.account = from, .item_id = item_id};
		const ledger_key to_key{.account = to, .item_id = item_id};
		// A source counts what it minted; any other giver passes on only what it held, so a posting never mints.
		// The receiver's settle check then records the units that arrived beyond it.
		const std::int64_t from_before = m_ledger.balance(from_key);
		const bool minting = from.kind == ledger_holder::world_source;
		const std::int64_t moved = minting ? quantity : std::min(from_before, quantity);
		if (moved <= 0)
		{
			return;
		}
		if (moved < quantity)
		{
			log::warning("ledger: {} {} held {} of item {} but gave {} - {} posted", holder_name(from.kind), from.id,
			             from_before, item_id, quantity, moved);
		}
		const std::int64_t from_after = minting ? from_before + moved : from_before - moved;
		const std::int64_t to_before = m_ledger.balance(to_key);
		const std::int64_t to_after = to_before + moved;
		m_ledger.set_balance(from_key, from_after);
		m_ledger.set_balance(to_key, to_after);
		// Side by side, two upserts of one shape go to the database as one statement (R7).
		unit.ops.push_back(balance_row_write(from_key, from_after, ledger_written_at(from_key, now)));
		unit.ops.push_back(balance_row_write(to_key, to_after, ledger_written_at(to_key, now)));
		unit.ledger.push_back({.holder_kind = static_cast<std::int64_t>(from.kind), .holder_id = from.id,
		                       .item_id = item_id, .delta = from_after - from_before});
		unit.ledger.push_back({.holder_kind = static_cast<std::int64_t>(to.kind), .holder_id = to.id,
		                       .item_id = item_id, .delta = to_after - to_before});
		unit.atomic = true;
	}

	std::optional<std::int64_t> world_runtime::ledger_written_at(const ledger_key& key, std::int64_t now) const
	{
		const auto kept = m_ledger_kept_stamps.find(key);
		if (kept == m_ledger_kept_stamps.end() || m_ledger_stamp_settles.contains(key))
		{
			return now;
		}
		return kept->second;
	}

	void world_runtime::finish_ledger_stamp_settles(const std::vector<std::pair<ledger_key, std::uint64_t>>& settles)
	{
		for (const auto& [key, token] : settles)
		{
			const auto found = m_ledger_stamp_settles.find(key);
			if (found == m_ledger_stamp_settles.end() || found->second != token)
			{
				continue; // refused (its undo cleared the token) or superseded by a later settle
			}
			// landed: the balance is the holder's own now
			m_ledger_stamp_settles.erase(found);
			m_ledger_kept_stamps.erase(key);
		}
	}

	bool world_runtime::ledger_covers(ledger_account from, int item_id, std::int64_t quantity, std::int64_t cause)
	{
		if (quantity <= 0 || !is_ledgered_type(item_id) || !m_ledger.is_loaded(from))
		{
			return true;
		}
		const ledger_key key{.account = from, .item_id = item_id};
		const std::int64_t held = m_ledger.balance(key);
		if (held >= quantity)
		{
			return true;
		}
		write_unit unit = atomic_unit(unit_ledger_settle);
		correct_ledger(unit, key, ledger_actual(from, item_id).value_or(held), ledger_check_point::overdraft, cause);
		std::vector<std::int64_t> characters;
		if (from.kind == ledger_holder::bag)
		{
			characters.push_back(from.id);
		}
		enqueue_characters_unit(std::move(unit), characters);
		return false;
	}

	std::int64_t world_runtime::ledger_spendable(const client_session& session, int item_id, std::int64_t held) const
	{
		const ledger_account bag = bag_of(session.character_id);
		if (!is_ledgered_type(item_id) || !m_ledger.is_loaded(bag))
		{
			return held;
		}
		return std::min(held, m_ledger.balance({.account = bag, .item_id = item_id}));
	}

	void world_runtime::ledger_touch(ledger_account account, int item_id, std::int64_t cause)
	{
		if (!is_ledgered_type(item_id) || is_world_account(account))
		{
			return;
		}
		std::int64_t& held = m_ledger_touched[{.account = account, .item_id = item_id}];
		if (cause != 0)
		{
			held = cause; // the latest cause in flight names the correction
		}
	}

	void world_runtime::ledger_touch_bag(const client_session& session)
	{
		const ledger_account bag = bag_of(session.character_id);
		if (m_ledger_types.empty() || !m_ledger.is_loaded(bag))
		{
			return;
		}
		for (const hb::shared::net::inventory_item& held : session.inventory)
		{
			ledger_touch(bag, static_cast<int>(held.item_id));
		}
		for (const auto& [item_id, balance] : m_ledger.balances_of(bag))
		{
			ledger_touch(bag, static_cast<int>(item_id)); // a stack the bag no longer shows
		}
	}

	// --- the settle and a refusal ---

	void world_runtime::settle_ledger()
	{
		std::erase_if(m_ledger_untrusted, [this](const ledger_key& key) { return !m_ledger.is_loaded(key.account); });
		std::erase_if(m_ledger_kept_stamps, [this](const auto& kept) { return !m_ledger.is_loaded(kept.first.account); });
		std::erase_if(m_ledger_stamp_settles,
		              [this](const auto& settle) { return !m_ledger.is_loaded(settle.first.account); });
		if (m_now_seconds < m_ledger_settle_after)
		{
			return; // backing off after a refused settle or rewrite; what is touched waits
		}
		if (!m_ledger_rewrite.empty())
		{
			enqueue_ledger_rewrite(std::exchange(m_ledger_rewrite, {}));
			for (const auto& [character_id, leaving] : m_ledger_leaving)
			{
				if (!leaving.armed)
				{
					arm_ledger_forget(character_id); // its re-write is queued now: the barrier waits for it
				}
			}
		}
		if (m_ledger_touched.empty())
		{
			return;
		}
		write_unit unit = atomic_unit(unit_ledger_settle);
		const std::map<ledger_key, std::int64_t> touched = std::move(m_ledger_touched);
		m_ledger_touched.clear();
		std::vector<std::int64_t> characters;
		// HB-0890: an untrusted key is settled once (adopted or found equal), then trusted again. An adopted one is
		// re-marked if this unit is refused, unless its holder was loaded again since (key -> load generation now).
		std::map<ledger_key, std::uint64_t> adopted;
		// HB-0891: a kept-time key this settle adopts -> its token; the barrier behind the unit says whether it landed
		std::vector<std::pair<ledger_key, std::uint64_t>> stamp_settles;
		for (const auto& [key, cause] : touched)
		{
			if (!m_ledger.is_loaded(key.account))
			{
				continue;
			}
			const std::optional<std::int64_t> actual = ledger_actual(key.account, static_cast<int>(key.item_id));
			if (!actual.has_value())
			{
				continue;
			}
			const bool posted = *actual != m_ledger.balance(key);
			if (posted)
			{
				std::uint64_t token = 0;
				if (m_ledger_kept_stamps.contains(key))
				{
					token = ++m_ledger_stamp_serial;
					m_ledger_stamp_settles[key] = token; // before the correction: its write is stamped now
					stamp_settles.emplace_back(key, token);
				}
				const std::size_t posted_before = unit.ledger.size();
				correct_ledger(unit, key, *actual, ledger_check_point::stack_change, cause);
				// HB-0891: the token rides only this correction's own postings on the key, so only its refusal clears it
				for (std::size_t at = posted_before; token != 0 && at < unit.ledger.size(); ++at)
				{
					ledger_delta& posting = unit.ledger[at];
					if (posting.holder_kind == static_cast<std::int64_t>(key.account.kind) &&
					    posting.holder_id == key.account.id && posting.item_id == key.item_id)
					{
						posting.stamp_settle = token;
					}
				}
				if (key.account.kind == ledger_holder::bag)
				{
					characters.push_back(key.account.id);
				}
			}
			if (m_ledger_untrusted.erase(key) > 0 && posted)
			{
				adopted[key] = ledger_load_generation(key.account);
			}
		}
		world_runtime* const owner = this;
		unit.on_refused = [owner, adopted]()
		{
			++owner->m_ledger_refusals; // HB-0889: an audit read that overlapped it is read again
			owner->m_ledger_settle_after = owner->m_now_seconds + ledger_refusal_backoff_seconds;
			// the adoption did not land: its undo put the balances back, so they stay untrusted
			for (const auto& [key, generation] : adopted)
			{
				if (owner->m_ledger.is_loaded(key.account) && owner->ledger_load_generation(key.account) == generation)
				{
					owner->m_ledger_untrusted.insert(key);
				}
			}
		};
		enqueue_characters_unit(std::move(unit), characters);
		if (!stamp_settles.empty())
		{
			// The read IS the barrier: it completes after the settle landed, or after its refusal's undo ran.
			m_persistence.enqueue(read_job{
				std::string(job_ledger_stamp),
				[owner, stamp_settles](hb::shared::db::connection&) -> persistence_completion
				{ return [owner, stamp_settles]() { owner->finish_ledger_stamp_settles(stamp_settles); }; }});
		}
	}

	void world_runtime::undo_ledger_postings(const std::vector<ledger_delta>& postings)
	{
		++m_ledger_refusals; // HB-0889: an audit read that overlapped the refusal is read again
		std::set<ledger_key> rewrite;
		for (auto posting = postings.rbegin(); posting != postings.rend(); ++posting)
		{
			const ledger_key key{.account = {.kind = static_cast<ledger_holder>(posting->holder_kind), .id = posting->holder_id},
			                     .item_id = posting->item_id};
			if (!m_ledger.is_loaded(key.account))
			{
				continue;
			}
			m_ledger.set_balance(key, std::max<std::int64_t>(0, m_ledger.balance(key) - posting->delta));
			// HB-0891: the row is back as the table holds it, its own write time included
			if (posting->stamp_kept)
			{
				m_ledger_kept_stamps[key] = posting->stamp_before;
			}
			const auto settling = m_ledger_stamp_settles.find(key);
			if (posting->stamp_settle != 0 && settling != m_ledger_stamp_settles.end() &&
			    settling->second == posting->stamp_settle)
			{
				m_ledger_stamp_settles.erase(settling); // the adoption did not land: the key keeps its time
			}
			rewrite.insert(key);
			ledger_touch(key.account, static_cast<int>(key.item_id));
		}
		// Enqueued now, beside the on_refused fix that runs next: a later unit may have written values that still
		// counted the refused postings.
		enqueue_ledger_rewrite(std::move(rewrite));
	}

	void world_runtime::distrust_on_refusal(write_unit& unit)
	{
		std::set<ledger_key> keys;
		for (const ledger_delta& posting : unit.ledger)
		{
			const ledger_account account{.kind = static_cast<ledger_holder>(posting.holder_kind), .id = posting.holder_id};
			if (!is_world_account(account))
			{
				keys.insert({.account = account, .item_id = posting.item_id});
			}
		}
		if (keys.empty())
		{
			return;
		}
		// Runs after undo_ledger_postings has put the balances back and touched them, before this pass's settle.
		world_runtime* const owner = this;
		persistence_completion earlier = std::move(unit.on_refused);
		unit.on_refused = [owner, keys, earlier]()
		{
			if (earlier)
			{
				earlier();
			}
			owner->m_ledger_untrusted.insert(keys.begin(), keys.end());
		};
	}

	void world_runtime::enqueue_ledger_rewrite(std::set<ledger_key> keys)
	{
		if (keys.empty())
		{
			return;
		}
		write_unit unit = atomic_unit(unit_ledger_settle);
		const std::int64_t now = ledger_now_db();
		std::vector<std::int64_t> characters;
		std::erase_if(keys, [this](const ledger_key& key) { return !m_ledger.is_loaded(key.account); });
		if (keys.empty())
		{
			return; // the holder left the mirror: its 0 would delete rows the table still holds
		}
		for (const ledger_key& key : keys)
		{
			unit.ops.push_back(balance_row_write(key, m_ledger.balance(key), ledger_written_at(key, now)));
			if (key.account.kind == ledger_holder::bag)
			{
				characters.push_back(key.account.id);
			}
		}
		// Refused too: the keys wait for the next settle past the back-off, written then with the mirror's values.
		world_runtime* const owner = this;
		unit.on_refused = [owner, keys]()
		{
			++owner->m_ledger_refusals; // HB-0889
			owner->m_ledger_rewrite.insert(keys.begin(), keys.end());
			owner->m_ledger_settle_after = owner->m_now_seconds + ledger_refusal_backoff_seconds;
		};
		enqueue_characters_unit(std::move(unit), characters);
	}

	// --- what a holder holds ---

	std::optional<std::int64_t> world_runtime::ledger_actual(ledger_account account, int item_id) const
	{
		switch (account.kind)
		{
		case ledger_holder::bag:
			return ledger_bag_actual(account.id, item_id);
		case ledger_holder::letter:
			return ledger_letter_actual(account.id, item_id);
		case ledger_holder::ground_pile:
			return ledger_ground_actual(static_cast<std::uint32_t>(account.id), item_id);
		case ledger_holder::buyback:
			return ledger_buyback_actual(account.id, item_id);
		case ledger_holder::treasury:
			return ledger_treasury_actual(account.id, item_id);
		case ledger_holder::storage:
			return ledger_storage_actual(account.id, item_id);
		case ledger_holder::world_source:
		case ledger_holder::world_sink:
			return std::nullopt;
		}
		return std::nullopt;
	}

	std::optional<std::int64_t> world_runtime::ledger_bag_actual(std::int64_t character_id, int item_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return ledger_bag_units(*session, item_id);
	}

	std::int64_t world_runtime::ledger_bag_units(const client_session& session, int item_id)
	{
		std::int64_t held = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			const bool carried = item.location == location_inventory || item.location == location_equipped;
			if (carried && static_cast<int>(item.item_id) == item_id && !session.item_affixes.contains(item.id))
			{
				held += static_cast<std::int64_t>(item.quantity);
			}
		}
		return held;
	}

	std::optional<std::int64_t> world_runtime::ledger_letter_actual(std::int64_t letter_id, int item_id) const
	{
		for (const client_session& session : m_clients)
		{
			if (!session.entered || !session.mail_loaded)
			{
				continue;
			}
			const auto letter = std::ranges::find_if(session.mail, [letter_id](const mail_letter_record& held)
			                                         { return held.id == letter_id; });
			if (letter == session.mail.end())
			{
				continue;
			}
			std::int64_t held = item_id == m_items.gold_item_id() ? letter->gold : 0;
			for (const mail_attachment& attached : letter->attachments)
			{
				if (static_cast<int>(attached.item.item_id) == item_id && !attached.affix.has_value())
				{
					held += static_cast<std::int64_t>(attached.item.quantity);
				}
			}
			return held;
		}
		return std::nullopt;
	}

	std::int64_t world_runtime::ledger_ground_actual(std::uint32_t instance_id, int item_id) const
	{
		const auto pile = std::ranges::find_if(m_ground_items, [instance_id](const ground_item& held)
		                                       { return held.instance_id == instance_id; });
		if (pile == m_ground_items.end() || pile->item_id != item_id || pile->affix.has_value())
		{
			return 0; // gone, or never this type
		}
		return pile->quantity;
	}

	std::optional<std::int64_t> world_runtime::ledger_buyback_actual(std::int64_t row_id, int item_id) const
	{
		for (const client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			const auto pooled = std::ranges::find_if(session.buyback_pool, [row_id](const buyback_pool_row& held)
			                                         { return held.id == row_id; });
			if (pooled == session.buyback_pool.end())
			{
				continue;
			}
			const bool stack = pooled->item_id == item_id && !pooled->affix.has_value() && pooled->uiid == item_uiid::none;
			return stack ? pooled->quantity : 0;
		}
		return std::nullopt; // its seller is not here (or the row was bought back whole)
	}

	std::optional<std::int64_t> world_runtime::ledger_treasury_actual(std::int64_t faction, int item_id) const
	{
		if (item_id != m_items.gold_item_id())
		{
			return std::nullopt;
		}
		const auto held = m_town_treasuries.find(static_cast<hb::shared::game::faction>(faction));
		return held != m_town_treasuries.end() ? held->second.gold : 0;
	}

	std::optional<std::int64_t> world_runtime::ledger_storage_actual(std::int64_t account_id, int item_id) const
	{
		const auto held = m_warehouses.find(account_id);
		if (held == m_warehouses.end())
		{
			return std::nullopt; // not loaded: nobody here to count it
		}
		std::int64_t units = 0;
		held->second.for_each_list([&units, item_id](const std::vector<warehouse_row>& rows, std::optional<std::int64_t>)
		{
			for (const warehouse_row& row : rows)
			{
				if (static_cast<int>(row.item.item_id) == item_id && !row.affix.has_value())
				{
					units += static_cast<std::int64_t>(row.item.quantity);
				}
			}
		});
		return units;
	}

	const world_runtime::client_session* world_runtime::ledger_holder_session(ledger_account account) const
	{
		if (account.kind == ledger_holder::bag)
		{
			return find_session_by_character(account.id);
		}
		for (const client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			if (account.kind == ledger_holder::storage && session.account_id == account.id)
			{
				return &session; // HB-0896: any character of the account names the warehouse's holder
			}
			const bool holds_letter = account.kind == ledger_holder::letter &&
			                          std::ranges::any_of(session.mail, [&account](const mail_letter_record& held)
			                                              { return held.id == account.id; });
			const bool holds_row = account.kind == ledger_holder::buyback &&
			                       std::ranges::any_of(session.buyback_pool, [&account](const buyback_pool_row& held)
			                                           { return held.id == account.id; });
			if (holds_letter || holds_row)
			{
				return &session;
			}
		}
		return nullptr;
	}

	// --- a correction ---

	void world_runtime::correct_ledger(write_unit& unit, const ledger_key& key, std::int64_t actual,
	                                   ledger_check_point point, std::int64_t cause, client_session* entering)
	{
		const std::int64_t now = ledger_now_db();
		const std::int64_t ledger = m_ledger.balance(key);
		const int item_id = static_cast<int>(key.item_id);
		stack_correction row;
		row.id = m_stack_correction_ids.take();
		const client_session* holder = entering != nullptr ? entering : ledger_holder_session(key.account);
		std::string who = "nobody";
		if (holder != nullptr)
		{
			row.account_id = holder->account_id;
			row.character_id = holder->character_id;
			if (holder->connection_id > 0)
			{
				row.connection_id = holder->connection_id;
			}
			who = std::format("'{}' (character {})", holder->name, holder->character_id);
		}
		row.key = key;
		row.actual_quantity = actual;
		row.ledger_quantity = ledger;
		row.check_point = point;
		if (cause > 0)
		{
			row.cause = cause;
		}
		row.corrected_at = now;
		// HB-0890: a balance a refused entry opening put back may be a reused id's; the stack is never set to it
		// HB-0891: nor a key still holding a refused burn's kept balance - the mark can be cleared by an equal settle, the
		// kept time only by an adoption that landed, so a reused id's units are never granted into the stack
		row.is_enforced = m_ledger_enforce && !m_ledger_untrusted.contains(key) && !m_ledger_kept_stamps.contains(key) &&
		                  enforce_stack(unit, key, ledger, entering);
		// Not enforced (grace, or the stack could not be set): the ledger adopts what the holder holds now, so the
		// same key is not corrected again next pass.
		std::int64_t held_now = actual;
		if (!row.is_enforced && m_ledger_enforce)
		{
			held_now = key.account.kind == ledger_holder::bag && entering != nullptr
			               ? ledger_bag_units(*entering, item_id)
			               : ledger_actual(key.account, item_id).value_or(actual);
		}
		if (!row.is_enforced && held_now > ledger)
		{
			ledger_apply(unit, source_account(ledger_source::adjustment), key.account, item_id, held_now - ledger);
		}
		else if (!row.is_enforced && ledger > held_now)
		{
			ledger_apply(unit, key.account, sink_account(ledger_sink::adjustment), item_id, ledger - held_now);
		}
		unit.ops.push_back(stack_correction_insert(row));
		if (row.is_enforced && row.account_id.has_value())
		{
			unit.ops.push_back(stack_flag_event_insert(m_flag_event_ids.take(), *row.account_id, row.character_id, row.id,
			                                           row.connection_id, now));
		}
		log::warning("ledger: {} {} {} item {}: actual {} ledger {} at check point {} (cause {}) - {}", who,
		             holder_name(key.account.kind), key.account.id, item_id, actual, ledger,
		             static_cast<std::int64_t>(point), cause,
		             row.is_enforced ? "the stack is set to the ledger" : "the ledger adopted the stack");
	}

	bool world_runtime::enforce_stack(write_unit& unit, const ledger_key& key, std::int64_t target,
	                                  client_session* entering)
	{
		switch (key.account.kind)
		{
		case ledger_holder::bag:
			return enforce_bag_stack(unit, entering != nullptr ? entering : find_session_by_character(key.account.id),
			                         static_cast<int>(key.item_id), target);
		case ledger_holder::ground_pile:
			return enforce_ground_stack(unit, static_cast<std::uint32_t>(key.account.id), target);
		case ledger_holder::buyback:
			return enforce_buyback_stack(unit, key.account.id, target);
		case ledger_holder::treasury:
			return enforce_treasury_stack(unit, key.account.id, target);
		case ledger_holder::storage:
		case ledger_holder::letter:
		case ledger_holder::world_source:
		case ledger_holder::world_sink:
			return false; // a letter's rows are not reset in this build: the ledger adopts
		}
		return false;
	}

	bool world_runtime::enforce_bag_stack(write_unit& unit, client_session* session, int item_id, std::int64_t target)
	{
		const item_definition* def = m_items.definition_of(item_id);
		if (session == nullptr || def == nullptr)
		{
			return false;
		}
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		std::int64_t change = target - ledger_bag_units(*session, item_id);
		while (change < 0)
		{
			const auto stack = std::ranges::find_if(session->inventory,
			                                        [session, item_id](const hb::shared::net::inventory_item& held)
			                                        {
				                                        const bool carried = held.location == location_inventory ||
				                                                             held.location == location_equipped;
				                                        return carried && static_cast<int>(held.item_id) == item_id &&
				                                               !session->item_affixes.contains(held.id);
			                                        });
			if (stack == session->inventory.end())
			{
				break;
			}
			const std::int64_t taken = std::min<std::int64_t>(-change, static_cast<std::int64_t>(stack->quantity));
			change += taken;
			keep_or_remove_owned_stack(*session, stack, static_cast<int>(stack->quantity - taken), stamp, unit,
			                           item_departure::removed);
		}
		if (change > 0)
		{
			static_cast<void>(grant_item(*session, *def, static_cast<int>(change), def->max_durability, m_item_ids,
			                             stamp, unit, item_origin::granted));
		}
		send_inventory_snapshot(*session); // silent: the bag simply shows what it holds
		return ledger_bag_units(*session, item_id) == target; // a full bag takes less: the ledger then adopts
	}

	bool world_runtime::enforce_ground_stack(write_unit& unit, std::uint32_t instance_id, std::int64_t target)
	{
		const auto pile = std::ranges::find_if(m_ground_items, [instance_id](const ground_item& held)
		                                       { return held.instance_id == instance_id; });
		if (pile == m_ground_items.end())
		{
			return false;
		}
		const std::int64_t map_id = pile->map_id;
		if (target <= 0)
		{
			unit.ops.push_back(ground_row_remove(static_cast<std::int64_t>(instance_id)));
			forget_ground_item(instance_id);
			broadcast_ground_item_vanished(instance_id);
			return true;
		}
		pile->quantity = static_cast<int>(target);
		unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(instance_id), {{"quantity", target}}));
		broadcast_ground_item_vanished(instance_id);
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_id == map_id)
			{
				stream_ground_items(observer); // shown again under its own id with the quantity it holds
			}
		}
		return true;
	}

	bool world_runtime::enforce_buyback_stack(write_unit& unit, std::int64_t row_id, std::int64_t target)
	{
		for (client_session& session : m_clients)
		{
			const auto pooled = std::ranges::find_if(session.buyback_pool, [row_id](const buyback_pool_row& held)
			                                         { return held.id == row_id; });
			if (!session.entered || pooled == session.buyback_pool.end())
			{
				continue;
			}
			if (target <= 0)
			{
				unit.ops.push_back(buyback_row_remove(row_id));
				session.buyback_pool.erase(pooled);
			}
			else
			{
				pooled->quantity = static_cast<int>(target);
				unit.ops.push_back(buyback_row_update(row_id, {{"quantity", target}}));
			}
			if (session.shop_id != 0)
			{
				send_shop_state(session);
			}
			return true;
		}
		return false;
	}

	bool world_runtime::enforce_treasury_stack(write_unit& unit, std::int64_t faction, std::int64_t target)
	{
		const auto town = static_cast<hb::shared::game::faction>(faction);
		m_town_treasuries[town].gold = std::max<std::int64_t>(0, target);
		deposit_town_gold(town, 0, unit); // the treasury's absolute values
		return true;
	}

	// --- opening and loads ---

	void world_runtime::open_ledger_holder(write_unit& unit, ledger_account account,
	                                       const std::map<std::int64_t, std::int64_t>& actual, client_session* entering)
	{
		std::set<std::int64_t> types;
		for (const auto& [item_id, held] : actual)
		{
			types.insert(item_id);
		}
		for (const auto& [item_id, held] : m_ledger.balances_of(account))
		{
			types.insert(item_id);
		}
		for (const std::int64_t type : types)
		{
			const int item_id = static_cast<int>(type);
			const ledger_key key{.account = account, .item_id = type};
			const std::int64_t balance = m_ledger.balance(key);
			const auto found = actual.find(type);
			const std::int64_t held = found != actual.end() ? found->second : 0;
			if (!is_ledgered_type(item_id))
			{
				if (balance > 0)
				{
					ledger_apply(unit, account, sink_account(ledger_sink::retired_type), item_id, balance);
				}
				continue;
			}
			if (held == balance)
			{
				continue;
			}
			if (ledger_opens_silently(account, item_id))
			{
				// HB-0893: a holder the world has not opened for this type yet: set to what it holds (a stale balance of
				// a type that left and came back retires first)
				settle_opening(unit, key, balance, held);
				log::info("ledger: {} {} opened with {} of item {} (balance was {})", holder_name(account.kind), account.id,
				          held, item_id, balance);
				continue;
			}
			correct_ledger(unit, key, held, ledger_check_point::world_entry, 0, entering);
		}
	}

	void world_runtime::check_entry_ledger(client_session& session, const std::vector<stored_balance>& balances,
	                                       write_unit& fixups,
	                                       std::optional<std::int64_t> created_at)
	{
		const ledger_account bag = bag_of(session.character_id);
		// A forget still waiting from the last leave is cancelled: the balances below replace the bag's and the pool's,
		// and its letters stay as the mirror kept them (check_letter_ledger skips a loaded letter).
		m_ledger_leaving.erase(session.character_id);
		// loaded again from the table below: a refusal of this entry's opening marks them afresh
		std::set<ledger_account> reloaded{bag};
		m_ledger.forget_holder(bag);
		for (const buyback_pool_row& pooled : session.buyback_pool)
		{
			m_ledger.forget_holder(buyback_of(pooled.id));
			reloaded.insert(buyback_of(pooled.id));
		}
		std::erase_if(m_ledger_untrusted, [&reloaded](const ledger_key& key) { return reloaded.contains(key.account); });
		// HB-0891: the table's own times come with the load
		std::erase_if(m_ledger_kept_stamps, [&reloaded](const auto& kept) { return reloaded.contains(kept.first.account); });
		std::erase_if(m_ledger_stamp_settles,
		              [&reloaded](const auto& settle) { return reloaded.contains(settle.first.account); });
		const std::uint64_t generation = ++m_ledger_load_serial;
		for (const ledger_account account : reloaded)
		{
			m_ledger_load_generations[account] = generation;
		}
		for (const stored_balance& stored : balances)
		{
			m_ledger.set_balance(stored.key, stored.quantity);
		}
		m_ledger.mark_loaded(bag);
		if (created_at.has_value())
		{
			// HB-0889: never trusted - a balance from before the character existed was a deleted one's under its id
			burn_predating_balances(fixups, balances, bag, *created_at);
		}
		std::map<std::int64_t, std::int64_t> actual;
		for (const hb::shared::net::inventory_item& held : session.inventory)
		{
			const bool carried = held.location == location_inventory || held.location == location_equipped;
			if (!carried || session.item_affixes.contains(held.id))
			{
				continue;
			}
			actual[static_cast<std::int64_t>(held.item_id)] += static_cast<std::int64_t>(held.quantity);
		}
		open_ledger_holder(fixups, bag, actual, &session);
		for (const buyback_pool_row& pooled : session.buyback_pool)
		{
			const ledger_account row = buyback_of(pooled.id);
			m_ledger.mark_loaded(row);
			std::map<std::int64_t, std::int64_t> pooled_actual;
			if (!pooled.affix.has_value() && pooled.uiid == item_uiid::none)
			{
				pooled_actual[pooled.item_id] = pooled.quantity;
			}
			open_ledger_holder(fixups, row, pooled_actual, &session);
		}
	}

	void world_runtime::ledger_adopt_letter(const mail_letter_record& letter)
	{
		const ledger_account account = letter_of(letter.id);
		if (m_ledger.is_loaded(account))
		{
			return;
		}
		m_ledger.mark_loaded(account);
		const int gold = m_items.gold_item_id();
		if (letter.gold > 0 && is_ledgered_type(gold))
		{
			m_ledger.set_balance({.account = account, .item_id = gold}, letter.gold);
		}
		for (const mail_attachment& attached : letter.attachments)
		{
			const auto type = static_cast<int>(attached.item.item_id);
			if (!attached.affix.has_value() && is_ledgered_type(type))
			{
				const ledger_key key{.account = account, .item_id = type};
				m_ledger.set_balance(key, m_ledger.balance(key) + static_cast<std::int64_t>(attached.item.quantity));
			}
		}
	}

	void world_runtime::ledger_forget_session(const client_session& session)
	{
		ledger_leaving& leaving = m_ledger_leaving[session.character_id];
		leaving.accounts.push_back(bag_of(session.character_id));
		for (const buyback_pool_row& pooled : session.buyback_pool)
		{
			leaving.accounts.push_back(buyback_of(pooled.id));
		}
		for (const mail_letter_record& letter : session.mail)
		{
			leaving.accounts.push_back(letter_of(letter.id));
		}
		// HB-0896: the account's storage goes with the last of its characters to leave
		if (m_ledger.is_loaded(storage_of(session.account_id)) && !account_has_other_session(session))
		{
			leaving.accounts.push_back(storage_of(session.account_id));
		}
		arm_ledger_forget(session.character_id);
	}

	void world_runtime::arm_ledger_forget(std::int64_t character_id)
	{
		const auto leaving = m_ledger_leaving.find(character_id);
		if (leaving == m_ledger_leaving.end() || leaving->second.armed)
		{
			return;
		}
		leaving->second.armed = true;
		// The read IS the barrier: on the writer, in queue order, it completes after every unit queued before it.
		const std::uint64_t barrier_serial = ++m_write_serial;
		world_runtime* const owner = this;
		m_persistence.enqueue(read_job{
			std::string(job_ledger_forget),
			[owner, character_id, barrier_serial](hb::shared::db::connection&) -> persistence_completion
			{
				// `owner` is only copied into the completion, which runs on the tick.
				return [owner, character_id, barrier_serial]() { owner->finish_ledger_forget(character_id, barrier_serial); };
			}});
	}

	void world_runtime::finish_ledger_forget(std::int64_t character_id, std::uint64_t barrier_serial)
	{
		const auto leaving = m_ledger_leaving.find(character_id);
		if (leaving == m_ledger_leaving.end())
		{
			return; // cancelled by a re-entry
		}
		leaving->second.armed = false;
		if (find_session_by_character(character_id) != nullptr)
		{
			m_ledger_leaving.erase(leaving); // back in play: the entry reloaded what it needs
			return;
		}
		if (written_since(character_id, barrier_serial))
		{
			arm_ledger_forget(character_id); // a later unit of it is in flight: wait for that one too
			return;
		}
		const std::vector<ledger_account>& accounts = leaving->second.accounts;
		const bool rewrite_waiting = std::ranges::any_of(m_ledger_rewrite, [&accounts](const ledger_key& key)
		                                                 { return std::ranges::find(accounts, key.account) != accounts.end(); });
		if (rewrite_waiting)
		{
			return; // a refused re-write is backing off: the settle re-arms this once it is queued again
		}
		for (const ledger_account account : accounts)
		{
			if (account.kind == ledger_holder::letter && ledger_holder_session(account) != nullptr)
			{
				continue; // returned to its sender, who is online and holds it now
			}
			if (account.kind == ledger_holder::storage && ledger_holder_session(account) != nullptr)
			{
				continue; // HB-0896: another character of the account came in meanwhile and holds the warehouse now
			}
			m_ledger.forget_holder(account);
			m_ledger_load_generations.erase(account);
		}
		m_ledger_leaving.erase(leaving);
	}

	std::uint64_t world_runtime::ledger_load_generation(ledger_account account) const
	{
		const auto found = m_ledger_load_generations.find(account);
		return found != m_ledger_load_generations.end() ? found->second : 0;
	}

	void world_runtime::check_letter_ledger(client_session& session, const std::vector<stored_balance>& balances)
	{
		write_unit unit = atomic_unit(unit_ledger_open);
		for (const mail_letter_record& letter : session.mail)
		{
			open_letter_ledger(unit, session, letter, balances);
		}
		enqueue_characters_unit(std::move(unit), {session.character_id});
	}

	void world_runtime::open_letter_ledger(write_unit& unit, client_session& session, const mail_letter_record& letter,
	                                       const std::vector<stored_balance>& balances)
	{
		const ledger_account account = letter_of(letter.id);
		if (m_ledger.is_loaded(account))
		{
			return; // made this run: the mirror is ahead of the table
		}
		for (const stored_balance& stored : balances)
		{
			if (stored.key.account == account)
			{
				m_ledger.set_balance(stored.key, stored.quantity);
			}
		}
		m_ledger.mark_loaded(account);
		std::map<std::int64_t, std::int64_t> actual;
		const auto gold = static_cast<std::int64_t>(m_items.gold_item_id());
		if (letter.gold > 0)
		{
			actual[gold] = letter.gold;
		}
		for (const mail_attachment& attached : letter.attachments)
		{
			if (!attached.affix.has_value())
			{
				actual[static_cast<std::int64_t>(attached.item.item_id)] += static_cast<std::int64_t>(attached.item.quantity);
			}
		}
		open_ledger_holder(unit, account, actual, &session);
	}

	void world_runtime::reread_letter_ledger(std::int64_t character_id, std::int64_t letter_id)
	{
		if (!m_ledger_letter_reads.insert(letter_id).second)
		{
			return; // one read per letter in flight
		}
		world_runtime* const owner = this;
		m_persistence.enqueue(read_job{
			std::string(job_ledger_letter_read),
			[owner, character_id, letter_id](hb::shared::db::connection& connection) -> persistence_completion
			{
				// In queue order: it sees every write queued before it. `owner` only goes into the completion.
				connection_row_source source(connection);
				std::optional<std::vector<stored_balance>> balances(std::in_place);
				if (!read_balances(source, ledger_holder::letter, {letter_id}, *balances))
				{
					balances.reset();
				}
				return [owner, character_id, letter_id, balances]()
				{ owner->finish_letter_ledger_read(character_id, letter_id, balances); };
			}});
	}

	void world_runtime::finish_letter_ledger_read(std::int64_t character_id, std::int64_t letter_id,
	                                              const std::optional<std::vector<stored_balance>>& balances)
	{
		m_ledger_letter_reads.erase(letter_id);
		if (!balances.has_value())
		{
			log::warning("ledger: letter {} balances could not be read again - its gold and stacks wait for the next "
			             "take", letter_id);
			return;
		}
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr || !session->mail_loaded)
		{
			return; // gone: the next inbox load reads it
		}
		const auto letter = std::ranges::find_if(session->mail, [letter_id](const mail_letter_record& held)
		                                         { return held.id == letter_id; });
		if (letter == session->mail.end())
		{
			return;
		}
		write_unit unit = atomic_unit(unit_ledger_open);
		open_letter_ledger(unit, *session, *letter, *balances);
		enqueue_characters_unit(std::move(unit), {character_id});
	}

} // namespace hb::server
