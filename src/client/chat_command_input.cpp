#include "chat_command_input.h"

#include "shared/util/claude_testing.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cctype>

namespace hb::client
{

	namespace
	{
		bool same_letters(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
			{ return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
		}
	} // namespace

	chat_command_word chat_command_input::first_word(std::string_view typed)
	{
		chat_command_word word;
		const std::size_t space = typed.find(' ');
		word.invoker = std::string(typed.substr(0, space));
		word.has_argument_space = space != std::string_view::npos;
		return word;
	}

	const hb::shared::game::chat_command_def* chat_command_input::find(const chat_command_defs& commands,
	                                                                   std::string_view invoker)
	{
		for (const auto& entry : commands)
		{
			if (same_letters(entry.invoker, invoker))
			{
				return &entry;
			}
		}
		return nullptr;
	}

	std::vector<std::string> chat_command_input::matching_invokers(const chat_command_defs& commands,
	                                                               std::string_view prefix)
	{
		std::vector<std::string> out;
		for (const auto& entry : commands)
		{
			if (entry.invoker.size() >= prefix.size()
			    && same_letters(std::string_view(entry.invoker).substr(0, prefix.size()), prefix))
			{
				out.push_back(entry.invoker);
			}
		}
		return out;
	}

#ifdef DEF_CLAUDE_TESTING
	bool chat_command_input::self_test()
	{
		using namespace hb::shared::game;
		using hb::shared::net::chat_command_notice;
		hb::shared::util::self_test_checks check;
		chat_command_def tell;
		tell.id = 7;
		tell.invoker = "tell";
		tell.parameters.resize(2);
		tell.parameters[0].value_kind = chat_value_kind::player_name;
		tell.parameters[0].name_key = "chatcmd.tell.param.who";
		tell.parameters[1].position = 1;
		tell.parameters[1].value_kind = chat_value_kind::text_rest;
		tell.parameters[1].name_key = "chatcmd.tell.param.text";
		const chat_command_defs list{tell};

		check(first_word("tell Bob hi").invoker == "tell" && first_word("tell Bob hi").has_argument_space, "chatcmd first word");
		check(!first_word("te").has_argument_space, "chatcmd bare invoker has no argument space");
		check(find(list, "TELL") == &list[0], "chatcmd find is case-insensitive");
		check(find(list, "tel") == nullptr && find(list, "") == nullptr, "chatcmd find is exact");
		check(matching_invokers(list, "te").size() == 1 && matching_invokers(list, "x").empty(), "chatcmd prefix match");

		std::vector<parsed_argument> out;
		const auto ok = parse_chat_command("/tell Bob hello  there", list[0], player_role_level, out);
		check(ok.code == chat_command_notice::ok && out.size() == 2 && out[1].text.find("hello") == 0, "chatcmd shared parse ok");
		out.clear();
		check(parse_chat_command("/tell", list[0], player_role_level, out).code == chat_command_notice::missing_argument,
		      "chatcmd missing argument");
		return check.ok();
	}
#endif

} // namespace hb::client
