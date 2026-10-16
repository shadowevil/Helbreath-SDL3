#pragma once

#include "shared/net/protocol.h" // max_whisper_presence_names
#include "shared/util/ascii.h"     // iequals - character names compare case-blind

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

// THE SESSION'S WHISPERS (HB-0562): one conversation per correspondent, newest activity first, held in memory for the
// Messages pane. Nothing is restored at login (the server keeps the history); the 3-day session file has the lines too.
namespace hb::client
{

	class whisper_book
	{
	public:
		// index_of's answer for a name with no conversation
		static constexpr std::size_t not_found = static_cast<std::size_t>(-1);

		// One whisper as the pane shows it; name and text are raw server content.
		struct line
		{
			std::string text;
			bool own = false; // the echo of one we sent
			std::string clock; // HH:MM, formatted once at arrival
		};

		struct conversation
		{
			std::string name; // the correspondent, as the server spells it
			std::deque<line> lines;
			int unread = 0;
			std::string last_clock;
			bool online = false;
			// moves whenever a line is added, so the pane re-measures the open conversation only then
			std::uint64_t revision = 0;
		};

		// Adds a line to `name`'s conversation (made if new) and moves it to the front. A received line counts unread.
		void record(std::string_view name, std::string text, bool own, std::string clock);
		// HB-0563: `name`'s conversation, made empty at the front when there is none (a friend's message button); its index
		std::size_t ensure(std::string_view name);
		// the correspondent's online flag (a whisper arriving, an echo, a presence answer, an undelivered reply)
		void set_online(std::string_view name, bool online);
		// the conversation is being read: its unread count goes to zero
		void mark_read(std::string_view name);
		// a new character's session starts empty
		void clear();

		[[nodiscard]] const std::vector<conversation>& conversations() const
		{
			return m_conversations;
		}
		// the index of `name` (ASCII case-blind, as character names are), or not_found
		[[nodiscard]] std::size_t index_of(std::string_view name) const;
		[[nodiscard]] int total_unread() const;
		// the names a presence query asks about: the most recent first, at most the wire's cap. Conversations past
		// the cap are not asked, so their dot is cleared rather than left stale.
		[[nodiscard]] std::vector<std::string> take_presence_query_names();
		// moves on any change the list shows (order, unread, presence, a new line)
		[[nodiscard]] std::uint64_t revision() const
		{
			return m_revision;
		}

	private:
		// the most conversations kept; the least recent goes first
		static constexpr std::size_t max_conversations = 64;
		// the most lines one conversation keeps; the oldest goes first
		static constexpr std::size_t max_lines = 200;

		std::vector<conversation> m_conversations; // newest activity first
		std::uint64_t m_revision = 0;
	};

} // namespace hb::client
