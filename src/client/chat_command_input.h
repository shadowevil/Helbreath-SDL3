#pragma once

#include "shared/game/chat_command_parse.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// HB-0478: the client half of a typed chat command. Pure text logic, no drawing, so it self-tests.
	// The definitions are the shared ones (the cache blob's rows); the parser is the shared parser.
	using chat_command_defs = std::vector<hb::shared::game::chat_command_def>;

	// most arguments one request may carry (the wire caps it here)
	inline constexpr std::size_t chat_command_max_args = 8;

	// The invoker word of a typed line (without its '/'), and whether a space followed it.
	struct chat_command_word
	{
		std::string invoker;
		bool has_argument_space = false;
	};

	class chat_command_input
	{
	public:
		[[nodiscard]] static chat_command_word first_word(std::string_view typed);
		// case-insensitive exact match, or nullptr
		[[nodiscard]] static const hb::shared::game::chat_command_def* find(const chat_command_defs& commands,
		                                                                    std::string_view invoker);
		// invokers that begin with `prefix`, in list order
		[[nodiscard]] static std::vector<std::string> matching_invokers(const chat_command_defs& commands,
		                                                                std::string_view prefix);

#ifdef DEF_CLAUDE_TESTING
		static bool self_test();
#endif
	};

} // namespace hb::client
