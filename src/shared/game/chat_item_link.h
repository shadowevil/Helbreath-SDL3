#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// HB-0844: an item link inside a chat line is the token [item:<uiid>] - the copy's HB-0898 uiid in decimal. Found on
// the RAW text, escape-blind, so client and server always agree on where a link is. The server keeps a token only when
// the sender holds that copy, and strips every other one before delivery.
namespace hb::shared::game
{
	inline constexpr std::string_view chat_item_link_open = "[item:";
	inline constexpr char chat_item_link_close = ']';
	// A u32 in decimal is at most 10 digits (4294967295).
	inline constexpr std::size_t chat_item_link_max_digits = 10;
	// The most distinct links one line may carry; past it the server strips the rest (bounds the delivery record).
	inline constexpr std::size_t max_chat_item_links = 4;

	// One token in a line: its uiid and its byte range [begin, end) in the raw text.
	struct chat_item_link
	{
		std::uint32_t uiid = 0;
		std::size_t begin = 0;
		std::size_t end = 0;
	};

	// Every well-formed token, in order: 1..4294967295, no sign, no leading zero. A malformed one is plain text.
	[[nodiscard]] std::vector<chat_item_link> find_chat_item_links(std::string_view text);

	// The token for one copy, as a client inserts it.
	[[nodiscard]] std::string chat_item_link_token(std::uint32_t uiid);

} // namespace hb::shared::game
