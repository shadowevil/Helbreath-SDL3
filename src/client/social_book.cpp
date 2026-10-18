#include "social_book.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace hb::client
{

	namespace
	{
		// a name order that ignores case, as character names do
		bool name_before(std::string_view left, std::string_view right)
		{
			return std::ranges::lexicographical_compare(left, right, [](char a, char b)
			{
				return std::tolower(static_cast<unsigned char>(a)) < std::tolower(static_cast<unsigned char>(b));
			});
		}
	} // namespace

	void social_book::sort_friends()
	{
		// online first, then by name, so the friends who can answer lead the list
		std::ranges::stable_sort(m_friends, [](const friend_presence_entry& left, const friend_presence_entry& right)
		{
			if ((left.online != 0) != (right.online != 0))
			{
				return left.online != 0;
			}
			return name_before(left.name, right.name);
		});
	}

	void social_book::set_lists(std::vector<friend_presence_entry> friends, std::vector<std::string> ignored,
	                            const std::array<social_visibility, social_visibility_field_count>& audience)
	{
		m_friends = std::move(friends);
		m_ignored = std::move(ignored);
		m_audience = audience;
		sort_friends();
		std::ranges::sort(m_ignored, name_before);
		++m_revision;
	}

	std::size_t social_book::friend_index(std::string_view name) const
	{
		for (std::size_t index = 0; index < m_friends.size(); ++index)
		{
			if (hb::shared::ascii::iequals(m_friends[index].name, name))
			{
				return index;
			}
		}
		return not_found;
	}

	bool social_book::apply_presence(const friend_presence_entry& presence)
	{
		const std::size_t index = friend_index(presence.name);
		if (index == not_found)
		{
			return false; // a push for a name no longer listed (removed while it was in flight)
		}
		const bool came_online = presence.online != 0 && m_friends[index].online == 0;
		m_friends[index] = presence;
		sort_friends();
		++m_revision;
		return came_online;
	}

	void social_book::set_answer(social_kind list, std::string text, bool refused)
	{
		m_answer.list = list;
		m_answer.text = std::move(text);
		m_answer.refused = refused;
		++m_answer.serial;
		++m_revision;
	}

	std::size_t social_book::count(social_kind list) const
	{
		return list == social_kind::friends ? m_friends.size() : m_ignored.size();
	}

	bool social_book::is_ignored(std::string_view name) const
	{
		return std::ranges::any_of(m_ignored, [name](const std::string& listed)
		{
			return hb::shared::ascii::iequals(listed, name);
		});
	}

	void social_book::request_add(social_kind list, const std::string& name) const
	{
		if (m_on_add)
		{
			m_on_add(list, name);
		}
	}

	void social_book::request_remove(social_kind list, const std::string& name) const
	{
		if (m_on_remove)
		{
			m_on_remove(list, name);
		}
	}

	void social_book::request_audience(social_visibility_field field, social_visibility choice)
	{
		m_audience[static_cast<std::size_t>(field)] = choice;
		++m_revision;
		if (m_on_audience)
		{
			m_on_audience(field, choice);
		}
	}

} // namespace hb::client
