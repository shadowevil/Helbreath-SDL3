#include "chat_command_input.h"

#include "shared/util/claude_testing.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace
	{
		bool same_letters(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
			{ return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
		}

		// the switches that set a command's only visible boolean, offered after its own --name (HB-0734)
		constexpr std::array<std::string_view, 4> switch_words = {"on", "off", "true", "false"};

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

		// a flag, or the bare double dash that begins one
		bool is_flag_start(std::string_view word)
		{
			return word == hb::shared::game::chat_flag_prefix || hb::shared::game::is_chat_flag(word);
		}

		// the argument words of a typed line as the shared parser reads them (HB-0734)
		struct caret_state
		{
			std::vector<std::string> finished;                                  // words with a space after them
			std::vector<hb::shared::game::chat_word_reading> finished_readings; // one per finished word
			std::string open;                                                   // the word under the caret, empty after a space
			bool open_is_flag = false;
			// HB-0886: a finished word already began the text_rest parameter, so the caret word is free text
			const hb::shared::game::chat_command_parameter_def* rest = nullptr;
			hb::shared::game::chat_word_reading slot; // how the caret word reads (a flag-shaped one reads as a fresh word)
		};

		// The text_rest parameter a finished word began, or null: every later word is part of it (/ban's reason).
		const hb::shared::game::chat_command_parameter_def* rest_begun(
			std::span<const hb::shared::game::chat_word_reading> readings)
		{
			for (const hb::shared::game::chat_word_reading& reading : readings)
			{
				if (reading.parameter != nullptr &&
				    reading.parameter->value_kind == hb::shared::game::chat_value_kind::text_rest)
				{
					return reading.parameter;
				}
			}
			return nullptr;
		}

		// rest_begun() over the finished words themselves
		const hb::shared::game::chat_command_parameter_def* rest_begun(std::span<const std::string> words,
		                                                                const hb::shared::game::chat_command_def& entry)
		{
			return rest_begun(hb::shared::game::read_chat_words(words, entry, hb::shared::game::player_role_level));
		}

		caret_state read_caret(std::string_view typed, const hb::shared::game::chat_command_def& entry)
		{
			caret_state caret;
			const std::size_t first_space = typed.find(' ');
			if (first_space == std::string_view::npos)
			{
				return caret;
			}
			std::vector<std::string_view> words = argument_words(typed, first_space);
			const bool open_word = !words.empty() && typed.back() != ' ';
			if (open_word)
			{
				caret.open = std::string(words.back());
				words.pop_back();
			}
			std::vector<std::string> list;
			for (const std::string_view word : words)
			{
				list.emplace_back(word);
			}
			caret.finished = list;
			caret.rest = rest_begun(list, entry);
			caret.open_is_flag = open_word && caret.rest == nullptr &&
			                     hb::shared::game::chat_command_takes_flags(entry) && is_flag_start(caret.open);
			list.push_back(caret.open_is_flag ? std::string{} : caret.open);
			std::vector<hb::shared::game::chat_word_reading> readings =
				hb::shared::game::read_chat_words(list, entry, hb::shared::game::player_role_level);
			caret.slot = readings.back();
			if (caret.rest != nullptr)
			{
				caret.slot.parameter = caret.rest; // the caret is inside the rest of the line
			}
			readings.pop_back();
			caret.finished_readings = std::move(readings);
			return caret;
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
		const caret_state caret = read_caret(typed, entry);
		if (caret.slot.parameter == nullptr)
		{
			return entry.parameters.size() - 1; // past the last parameter
		}
		return static_cast<std::size_t>(caret.slot.parameter - entry.parameters.data());
	}

	std::optional<std::string> chat_command_input::value_query(std::string_view typed,
	                                                           const hb::shared::game::chat_command_def& entry)
	{
		const std::size_t first_space = typed.find(' ');
		if (first_space == std::string_view::npos || entry.parameters.empty())
		{
			return std::nullopt;
		}
		const caret_state caret = read_caret(typed, entry);
		if (caret.slot.parameter == nullptr || caret.open_is_flag || caret.rest != nullptr)
		{
			return std::nullopt; // every parameter is filled, the open word is a flag, or it is inside free text
		}
		return caret.open;
	}

	std::string chat_command_input::checkable_line(std::string_view typed, const hb::shared::game::chat_command_def& entry,
	                                               bool completing)
	{
		const std::size_t first_space = typed.find(' ');
		if (first_space == std::string_view::npos)
		{
			return std::string(typed);
		}
		const bool flags = hb::shared::game::chat_command_takes_flags(entry);
		std::vector<std::string_view> words = argument_words(typed, first_space);
		std::size_t cut = typed.size();
		const auto cut_before = [&](std::string_view word)
		{
			cut = static_cast<std::size_t>(word.data() - typed.data());
		};
		// HB-0886: inside a begun text_rest, a dash word is text, never a pending flag
		const bool in_rest = flags && !words.empty() &&
		                     rest_begun(std::vector<std::string>(words.begin(), words.end() - 1), entry) != nullptr;
		if (!words.empty() && typed.back() != ' ' &&
		    (completing || (flags && !in_rest && is_flag_start(words.back()))))
		{
			cut_before(words.back());
			words.pop_back();
		}
		if (flags && !in_rest && !words.empty())
		{
			std::vector<std::string> list(words.begin(), words.end());
			const hb::shared::game::chat_word_reading last =
				hb::shared::game::read_chat_words(list, entry, hb::shared::game::player_role_level).back();
			// HB-0840: a value_optional flag (`--store`) is complete alone, so it never waits
			if (last.role == hb::shared::game::chat_word_role::flag && last.parameter != nullptr &&
			    last.parameter->value_kind != hb::shared::game::chat_value_kind::boolean &&
			    !last.parameter->value_optional)
			{
				cut_before(words.back()); // a value flag still waiting for its value
			}
		}
		return std::string(typed.substr(0, cut));
	}

	std::vector<std::string> chat_command_input::finished_arguments(std::string_view typed,
	                                                                    const hb::shared::game::chat_command_def& entry)
	{
		// one slot per parameter, by position: a value sits at the parameter it was typed for, flags hold no slot
		std::vector<std::string> words;
		const caret_state caret = read_caret(typed, entry);
		for (std::size_t i = 0; i < caret.finished.size(); ++i)
		{
			const hb::shared::game::chat_word_reading& reading = caret.finished_readings[i];
			if (reading.role == hb::shared::game::chat_word_role::flag || reading.parameter == nullptr)
			{
				continue;
			}
			const std::size_t at = static_cast<std::size_t>(reading.parameter - entry.parameters.data());
			if (words.size() <= at)
			{
				words.resize(at + 1);
			}
			words[at] = caret.finished[i];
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
		          param.value_kind == hb::shared::game::chat_value_kind::held_item_ref ||
		          param.value_kind == hb::shared::game::chat_value_kind::affix_ref ||
		          param.value_kind == hb::shared::game::chat_value_kind::player_name))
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

	bool chat_command_input::reads_numeric_id(hb::shared::game::chat_value_kind kind)
	{
		using hb::shared::game::chat_value_kind;
		return kind == chat_value_kind::item_ref || kind == chat_value_kind::creature_ref ||
		       kind == chat_value_kind::map_ref || kind == chat_value_kind::held_item_ref ||
		       kind == chat_value_kind::affix_ref;
	}

	bool chat_command_input::value_already_typed(std::string_view word, hb::shared::game::chat_value_kind kind,
	                                             std::span<const std::string> values)
	{
		if (word.empty())
		{
			return false;
		}
		const bool is_number = std::all_of(word.begin(), word.end(), [](char character)
		                                   { return std::isdigit(static_cast<unsigned char>(character)) != 0; });
		if (is_number && reads_numeric_id(kind))
		{
			return true;
		}
		return std::find(values.begin(), values.end(), word) != values.end();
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
		const std::size_t word_start = typed.rfind(' ') + 1;
		const std::string_view word = typed.substr(word_start);
		const caret_state caret = read_caret(typed, *entry);
		if (caret.open_is_flag)
		{
			// HB-0734: complete a parameter's --name; HB-0910: the switch words too while the parser's switch target
			// (chat_switch_target, the one shared rule) is still unset
			const std::optional<std::string> typed_name =
				word == hb::shared::game::chat_flag_prefix ? std::optional<std::string>(std::string{}) : hb::shared::game::chat_flag_name(word);
			if (!typed_name.has_value())
			{
				return {}; // the retired single-dash form completes nothing
			}
			const std::string& name = *typed_name;
			const auto is_bound = [&caret](const hb::shared::game::chat_command_parameter_def* parameter)
			{
				return std::any_of(caret.finished_readings.begin(), caret.finished_readings.end(),
				                   [parameter](const hb::shared::game::chat_word_reading& reading)
				                   { return reading.parameter == parameter; });
			};
			std::vector<std::string> candidates;
			for (const auto& flag_param : entry->parameters)
			{
				if (is_bound(&flag_param))
				{
					continue; // already given: --player Bob is not offered --player again
				}
				candidates.push_back(hb::shared::game::chat_parameter_flag_name(flag_param));
			}
			const hb::shared::game::chat_command_parameter_def* switch_target =
				hb::shared::game::chat_switch_target(*entry, hb::shared::game::player_role_level);
			if (switch_target != nullptr && !is_bound(switch_target))
			{
				candidates.insert(candidates.end(), switch_words.begin(), switch_words.end());
			}
			for (const std::string& candidate : candidates)
			{
				if (candidate.size() > name.size() && same_letters(std::string_view(candidate).substr(0, name.size()), name))
				{
					return candidate.substr(name.size());
				}
			}
			return {};
		}
		if (caret.slot.parameter == nullptr || caret.rest != nullptr)
		{
			return {}; // every parameter is filled, or the caret is inside free text
		}
		// the top-ranked candidate the typed word is a prefix of
		const std::vector<std::string> earlier = finished_arguments(typed, *entry);
		for (const chat_value_candidate& candidate : value_candidates(*caret.slot.parameter, provider, word, entry->id, earlier))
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
		chat_command_def grant;
		grant.invoker = "grant";
		grant.parameters.resize(2);
		grant.parameters[0].value_kind = chat_value_kind::text_word;
		grant.parameters[0].choices = {"alpha", "beta"};
		grant.parameters[0].name_key = "chatcmd.grant.param.mode"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		grant.parameters[1].position = 1;
		grant.parameters[1].value_kind = chat_value_kind::player_name;
		grant.parameters[1].name_key = "chatcmd.grant.param.player"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		const chat_command_defs grant_list{grant};
		check(argument_index("grant --player Bob ", grant) == 0 && argument_index("grant --player ", grant) == 1 &&
		      argument_index("grant alpha --player ", grant) == 1 && finished_arguments("grant --player Bob ", grant).size() == 2,
		      "chatcmd a named value is not a position");
		check(value_query("grant --player Bo", grant) == std::optional<std::string>("Bo") && !value_query("grant --pl", grant).has_value(),
		      "chatcmd the word after a value flag is that parameter's value");
		check(ghost_suffix(grant_list, "grant --pl") == "ayer" && ghost_suffix(grant_list, "grant --mode al") == "pha" &&
		      ghost_suffix(grant_list, "grant -pl").empty(),
		      "chatcmd flag ghost names every parameter; a flag value completes its parameter");
		check(argument_index("grant --mode alpha ", grant) == 1 && ghost_suffix(grant_list, "grant --player Bob --pl").empty(),
		      "chatcmd a named value before the caret leaves the next position; a given flag is not offered again");
		chat_command_def learn_spell;
		learn_spell.invoker = "learnspell";
		learn_spell.parameters.resize(3);
		learn_spell.parameters[0].value_kind = chat_value_kind::text_word;
		learn_spell.parameters[0].name_key = "chatcmd.learn_spell.param.spell"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		learn_spell.parameters[1].position = 1;
		learn_spell.parameters[1].value_kind = chat_value_kind::player_name;
		learn_spell.parameters[1].is_optional = true;
		learn_spell.parameters[1].name_key = "chatcmd.learn_spell.param.player"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		learn_spell.parameters[2].position = 2;
		learn_spell.parameters[2].value_kind = chat_value_kind::boolean;
		learn_spell.parameters[2].is_optional = true;
		learn_spell.parameters[2].name_key = "chatcmd.learn_spell.param.force"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		const chat_command_defs learn_spell_list{learn_spell};
		check(ghost_suffix(learn_spell_list, "learnspell all --player Pool03 --pl").empty() &&
		      ghost_suffix(learn_spell_list, "learnspell all --pl") == "ayer",
		      "chatcmd a flag with its value typed is not offered again");
		check(ghost_suffix(learn_spell_list, "learnspell all --") == "player", "chatcmd bare dashes complete");
		// HB-0886: a text_rest command with a flag (/ban) offers flags until its free text starts, then nothing
		chat_command_def ban;
		ban.invoker = "ban";
		ban.parameters.resize(3);
		ban.parameters[0].value_kind = chat_value_kind::player_name;
		ban.parameters[0].name_key = "chatcmd.ban.param.player"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		ban.parameters[1].position = 1;
		ban.parameters[1].value_kind = chat_value_kind::text_rest;
		ban.parameters[1].name_key = "chatcmd.ban.param.reason"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		ban.parameters[2].position = 2;
		ban.parameters[2].value_kind = chat_value_kind::boolean;
		ban.parameters[2].is_optional = true;
		ban.parameters[2].name_key = "chatcmd.ban.param.machine"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		const chat_command_defs ban_list{ban};
		check(ghost_suffix(ban_list, "ban Bob --ma") == "chine" && ghost_suffix(ban_list, "ban Bob cheat --ma").empty() &&
		      ghost_suffix(ban_list, "ban Bob cheat --").empty(),
		      "chatcmd no flag is offered inside the free text");
		check(!value_query("ban Bob cheat --ma", ban).has_value() && !value_query("ban Bob cheat ", ban).has_value() &&
		      argument_index("ban Bob cheat --ma", ban) == 1 &&
		      checkable_line("ban Bob cheat --ma", ban, false) == "ban Bob cheat --ma",
		      "chatcmd the free text holds the caret and keeps its dash words");
		chat_command_def create;
		create.invoker = "createitem";
		create.parameters.resize(3);
		create.parameters[0].value_kind = chat_value_kind::item_ref;
		create.parameters[0].name_key = "chatcmd.create_item.param.item"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		create.parameters[1].position = 1;
		create.parameters[1].value_kind = chat_value_kind::unsigned_integer;
		create.parameters[1].is_optional = true;
		create.parameters[1].name_key = "chatcmd.create_item.param.amount"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		create.parameters[2].position = 2;
		create.parameters[2].value_kind = chat_value_kind::player_name;
		create.parameters[2].is_optional = true;
		create.parameters[2].name_key = "chatcmd.create_item.param.player"; // lang-ok: server name_key, resolved through the content cache (server-authored, never lang.json)
		std::vector<parsed_argument> checked;
		check(checkable_line("createitem sword --amount x --player ", create, false) == "createitem sword --amount x " &&
		      parse_chat_command("/" + checkable_line("createitem sword --amount x --player ", create, false), create,
		                         player_role_level, checked).code == chat_command_notice::bad_value &&
		      checkable_line("createitem sword --pl", create, true) == "createitem sword " &&
		      checkable_line("createitem sword --amount 3 --player Bo", create, true) == "createitem sword --amount 3 ",
		      "chatcmd the live check drops only the pending word, so a finished bad value still shows");
		check(parse_chat_command("/" + checkable_line("learnspell tremor -force --player ", learn_spell, false), learn_spell,
		                         player_role_level, checked).code == chat_command_notice::bad_value,
		      "chatcmd a retired single-dash flag still shows beside a pending flag");
		// HB-0840: --affix lists affixes, never items, and a typed number is already an affix id
		chat_command_parameter_def affix_param;
		affix_param.value_kind = chat_value_kind::affix_ref;
		const chat_value_provider by_kind = [](chat_value_kind kind, std::uint16_t, std::span<const std::string>)
		{
			std::vector<chat_value_candidate> listed;
			listed.push_back(kind == chat_value_kind::affix_ref ? chat_value_candidate{"Agile", "agile"}
			                                                    : chat_value_candidate{"Agile Wand", "agile_wand"});
			return listed;
		};
		const std::vector<chat_value_candidate> affixes = value_candidates(affix_param, &by_kind, "ag");
		check(affixes.size() == 1 && affixes[0].value == "agile" && reads_numeric_id(chat_value_kind::affix_ref) &&
		      !reads_numeric_id(chat_value_kind::text_word),
		      "chatcmd an affix_ref lists affixes and reads a number as an id");
		const std::array<std::string, 1> listed_affixes{"agile"};
		check(value_already_typed("agile", chat_value_kind::affix_ref, listed_affixes) &&
		      value_already_typed("2", chat_value_kind::affix_ref, listed_affixes) &&
		      !value_already_typed("Agile", chat_value_kind::affix_ref, listed_affixes) &&
		      !value_already_typed("agi", chat_value_kind::affix_ref, listed_affixes) &&
		      !value_already_typed("2", chat_value_kind::text_word, listed_affixes) &&
		      !value_already_typed("", chat_value_kind::affix_ref, listed_affixes),
		      "chatcmd Enter keeps only an exact value or an id; a case-differing word is still replaced");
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
