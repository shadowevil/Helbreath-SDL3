#include "whisper_book.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

	std::size_t whisper_book::index_of(std::string_view name) const
	{
		for (std::size_t index = 0; index < m_conversations.size(); ++index)
		{
			if (hb::shared::ascii::iequals(m_conversations[index].name, name))
			{
				return index;
			}
		}
		return not_found;
	}

	void whisper_book::record(std::string_view name, std::string text, bool own, std::string clock)
	{
		std::size_t index = index_of(name);
		if (index == not_found)
		{
			conversation fresh;
			fresh.name = std::string(name);
			m_conversations.push_back(std::move(fresh));
			index = m_conversations.size() - 1;
		}
		// newest activity leads the list
		std::rotate(m_conversations.begin(), m_conversations.begin() + static_cast<std::ptrdiff_t>(index),
		            m_conversations.begin() + static_cast<std::ptrdiff_t>(index) + 1);
		conversation& talk = m_conversations.front();
		talk.name = std::string(name); // the server's spelling wins over a typed one
		talk.last_clock = clock;
		talk.lines.push_back(line{std::move(text), own, std::move(clock)});
		if (talk.lines.size() > max_lines)
		{
			talk.lines.pop_front();
		}
		if (!own)
		{
			++talk.unread;
		}
		++talk.revision;
		if (m_conversations.size() > max_conversations)
		{
			m_conversations.pop_back();
		}
		++m_revision;
	}

	std::size_t whisper_book::ensure(std::string_view name)
	{
		const std::size_t index = index_of(name);
		if (index != not_found)
		{
			return index;
		}
		conversation fresh;
		fresh.name = std::string(name);
		m_conversations.insert(m_conversations.begin(), std::move(fresh));
		if (m_conversations.size() > max_conversations)
		{
			m_conversations.pop_back();
		}
		++m_revision;
		return 0;
	}

	void whisper_book::set_online(std::string_view name, bool online)
	{
		const std::size_t index = index_of(name);
		if (index == not_found || m_conversations[index].online == online)
		{
			return;
		}
		m_conversations[index].online = online;
		++m_revision;
	}

	void whisper_book::mark_read(std::string_view name)
	{
		const std::size_t index = index_of(name);
		if (index == not_found || m_conversations[index].unread == 0)
		{
			return;
		}
		m_conversations[index].unread = 0;
		++m_revision;
	}

	void whisper_book::clear()
	{
		m_conversations.clear();
		++m_revision;
	}

	int whisper_book::total_unread() const
	{
		int total = 0;
		for (const conversation& talk : m_conversations)
		{
			total += talk.unread;
		}
		return total;
	}

	std::vector<std::string> whisper_book::take_presence_query_names()
	{
		std::vector<std::string> names;
		const std::size_t count = std::min(m_conversations.size(), hb::shared::net::max_whisper_presence_names);
		names.reserve(count);
		for (std::size_t index = 0; index < count; ++index)
		{
			names.push_back(m_conversations[index].name);
		}
		// the ones past the cap get no answer: an unknown state shows offline, never a stale online
		for (std::size_t index = count; index < m_conversations.size(); ++index)
		{
			if (m_conversations[index].online)
			{
				m_conversations[index].online = false;
				++m_revision;
			}
		}
		return names;
	}

} // namespace hb::client
