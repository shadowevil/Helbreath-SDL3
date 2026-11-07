#include "pending_entries.h"

#include <algorithm>
#include <utility>

namespace hb::server
{

	void pending_entries::reserve(pending_entry entry)
	{
		// a re-issued enter-game for the same account supersedes the stale reservation
		std::erase_if(m_entries, [&entry](const pending_entry& existing)
		              { return existing.account_id == entry.account_id; });
		m_entries.push_back(std::move(entry));
	}

	std::optional<pending_entry> pending_entries::claim(std::string_view ticket)
	{
		const auto found = std::ranges::find(m_entries, ticket, &pending_entry::ticket);
		if (found == m_entries.end())
		{
			return std::nullopt;
		}
		pending_entry claimed = std::move(*found);
		m_entries.erase(found);
		return claimed;
	}

	const pending_entry* pending_entries::find(std::string_view ticket) const
	{
		const auto found = std::ranges::find(m_entries, ticket, &pending_entry::ticket);
		return found == m_entries.end() ? nullptr : &*found;
	}

	void pending_entries::cancel(std::string_view ticket)
	{
		std::erase_if(m_entries, [ticket](const pending_entry& entry) { return entry.ticket == ticket; });
	}

	std::size_t pending_entries::cancel_account(std::int64_t account_id)
	{
		return std::erase_if(m_entries, [account_id](const pending_entry& entry) { return entry.account_id == account_id; });
	}

	bool pending_entries::has_account(std::int64_t account_id) const
	{
		return std::ranges::any_of(m_entries,
		                           [account_id](const pending_entry& entry)
		                           { return entry.account_id == account_id; });
	}

	bool pending_entries::has_character(std::int64_t character_id) const
	{
		return std::ranges::any_of(m_entries,
		                           [character_id](const pending_entry& entry)
		                           { return entry.character_id == character_id; });
	}

	std::size_t pending_entries::sweep(double now_seconds)
	{
		return std::erase_if(m_entries, [now_seconds](const pending_entry& entry)
		                     { return entry.deadline_seconds <= now_seconds; });
	}

} // namespace hb::server
