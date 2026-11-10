#pragma once

#include "rich_text.h"

#include "shared/net/protocol.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class content_cache;
	struct panel_item;

	// HB-0844: item links in chat. Splits a line on its [item:<uiid>] tokens BEFORE rich-text parsing, so markup never
	// runs across a link, and draws each token as the copy's composed name in its pale tint. A copy the viewer holds
	// is named from the bag; any other from the server's lookup answer (0x0252), asked once per hover and kept
	// briefly. Until an answer lands the link reads as the placeholder name.
	class chat_link_book
	{
	public:
		using lookup_result = hb::shared::net::chat_item_lookup_result;

		// what a link's tooltip shows right now
		enum class phase : std::uint8_t
		{
			looking_up, // asked (or about to), no answer yet
			ready,      // the copy's data is held
			gone,
			unavailable,
			not_seen,
			rate_limited, // the server asked for a pause; the next hover frame after it asks again
		};

		// the wire out: asks the server for one copy (unset = nothing goes out)
		std::function<void(std::uint32_t uiid)> m_on_lookup;
		// the viewer's own bag or worn copy with this uiid, or null
		std::function<const panel_item*(std::uint32_t uiid)> m_own_copy;

		void update(double step_seconds);
		// moves whenever a link's drawn name may have changed; the chat re-lays out its linked lines
		[[nodiscard]] std::uint64_t revision() const
		{
			return m_revision;
		}
		// the server's answer to a lookup
		void receive(const lookup_result& answer);

		// The pointer is over this link this frame: asks the server when no fresh answer is held (never for an own
		// copy), and keeps the hover for the tooltip.
		void hover(std::uint32_t uiid);
		// the hovered link's uiid, 0 = none
		[[nodiscard]] std::uint32_t hovered() const
		{
			return m_hover_ticks > 0 ? m_hover_uiid : 0;
		}
		[[nodiscard]] phase phase_of(std::uint32_t uiid) const;
		// the held ok answer for a copy that is not the viewer's own, or null
		[[nodiscard]] const lookup_result* held(std::uint32_t uiid) const;

		// `text` as spans: plain stretches parsed under `allowed`, each link as its composed name (underlined, in its
		// pale tint). A line with no link parses as `allowed` alone.
		// Every surface that shows a chat line (log, dialog, bubbles, Messages pane) parses through this one call.
		[[nodiscard]] std::vector<rich_text::span> parse_text(std::string_view text,
		                                                      rich_text::allowed_syntax allowed) const;
		// the items cache the names resolve from (null = links read as the placeholder)
		const content_cache* m_content = nullptr;
		// A line with links arrived: queues each link not known yet for one lookup, newest line first, sent through
		// the shared send gate on later updates so names and tints fill in without a hover.
		void want_links_of(std::string_view text);
		// the uiid of the link under local_x on one laid row of a line whose raw text is `text`, 0 = none
		[[nodiscard]] static std::uint32_t link_at(std::string_view text, const rich_text::block& laid,
		                                           std::size_t row, int local_x);
		// whether a line holding `text` may take a link to `uiid`: a repeat, or fewer than the cap of distinct links
		[[nodiscard]] static bool has_room_for(std::string_view text, std::uint32_t uiid);
		// whether `text` carries a link this book would draw
		[[nodiscard]] static bool has_link(std::string_view text);

		void clear();

	private:
		// How long an answer is trusted, and how long a request waits before it may be sent again (an offline owner's
		// answer follows a database read, so the wait is long); the server's rate is 2 per second.
		static constexpr double ready_ttl_seconds = 20.0;
		static constexpr double failed_ttl_seconds = 5.0;
		static constexpr double pending_timeout_seconds = 8.0;
		static constexpr double rate_retry_seconds = 0.5;
		// the send gate across ALL links, matching the server's bucket (chat_item_lookup: burst 2, 2 per second)
		static constexpr double lookup_burst = 2.0;
		static constexpr double lookup_per_second = 2.0;
		// a hover outlives its last set() by this many updates, so draw order between the chat and the tooltip is moot
		static constexpr int hover_hold_ticks = 2;
		// links hovered in one session stay few; past this the memo is dropped
		static constexpr std::size_t entry_limit = 256;
		// links waiting for their first lookup; the oldest are dropped past this (chat shows far fewer)
		static constexpr std::size_t wanted_limit = 64;

		struct entry
		{
			lookup_result answer;
			phase state = phase::looking_up;
			bool has_answer = false; // an ok answer is held
			double next_ask_at = 0.0;
		};

		struct shown_link
		{
			std::string name;
			std::optional<rich_text::markup_colour> ink;
		};
		[[nodiscard]] shown_link shown_of(std::uint32_t uiid) const;
		// sends one lookup when the entry is due and the gate has a token; false = nothing went out
		bool try_ask(std::uint32_t uiid);
		// drains the want queue (front = newest) while the gate has tokens
		void send_wanted();

		std::unordered_map<std::uint32_t, entry> m_entries;
		std::deque<std::uint32_t> m_wanted; // uiids to look up, newest line at the front
		double m_clock = 0.0;
		double m_send_tokens = lookup_burst; // starts full, as the server's does
		std::uint64_t m_revision = 0;
		std::uint32_t m_hover_uiid = 0;
		int m_hover_ticks = 0;
	};

} // namespace hb::client
