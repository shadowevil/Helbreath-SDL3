#include "stack_ledger.h"

#include "shared/util/self_test.h"

#include <limits>

namespace hb::server
{

	std::int64_t cause_of(ledger_source reason)
	{
		return static_cast<std::int64_t>(reason);
	}

	std::int64_t cause_of(ledger_sink reason)
	{
		return ledger_sink_cause_base + static_cast<std::int64_t>(reason);
	}

	std::int64_t cause_of(ledger_move_kind kind)
	{
		return ledger_move_cause_base + static_cast<std::int64_t>(kind);
	}

	ledger_account source_account(ledger_source reason)
	{
		return {.kind = ledger_holder::world_source, .id = static_cast<std::int64_t>(reason)};
	}

	ledger_account sink_account(ledger_sink reason)
	{
		return {.kind = ledger_holder::world_sink, .id = static_cast<std::int64_t>(reason)};
	}

	bool is_world_account(ledger_account account)
	{
		return account.kind == ledger_holder::world_source || account.kind == ledger_holder::world_sink;
	}

	void stack_ledger::mark_loaded(ledger_account account)
	{
		m_loaded.insert(account);
	}

	void stack_ledger::mark_globals_loaded()
	{
		m_globals_loaded = true;
	}

	bool stack_ledger::is_loaded(ledger_account account) const
	{
		const bool global = account.kind == ledger_holder::ground_pile || account.kind == ledger_holder::treasury ||
		                    is_world_account(account);
		return global ? m_globals_loaded : m_loaded.contains(account);
	}

	std::int64_t stack_ledger::balance(const ledger_key& key) const
	{
		const auto found = m_balances.find(key);
		return found != m_balances.end() ? found->second : 0;
	}

	void stack_ledger::set_balance(const ledger_key& key, std::int64_t quantity)
	{
		if (quantity == 0)
		{
			m_balances.erase(key);
			return;
		}
		m_balances[key] = quantity;
	}

	std::vector<std::pair<std::int64_t, std::int64_t>> stack_ledger::balances_of(ledger_account account) const
	{
		std::vector<std::pair<std::int64_t, std::int64_t>> held;
		const ledger_key first{.account = account, .item_id = std::numeric_limits<std::int64_t>::min()};
		for (auto at = m_balances.lower_bound(first); at != m_balances.end() && at->first.account == account; ++at)
		{
			held.emplace_back(at->first.item_id, at->second);
		}
		return held;
	}

	void stack_ledger::forget_holder(ledger_account account)
	{
		const ledger_key first{.account = account, .item_id = std::numeric_limits<std::int64_t>::min()};
		auto at = m_balances.lower_bound(first);
		while (at != m_balances.end() && at->first.account == account)
		{
			at = m_balances.erase(at);
		}
		m_loaded.erase(account);
	}

	std::vector<std::int64_t> stack_ledger::holders_of(ledger_holder kind) const
	{
		std::vector<std::int64_t> holders;
		const ledger_key first{.account = {.kind = kind, .id = std::numeric_limits<std::int64_t>::min()},
		                       .item_id = std::numeric_limits<std::int64_t>::min()};
		for (auto at = m_balances.lower_bound(first); at != m_balances.end() && at->first.account.kind == kind; ++at)
		{
			if (holders.empty() || holders.back() != at->first.account.id)
			{
				holders.push_back(at->first.account.id);
			}
		}
		return holders;
	}

	std::set<std::int64_t> stack_ledger::loaded_of(ledger_holder kind) const
	{
		std::set<std::int64_t> loaded;
		const ledger_account first{.kind = kind, .id = std::numeric_limits<std::int64_t>::min()};
		for (auto at = m_loaded.lower_bound(first); at != m_loaded.end() && at->kind == kind; ++at)
		{
			loaded.insert(at->id);
		}
		return loaded;
	}

#ifdef DEF_CLAUDE_TESTING
	bool stack_ledger::self_test()
	{
		hb::shared::util::self_test_checks check;
		constexpr std::int64_t character = 41;
		constexpr std::int64_t gold = 1;
		constexpr std::int64_t arrows = 77;
		constexpr std::int64_t held_gold = 500;
		constexpr std::int64_t held_arrows = 20;
		stack_ledger ledger;
		const ledger_account bag{.kind = ledger_holder::bag, .id = character};
		const ledger_account other{.kind = ledger_holder::bag, .id = character + 1};
		check(!ledger.is_loaded(bag) && !ledger.is_loaded(source_account(ledger_source::opening)),
		      "stack ledger: nothing is loaded at first");
		ledger.mark_loaded(bag);
		ledger.mark_globals_loaded();
		ledger.set_balance({bag, gold}, held_gold);
		ledger.set_balance({bag, arrows}, held_arrows);
		ledger.set_balance({other, gold}, held_gold);
		check(ledger.is_loaded(bag) && !ledger.is_loaded(other) &&
		          ledger.is_loaded({.kind = ledger_holder::ground_pile, .id = 1}) &&
		          ledger.balances_of(bag).size() == 2 && ledger.balance({bag, gold}) == held_gold,
		      "stack ledger: a loaded holder lists its balances; globals load together");
		check(ledger.holders_of(ledger_holder::bag) == std::vector<std::int64_t>{character, character + 1} &&
		          ledger.loaded_of(ledger_holder::bag) == std::set<std::int64_t>{character} &&
		          ledger.holders_of(ledger_holder::letter).empty(),
		      "stack ledger: a kind's holders with a balance, once each, and its loaded holders");
		ledger.set_balance({bag, arrows}, 0);
		check(ledger.balance({bag, arrows}) == 0 && ledger.balances_of(bag).size() == 1,
		      "stack ledger: a balance set to 0 is erased (absence is 0)");
		ledger.forget_holder(bag);
		check(!ledger.is_loaded(bag) && ledger.balances_of(bag).empty() && ledger.balance({other, gold}) == held_gold,
		      "stack ledger: forgetting a holder drops only its own balances");
		check(cause_of(ledger_source::adjustment) == 17 && cause_of(ledger_sink::ammo) == 107 &&
		          cause_of(ledger_move_kind::tax) == 207 && cause_of(ledger_move_kind::store) == 208 &&
		          cause_of(ledger_move_kind::take) == 209,
		      "stack ledger: causes keep their stored ranges (source, 100 + sink, 200 + move; HB-0896 store 208, take 209)");
		return check.ok();
	}
#endif

} // namespace hb::server
