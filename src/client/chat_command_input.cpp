#include "chat_command_input.h"

#include "shared/util/claude_testing.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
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

		// the boolean parameter's words, in the order a ghost offers them
		constexpr std::array<std::string_view, 6> boolean_words = {"on", "off", "yes", "no", "true", "false"};

		// match scores, best first (see match_score)
		constexpr int score_invoker_prefix = 1000;
		constexpr int score_invoker_contains = 700;
		constexpr int score_description_contains = 500;
		constexpr int score_invoker_letters = 300;
		constexpr int score_description_letters = 100;

		std::string lowered(std::string_view text)
		{
			std::string out(text);
			std::transform(out.begin(), out.end(), out.begin(),
			               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		// every letter of `needle`, in order, somewhere in `haystack`
		bool has_letters_in_order(std::string_view needle, std::string_view haystack)
		{
			std::size_t at = 0;
			for (const char c : needle)
			{
				at = haystack.find(c, at);
				if (at == std::string_view::npos)
				{
					return false;
				}
				++at;
			}
			return true;
		}
	} // namespace

	int chat_command_input::match_score(std::string_view query, std::string_view invoker, std::string_view description)
	{
		if (query.empty())
		{
			return 0;
		}
		const std::string q = lowered(query);
		const std::string name = lowered(invoker);
		const std::string text = lowered(description);
		if (name.starts_with(q))
		{
			return score_invoker_prefix - static_cast<int>(name.size() - q.size());
		}
		if (name.find(q) != std::string::npos)
		{
			return score_invoker_contains;
		}
		if (text.find(q) != std::string::npos)
		{
			return score_description_contains;
		}
		if (has_letters_in_order(q, name))
		{
			return score_invoker_letters;
		}
		if (has_letters_in_order(q, text))
		{
			return score_description_letters;
		}
		return -1;
	}

	std::size_t chat_command_input::argument_index(std::string_view typed, const hb::shared::game::chat_command_def& entry)
	{
		const std::size_t first_space = typed.find(' ');
		if (first_space == std::string_view::npos || entry.parameters.empty())
		{
			return 0;
		}
		std::size_t words = 0;
		bool in_word = false;
		for (const char c : typed.substr(first_space))
		{
			if (c == ' ')
			{
				in_word = false;
			}
			else if (!in_word)
			{
				in_word = true;
				++words;
			}
		}
		const bool word_open = !typed.empty() && typed.back() != ' ';
		const std::size_t finished = word_open && words > 0 ? words - 1 : words;
		return std::min(finished, entry.parameters.size() - 1);
	}

	std::string chat_command_input::ghost_suffix(const chat_command_defs& commands, std::string_view typed)
	{
		const std::size_t first_space = typed.find(' ');
		if (first_space == std::string_view::npos)
		{
			if (typed.empty())
			{
				return {};
			}
			for (const auto& entry : commands)
			{
				if (entry.invoker.size() > typed.size()
				    && same_letters(std::string_view(entry.invoker).substr(0, typed.size()), typed))
				{
					return entry.invoker.substr(typed.size());
				}
			}
			return {};
		}
		const hb::shared::game::chat_command_def* entry = find(commands, typed.substr(0, first_space));
		if (entry == nullptr || entry->parameters.empty() || typed.back() == ' ')
		{
			return {};
		}
		const auto& param = entry->parameters[argument_index(typed, *entry)];
		if (param.value_kind != hb::shared::game::chat_value_kind::boolean)
		{
			return {};
		}
		const std::size_t word_start = typed.rfind(' ') + 1;
		const std::string_view word = typed.substr(word_start);
		for (const std::string_view candidate : boolean_words)
		{
			if (candidate.size() > word.size() && same_letters(candidate.substr(0, word.size()), word))
			{
				return std::string(candidate.substr(word.size()));
			}
		}
		return {};
	}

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

		check(match_score("", "tell", "") == 0 && match_score("te", "tell", "") > match_score("el", "tell", ""),
		      "chatcmd score: prefix beats substring");
		check(match_score("teleport", "tp", "Teleport to a map") > 0 && match_score("zz", "tell", "whisper") < 0,
		      "chatcmd score: the description is searched too");
		check(argument_index("tell Bob hi", list[0]) == 1 && argument_index("tell ", list[0]) == 0 &&
		      argument_index("tell Bob ", list[0]) == 1 && argument_index("tell", list[0]) == 0,
		      "chatcmd argument index follows the caret word");
		check(ghost_suffix(list, "te") == "ll" && ghost_suffix(list, "x").empty() && ghost_suffix(list, "tell ").empty(),
		      "chatcmd ghost completes an invoker");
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
