#include "in_game_screen.h"

#include "lang.h"

#include "shared/net/protocol.h"

#include <array>
#include <string>
#include <utility>
#include <vector>

// The in-game screen's friends and ignores (HB-0563): the social lists from the wire into the book the chat dialog's
// Social tab reads, the tab's requests out, each answer to the tab (or the status feed when the window is shut), and
// the online notice. Members in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	namespace
	{
		// the reasons a social_result carries, in social_reason order; one lang id per list (an ok names what was done)
		constexpr std::size_t social_reason_count = static_cast<std::size_t>(net::social_reason::try_again) + 1;
		constexpr std::array<std::string_view, social_reason_count> friends_result_ids{
			"chat.social.result.friends.added",         "chat.social.result.friends.no_such_character",
			"chat.social.result.friends.already_listed", "chat.social.result.friends.not_listed",
			"chat.social.result.friends.list_full",     "chat.social.result.friends.self",
			"chat.social.result.friends.other_faction", "chat.social.result.friends.traveler",
			"chat.social.result.bad_value",             "chat.social.result.friends.try_again"};
		// an ignore is open to every side, so other_faction and traveler never answer one; they read as the friends' lines
		constexpr std::array<std::string_view, social_reason_count> ignores_result_ids{
			"chat.social.result.ignores.added",         "chat.social.result.ignores.no_such_character",
			"chat.social.result.ignores.already_listed", "chat.social.result.ignores.not_listed",
			"chat.social.result.ignores.list_full",     "chat.social.result.ignores.self",
			"chat.social.result.friends.other_faction", "chat.social.result.friends.traveler",
			"chat.social.result.bad_value",             "chat.social.result.ignores.try_again"};
		constexpr std::string_view id_friends_removed = "chat.social.result.friends.removed";
		constexpr std::string_view id_ignores_removed = "chat.social.result.ignores.removed";
		constexpr std::string_view id_friend_online = "chat.social.notice.online";
	} // namespace

	void in_game_screen::wire_social()
	{
		m_social.m_viewer_traveler = [this]() { return m_player.get_faction() == game::faction::traveler; };
		m_social.m_on_add = [this](social_kind list, const std::string& name)
		{
			if (!m_networked)
			{
				return; // the lists live on the server; a local test has nowhere to keep them
			}
			net::social_add_request request;
			request.kind = list;
			request.name = name;
			m_connection.queue(request.serialize());
		};
		m_social.m_on_remove = [this](social_kind list, const std::string& name)
		{
			if (!m_networked)
			{
				return;
			}
			net::social_remove_request request;
			request.kind = list;
			request.name = name;
			m_connection.queue(request.serialize());
		};
		m_social.m_on_audience = [this](social_visibility_field field, social_visibility choice)
		{
			if (!m_networked)
			{
				return;
			}
			net::social_visibility_set request;
			request.field = static_cast<std::uint8_t>(field);
			request.value = static_cast<std::uint8_t>(choice);
			m_connection.queue(request.serialize());
		};
	}

	std::string_view in_game_screen::social_result_id(const net::social_result& result)
	{
		const bool friends = result.kind == social_kind::friends;
		if (result.reason == net::social_reason::ok && result.operation == net::social_operation::remove)
		{
			return friends ? id_friends_removed : id_ignores_removed;
		}
		const auto reason = static_cast<std::size_t>(result.reason);
		if (reason >= social_reason_count)
		{
			// a reason newer than this client reads as a refused value
			return friends_result_ids[static_cast<std::size_t>(net::social_reason::bad_value)];
		}
		return friends ? friends_result_ids[reason] : ignores_result_ids[reason];
	}

	void in_game_screen::handle_social_list(const net::social_list& list)
	{
		std::vector<std::string> ignored(list.ignores.begin(), list.ignores.end());
		m_social.set_lists(list.friends, std::move(ignored), list.visibility);
		// a friend's dot in the Messages tab follows the same presence
		for (const friend_presence_entry& listed : list.friends)
		{
			m_chat.whispers().set_online(listed.name, listed.online != 0);
		}
	}

	void in_game_screen::handle_friend_presence(const net::friend_presence& pushed)
	{
		for (const friend_presence_entry& changed : pushed.entries)
		{
			// the notice is for a friend coming online, never for the list that arrives at world entry
			if (m_social.apply_presence(changed) && m_context.game.friend_online_notice)
			{
				m_status_feed.push(status_kind::info, id_friend_online, {changed.name});
			}
			m_chat.whispers().set_online(changed.name, changed.online != 0);
		}
	}

	void in_game_screen::handle_social_result(const net::social_result& result)
	{
		const bool refused = result.reason != net::social_reason::ok;
		if (result.operation == net::social_operation::set_visibility)
		{
			// an accepted choice is confirmed by the fresh list; a refused one is client/server drift, said once
			if (refused)
			{
				m_status_feed.push(status_kind::warning, social_result_id(result));
			}
			return;
		}
		const std::string_view id = social_result_id(result);
		std::string text = lang::localized(id);
		lang::inject(text, "{0}", result.name);
		m_social.set_answer(result.kind, std::move(text), refused);
		// the Social tab shows the answer over its add field; with the window shut it goes to the status feed
		if (!m_dialogs.is_open(dialog_id::chat))
		{
			m_status_feed.push(refused ? status_kind::warning : status_kind::info, id, {result.name});
		}
	}

} // namespace hb::client
