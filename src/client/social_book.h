#pragma once

#include "shared/net/protocol.h" // the social enums and the friend entry (HB-0563)
#include "shared/util/ascii.h"   // iequals - character names compare case-blind

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// THE SOCIAL LISTS (HB-0563): the viewer's friends and ignored players as the server last sent them, the viewer's own
// visibility choices, and the last answer to an add or remove. The chat dialog's Social tab reads it; the world screen
// fills it from the wire and sends what the tab asks for through the callbacks. The client filters nothing with it:
// the server never sends an ignored player's chat.
namespace hb::client
{

	using hb::shared::net::friend_presence_entry;
	using hb::shared::net::social_kind;
	using hb::shared::net::social_visibility;
	using hb::shared::net::social_visibility_field;
	using hb::shared::net::social_visibility_field_count;

	class social_book
	{
	public:
		// friend_index's answer for a name not on the friends list
		static constexpr std::size_t not_found = static_cast<std::size_t>(-1);

		// The last answer to an add or remove, kept for the tab's inline line. `text` is already localized.
		struct answer
		{
			social_kind list = social_kind::friends;
			std::string text;
			bool refused = false;
			std::uint64_t serial = 0; // moves with every answer, so the tab sees a repeat of the same text
		};

		// --- from the wire ---
		// The whole of both lists and the viewer's choices; friends are kept online first, then by name.
		void set_lists(std::vector<friend_presence_entry> friends, std::vector<std::string> ignored,
		               const std::array<social_visibility, social_visibility_field_count>& audience);
		// A friend's presence moved. True when an offline friend just came online (the online notice).
		bool apply_presence(const friend_presence_entry& presence);
		void set_answer(social_kind list, std::string text, bool refused);

		// --- what the tab reads ---
		[[nodiscard]] const std::vector<friend_presence_entry>& friends() const { return m_friends; }
		[[nodiscard]] const std::vector<std::string>& ignored() const { return m_ignored; }
		[[nodiscard]] std::size_t count(social_kind list) const;
		[[nodiscard]] bool is_ignored(std::string_view name) const;
		[[nodiscard]] social_visibility choice(social_visibility_field field) const
		{
			return m_audience[static_cast<std::size_t>(field)];
		}
		[[nodiscard]] const answer& last_answer() const { return m_answer; }
		// true for a traveler, who keeps no friends list (ignoring is open to everyone)
		[[nodiscard]] bool traveler() const { return m_viewer_traveler && m_viewer_traveler(); }
		// moves on any change the tab shows
		[[nodiscard]] std::uint64_t revision() const { return m_revision; }

		// --- what the tab asks for (the world screen sends them) ---
		void request_add(social_kind list, const std::string& name) const;
		void request_remove(social_kind list, const std::string& name) const;
		// the choice shows at once; the server's next list confirms it
		void request_audience(social_visibility_field field, social_visibility choice);

		std::function<void(social_kind list, const std::string& name)> m_on_add;
		std::function<void(social_kind list, const std::string& name)> m_on_remove;
		std::function<void(social_visibility_field field, social_visibility choice)> m_on_audience;
		// whether the viewer is a traveler, read live (the side is set in several places in the world screen)
		std::function<bool()> m_viewer_traveler;

	private:
		[[nodiscard]] std::size_t friend_index(std::string_view name) const;
		void sort_friends();

		std::vector<friend_presence_entry> m_friends;
		std::vector<std::string> m_ignored;
		std::array<social_visibility, social_visibility_field_count> m_audience{
			hb::shared::net::social_visibility_default, hb::shared::net::social_visibility_default};
		answer m_answer;
		std::uint64_t m_revision = 0;
	};

} // namespace hb::client
