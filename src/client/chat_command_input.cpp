#include "chat_command_input.h"

#include "shared/util/claude_testing.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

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
		// most value candidates one list carries
		constexpr std::size_t max_value_candidates = 200;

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

		// the space-separated words of `typed` from `first_space` on (the argument words after the invoker)
		std::vector<std::string_view> argument_words(std::string_view typed, std::size_t first_space)
		{
			std::vector<std::string_view> words;
			std::size_t at = first_space;
			while (at < typed.size())
			{
				const std::size_t start = typed.find_first_not_of(' ', at);
				if (start == std::string_view::npos)
				{
					break;
				}
				const std::size_t end = std::min(typed.find(' ', start), typed.size());
				words.push_back(typed.substr(start, end - start));
				at = end;
			}
			return words;
		}

		// how many of the first `count` words are positional arguments (flags leave the positional stream)
		std::size_t positional_count(const std::vector<std::string_view>& words, std::size_t count,
		                             const hb::shared::game::chat_command_def& entry)
		{
			const bool flags = hb::shared::game::chat_command_takes_flags(entry);
			std::size_t positional = 0;
			for (std::size_t i = 0; i < count; ++i)
			{
				positional += flags && hb::shared::game::is_chat_flag(words[i]) ? 0 : 1;
			}
			return positional;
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
		const std::vector<std::string_view> words = argument_words(typed, first_space);
		const bool word_open = typed.back() != ' ' && !words.empty();
		const std::size_t finished = positional_count(words, word_open ? words.size() - 1 : words.size(), entry);
		return std::min(finished, entry.parameters.size() - 1);
	}

	std::optional<std::string> chat_command_input::value_query(std::string_view typed,
	                                                           const hb::shared::game::chat_command_def& entry)
	{
		const std::size_t first_space = typed.find(' ');
		if (first_space == std::string_view::npos || entry.parameters.empty())
		{
			return std::nullopt;
		}
		const std::vector<std::string_view> words = argument_words(typed, first_space);
		const bool word_open = typed.back() != ' ' && !words.empty();
		const std::size_t finished = positional_count(words, word_open ? words.size() - 1 : words.size(), entry);
		if (finished >= entry.parameters.size() || (word_open && hb::shared::game::chat_command_takes_flags(entry) && hb::shared::game::is_chat_flag(words.back())))
		{
			return std::nullopt; // every parameter is filled, or the open word is a flag
		}
		return word_open ? std::string(words.back()) : std::string{};
	}

	std::vector<std::string> chat_command_input::finished_arguments(std::string_view typed,
	                                                                    const hb::shared::game::chat_command_def& entry)
	{
		std::vector<std::string> words;
		const std::size_t first_space = typed.find(' ');
		if (first_space == std::string_view::npos)
		{
			return words;
		}
		std::vector<std::string_view> typed_words = argument_words(typed, first_space);
		if (!typed_words.empty() && typed.back() != ' ')
		{
			typed_words.pop_back(); // the word under the caret is not finished
		}
		const bool flags = hb::shared::game::chat_command_takes_flags(entry);
		for (const std::string_view word : typed_words)
		{
			if (!flags || !hb::shared::game::is_chat_flag(word)) // flags are not positions (HB-0732)
			{
				words.emplace_back(word);
			}
		}
		return words;
	}

	std::vector<chat_value_candidate> chat_command_input::value_candidates(
		const hb::shared::game::chat_command_parameter_def& param, const chat_value_provider* provider,
		std::string_view query, std::uint16_t command_id, std::span<const std::string> earlier_args)
	{
		std::vector<chat_value_candidate> source;
		if (!param.choices.empty())
		{
			for (const std::string& choice : param.choices)
			{
				source.push_back(chat_value_candidate{choice, choice});
			}
		}
		else if (provider != nullptr && *provider &&
		         (param.value_kind == hb::shared::game::chat_value_kind::item_ref ||
		          param.value_kind == hb::shared::game::chat_value_kind::creature_ref ||
		          param.value_kind == hb::shared::game::chat_value_kind::held_item_ref))
		{
			source = (*provider)(param.value_kind, command_id, earlier_args);
		}
		std::vector<chat_value_candidate> out;
		std::vector<std::pair<int, std::size_t>> ranked; // score, index into source
		for (std::size_t i = 0; i < source.size(); ++i)
		{
			if (source[i].placeholder)
			{
				out.push_back(std::move(source[i]));
				continue;
			}
			const int score = match_score(query, source[i].value, source[i].label);
			if (score >= 0)
			{
				ranked.emplace_back(score, i);
			}
		}
		std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
		for (const auto& [score, index] : ranked)
		{
			if (out.size() >= max_value_candidates)
			{
				break;
			}
			out.push_back(std::move(source[index]));
		}
		return out;
	}

	std::string chat_command_input::ghost_suffix(const chat_command_defs& commands, std::string_view typed,
	                                             const chat_value_provider* provider)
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
		const std::size_t word_start = typed.rfind(' ') + 1;
		const std::string_view word = typed.substr(word_start);
		if (hb::shared::game::chat_command_takes_flags(*entry) && hb::shared::game::is_chat_flag(word))
		{
			// HB-0732: complete a boolean parameter's flag name ("--fo" -> "rce"; "-fo" the same)
			const std::string name = hb::shared::game::chat_flag_name(word).value_or(std::string{});
			for (const auto& flag_param : entry->parameters)
			{
				const std::string candidate = hb::shared::game::chat_parameter_flag_name(flag_param);
				if (flag_param.value_kind == hb::shared::game::chat_value_kind::boolean && candidate.size() > name.size()
				    && same_letters(std::string_view(candidate).substr(0, name.size()), name))
				{
					return candidate.substr(name.size());
				}
			}
			return {};
		}
		if (param.value_kind == hb::shared::game::chat_value_kind::boolean && param.choices.empty())
		{
			for (const std::string_view candidate : boolean_words)
			{
				if (candidate.size() > word.size() && same_letters(candidate.substr(0, word.size()), word))
				{
					return std::string(candidate.substr(word.size()));
				}
			}
			return {};
		}
		if (!value_query(typed, *entry).has_value())
		{
			return {};
		}
		// the top-ranked candidate the typed word is a prefix of
		const std::vector<std::string> earlier = finished_arguments(typed, *entry);
		for (const chat_value_candidate& candidate : value_candidates(param, provider, word, entry->id, earlier))
		{
			if (candidate.value.size() > word.size()
			    && same_letters(std::string_view(candidate.value).substr(0, word.size()), word))
			{
				return candidate.value.substr(word.size());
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
		tell.parameters[0].name_key = "chatcmd.tell.param.who"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		tell.parameters[1].position = 1;
		tell.parameters[1].value_kind = chat_value_kind::text_rest;
		tell.parameters[1].name_key = "chatcmd.tell.param.text"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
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
		chat_command_def weather;
		weather.invoker = "weather";
		weather.parameters.resize(1);
		weather.parameters[0].value_kind = chat_value_kind::text_word;
		weather.parameters[0].choices = {"clear", "rain", "snow"};
		const chat_command_defs weather_list{weather};
		check(ghost_suffix(weather_list, "weather r") == "ain" && value_candidates(weather.parameters[0], nullptr, "s").size() == 1,
		      "chatcmd choices complete and filter");
		check(value_query("weather ", weather).has_value() && !value_query("weather rain ", weather).has_value(),
		      "chatcmd value query ends after the last parameter");
		chat_command_def learn;
		learn.invoker = "learn";
		learn.parameters.resize(2);
		learn.parameters[0].value_kind = chat_value_kind::text_word;
		learn.parameters[0].name_key = "chatcmd.learn.param.spell"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		learn.parameters[1].position = 1;
		learn.parameters[1].value_kind = chat_value_kind::boolean;
		learn.parameters[1].is_optional = true;
		learn.parameters[1].name_key = "chatcmd.learn.param.force"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		const chat_command_defs learn_list{learn};
		check(argument_index("learn --force ", learn) == 0 && argument_index("learn a --force ", learn) == 1 &&
		      argument_index("learn -5 ", learn) == 1 && finished_arguments("learn --force a ", learn).size() == 1,
		      "chatcmd flags are not positions");
		check(ghost_suffix(learn_list, "learn a --fo") == "rce" && !value_query("learn --f", learn).has_value(),
		      "chatcmd flag ghost");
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
