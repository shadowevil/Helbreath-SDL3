#include "chat_item_link.h"

#include <limits>

namespace hb::shared::game
{

	std::vector<chat_item_link> find_chat_item_links(std::string_view text)
	{
		constexpr std::uint64_t decimal_base = 10;
		constexpr std::uint64_t uiid_max = std::numeric_limits<std::uint32_t>::max();
		std::vector<chat_item_link> found;
		std::size_t from = 0;
		while (from < text.size())
		{
			const std::size_t open = text.find(chat_item_link_open, from);
			if (open == std::string_view::npos)
			{
				break;
			}
			const std::size_t digits_begin = open + chat_item_link_open.size();
			std::size_t cursor = digits_begin;
			std::uint64_t value = 0;
			while (cursor < text.size() && cursor - digits_begin < chat_item_link_max_digits && text[cursor] >= '0' &&
			       text[cursor] <= '9')
			{
				value = value * decimal_base + static_cast<std::uint64_t>(text[cursor] - '0');
				++cursor;
			}
			const std::size_t digit_count = cursor - digits_begin;
			const bool closed = cursor < text.size() && text[cursor] == chat_item_link_close;
			const bool leading_zero = digit_count > 0 && text[digits_begin] == '0';
			if (closed && digit_count > 0 && !leading_zero && value != 0 && value <= uiid_max)
			{
				found.push_back(chat_item_link{static_cast<std::uint32_t>(value), open, cursor + 1});
				from = cursor + 1;
			}
			else
			{
				from = open + 1; // not a token; a later '[item:' may still start one
			}
		}
		return found;
	}

	std::string chat_item_link_token(std::uint32_t uiid)
	{
		std::string token(chat_item_link_open);
		token += std::to_string(uiid);
		token.push_back(chat_item_link_close);
		return token;
	}

} // namespace hb::shared::game
