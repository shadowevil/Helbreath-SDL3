#include "chat_command_parse.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <limits>
#include <string>
#include <system_error>

namespace hb::shared::game
{

	namespace
	{
		using hb::shared::net::chat_command_notice;

		constexpr char first_printable = 0x20;
		constexpr char last_printable = 0x7E;
		constexpr char negative_sign = '-';
		// an internal content name: lowercase [a-z0-9_], up to the schema's internal_name column width
		// (authored_name_max_length in src/schema/models/models.h); a longer map name simply finds no map
		constexpr std::size_t max_internal_name_size = 64;

		[[nodiscard]] bool is_space(char value)
		{
			return value == ' ' || value == '\t';
		}

		[[nodiscard]] bool is_printable(std::string_view text)
		{
			return std::ranges::all_of(text, [](char value) { return value >= first_printable && value <= last_printable; });
		}

		[[nodiscard]] bool is_digits(std::string_view text)
		{
			return !text.empty() &&
			       std::ranges::all_of(text, [](char value) { return value >= '0' && value <= '9'; });
		}

		[[nodiscard]] std::optional<std::int64_t> to_integer(std::string_view text)
		{
			std::int64_t value = 0;
			const auto [end, failure] = std::from_chars(text.data(), text.data() + text.size(), value);
			if (failure != std::errc() || end != text.data() + text.size())
			{
				return std::nullopt;
			}
			return value;
		}

		[[nodiscard]] std::string lowered(std::string_view text)
		{
			std::string out(text);
			std::ranges::transform(out, out.begin(),
			                       [](char value) { return static_cast<char>(std::tolower(static_cast<unsigned char>(value))); });
			return out;
		}

		// HB-0734: a flag is chat_flag_prefix and then a letter; one dash then a letter is the retired form, refused; a
		// dash then a digit ("-5") is a negative integer
		constexpr std::size_t retired_flag_dashes = 1;
		// the raw text a boolean set or cleared by a flag carries
		constexpr std::string_view flag_set_text = "on";
		constexpr std::string_view flag_clear_text = "off";
		// the switch names that set or clear the command's only visible boolean
		constexpr std::array<std::string_view, 2> set_switches = {"on", "true"};
		constexpr std::array<std::string_view, 2> clear_switches = {"off", "false"};

		// How many leading dashes a word has, when a letter follows them; 0 otherwise.
		[[nodiscard]] std::size_t flag_dash_count(std::string_view word)
		{
			std::size_t dashes = 0;
			while (dashes < word.size() && dashes < chat_flag_prefix.size() && word[dashes] == chat_flag_dash)
			{
				++dashes;
			}
			if (dashes == 0 || dashes >= word.size() || std::isalpha(static_cast<unsigned char>(word[dashes])) == 0)
			{
				return 0;
			}
			return dashes;
		}

		// 1 for --on / --true, 0 for --off / --false, nullopt for any other name.
		[[nodiscard]] std::optional<std::int64_t> switch_state(std::string_view name)
		{
			if (std::ranges::find(set_switches, name) != set_switches.end())
			{
				return 1;
			}
			if (std::ranges::find(clear_switches, name) != clear_switches.end())
			{
				return 0;
			}
			return std::nullopt;
		}

		[[nodiscard]] bool is_internal_name(std::string_view text)
		{
			return !text.empty() && text.size() <= max_internal_name_size &&
			       std::ranges::all_of(text, [](char value)
			                           { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '_'; });
		}

		[[nodiscard]] bool is_player_name(std::string_view text)
		{
			return !text.empty() && text.size() <= hb::shared::net::character_name_size &&
			       std::ranges::all_of(text, [](char value)
			                           { return std::isalnum(static_cast<unsigned char>(value)) != 0; });
		}

		// HB-0840 W.11: the blob's per-parameter flags byte
		constexpr std::uint8_t chat_parameter_flag_optional = 0x01;
		constexpr std::uint8_t chat_parameter_flag_value_optional = 0x02;
		constexpr std::uint8_t chat_parameter_flag_flag_only = 0x04;

		[[nodiscard]] std::uint8_t chat_parameter_flags_of(const chat_command_parameter_def& parameter)
		{
			const int optional = parameter.is_optional ? chat_parameter_flag_optional : 0;
			const int value_optional = parameter.value_optional ? chat_parameter_flag_value_optional : 0;
			const int flag_only = parameter.flag_only ? chat_parameter_flag_flag_only : 0;
			return static_cast<std::uint8_t>(optional | value_optional | flag_only);
		}

		// One argument against its kind; nullopt when it does not fit.
		[[nodiscard]] std::optional<parsed_argument> check_value(std::string_view raw, chat_value_kind kind)
		{
			parsed_argument parsed;
			parsed.value_kind = kind;
			parsed.text = std::string(raw);
			if (raw.empty() || !is_printable(raw))
			{
				return std::nullopt;
			}
			switch (kind)
			{
			case chat_value_kind::integer:
			{
				const bool shaped = is_digits(raw[0] == negative_sign ? raw.substr(1) : raw);
				const std::optional<std::int64_t> value = shaped ? to_integer(raw) : std::nullopt;
				if (!value.has_value())
				{
					return std::nullopt;
				}
				parsed.number = *value;
				return parsed;
			}
			case chat_value_kind::unsigned_integer:
			{
				const std::optional<std::int64_t> value = is_digits(raw) ? to_integer(raw) : std::nullopt;
				if (!value.has_value())
				{
					return std::nullopt;
				}
				parsed.number = *value;
				return parsed;
			}
			case chat_value_kind::text_word:
				if (std::ranges::any_of(raw, is_space))
				{
					return std::nullopt;
				}
				return parsed;
			case chat_value_kind::text_rest:
				return parsed;
			case chat_value_kind::player_name:
				if (!is_player_name(raw))
				{
					return std::nullopt;
				}
				return parsed;
			case chat_value_kind::item_ref:
			case chat_value_kind::held_item_ref:
			case chat_value_kind::affix_ref:
			case chat_value_kind::creature_ref:
			case chat_value_kind::map_ref:
				if (is_digits(raw))
				{
					const std::optional<std::int64_t> value = to_integer(raw);
					if (!value.has_value())
					{
						return std::nullopt;
					}
					parsed.number = *value;
					return parsed;
				}
				if (!is_internal_name(raw))
				{
					return std::nullopt;
				}
				return parsed;
			case chat_value_kind::boolean:
				return std::nullopt; // HB-0734: a boolean takes no value word, only a flag
			}
			return std::nullopt;
		}

		[[nodiscard]] chat_command_parse_result notice(chat_command_notice code, std::vector<std::string> arguments = {})
		{
			return chat_command_parse_result{code, std::move(arguments)};
		}

		// The parameters the caller may use, in position order: one above the role does not exist for them.
		[[nodiscard]] std::vector<const chat_command_parameter_def*> visible_parameters(const chat_command_def& command,
		                                                                               std::uint16_t role_level)
		{
			std::vector<const chat_command_parameter_def*> visible;
			for (const chat_command_parameter_def& parameter : command.parameters)
			{
				if (parameter.role_level <= role_level)
				{
					visible.push_back(&parameter);
				}
			}
			return visible;
		}

		// The visible parameter a flag name answers to: any but text_rest, by its flag name.
		[[nodiscard]] const chat_command_parameter_def* named_parameter(
			const std::vector<const chat_command_parameter_def*>& visible, std::string_view name)
		{
			const auto found = std::ranges::find_if(visible, [name](const chat_command_parameter_def* parameter)
			{
				return parameter->value_kind != chat_value_kind::text_rest && chat_parameter_flag_name(*parameter) == name;
			});
			return found == visible.end() ? nullptr : *found;
		}

		// The command's one visible boolean; null with none or several.
		[[nodiscard]] const chat_command_parameter_def* sole_boolean(
			const std::vector<const chat_command_parameter_def*>& visible)
		{
			const chat_command_parameter_def* sole = nullptr;
			for (const chat_command_parameter_def* parameter : visible)
			{
				if (parameter->value_kind != chat_value_kind::boolean)
				{
					continue;
				}
				if (sole != nullptr)
				{
					return nullptr;
				}
				sole = parameter;
			}
			return sole;
		}

		[[nodiscard]] std::size_t index_in(const std::vector<const chat_command_parameter_def*>& visible,
		                                   const chat_command_parameter_def* parameter)
		{
			return static_cast<std::size_t>(std::ranges::find(visible, parameter) - visible.begin());
		}

		// Splits the text after the invoker; a text_rest parameter at `visible` position takes the remainder whole.
		[[nodiscard]] std::vector<std::string> split_arguments(std::string_view rest,
		                                                       const std::vector<const chat_command_parameter_def*>& visible)
		{
			std::vector<std::string> arguments;
			std::size_t at = 0;
			while (true)
			{
				while (at < rest.size() && is_space(rest[at]))
				{
					++at;
				}
				if (at >= rest.size())
				{
					break;
				}
				const std::size_t index = arguments.size();
				if (index < visible.size() && visible[index]->value_kind == chat_value_kind::text_rest)
				{
					std::size_t end = rest.size();
					while (end > at && is_space(rest[end - 1]))
					{
						--end;
					}
					arguments.emplace_back(rest.substr(at, end - at));
					break;
				}
				std::size_t end = at;
				while (end < rest.size() && !is_space(rest[end]))
				{
					++end;
				}
				arguments.emplace_back(rest.substr(at, end - at));
				at = end;
			}
			return arguments;
		}
	} // namespace

	std::optional<std::string> chat_flag_name(std::string_view word)
	{
		if (flag_dash_count(word) != chat_flag_prefix.size())
		{
			return std::nullopt;
		}
		return lowered(word.substr(chat_flag_prefix.size()));
	}

	bool is_chat_flag(std::string_view word)
	{
		const std::size_t dashes = flag_dash_count(word);
		return dashes == chat_flag_prefix.size() || dashes == retired_flag_dashes;
	}

	std::string chat_parameter_flag_name(const chat_command_parameter_def& parameter)
	{
		const std::string_view key = parameter.name_key;
		const std::size_t separator = key.rfind(chat_name_key_separator);
		return lowered(separator == std::string_view::npos ? key : key.substr(separator + 1));
	}

	bool chat_command_takes_flags(const chat_command_def& command)
	{
		return std::ranges::none_of(command.parameters, [](const chat_command_parameter_def& parameter)
		                            { return parameter.value_kind == chat_value_kind::text_rest; });
	}

	std::vector<chat_word_reading> read_chat_words(std::span<const std::string> words, const chat_command_def& command,
	                                               std::uint16_t role_level)
	{
		const std::vector<const chat_command_parameter_def*> visible = visible_parameters(command, role_level);
		const bool takes_flags = chat_command_takes_flags(command);
		std::vector<chat_word_reading> readings(words.size());
		std::vector<const chat_command_parameter_def*> named;
		for (std::size_t at = 0; at < words.size(); ++at)
		{
			if (!takes_flags || !is_chat_flag(words[at]))
			{
				continue; // a plain word: bound below
			}
			chat_word_reading& reading = readings[at];
			reading.role = chat_word_role::flag;
			const std::optional<std::string> name = chat_flag_name(words[at]);
			if (!name.has_value())
			{
				continue; // the retired single-dash form names nothing
			}
			// a parameter by that name wins over the --on / --off switch
			reading.parameter = named_parameter(visible, *name);
			if (reading.parameter == nullptr)
			{
				const std::optional<std::int64_t> state = switch_state(*name);
				if (state.has_value())
				{
					reading.parameter = sole_boolean(visible);
					reading.state = *state;
				}
			}
			if (reading.parameter == nullptr)
			{
				continue;
			}
			named.push_back(reading.parameter);
			const bool takes_value = reading.parameter->value_kind != chat_value_kind::boolean;
			const bool has_next = at + 1 < words.size() && !is_chat_flag(words[at + 1]);
			// HB-0840: a value_optional flag takes the next word only when it fits; otherwise it stands alone
			const bool next_fits = has_next && (!reading.parameter->value_optional ||
			                                    check_value(words[at + 1], reading.parameter->value_kind).has_value());
			if (takes_value && next_fits)
			{
				readings[at + 1].role = chat_word_role::flag_value;
				readings[at + 1].parameter = reading.parameter;
				++at;
			}
		}
		// the plain words bind, in order, to the value parameters no flag named (never to a flag_only one)
		std::vector<const chat_command_parameter_def*> slots;
		for (const chat_command_parameter_def* parameter : visible)
		{
			if (parameter->value_kind != chat_value_kind::boolean && !parameter->flag_only &&
			    std::ranges::find(named, parameter) == named.end())
			{
				slots.push_back(parameter);
			}
		}
		std::size_t next_slot = 0;
		for (chat_word_reading& reading : readings)
		{
			if (reading.role == chat_word_role::positional)
			{
				reading.parameter = next_slot < slots.size() ? slots[next_slot] : nullptr;
				++next_slot;
			}
		}
		return readings;
	}

	std::optional<std::string_view> chat_command_invoker(std::string_view line)
	{
		if (line.empty() || line[0] != chat_command_prefix)
		{
			return std::nullopt;
		}
		std::size_t end = 1;
		while (end < line.size() && !is_space(line[end]))
		{
			++end;
		}
		return line.substr(1, end - 1);
	}

	chat_command_parse_result parse_chat_command(std::string_view line, const chat_command_def& command,
	                                             std::uint16_t role_level, std::vector<parsed_argument>& out)
	{
		const std::optional<std::string_view> invoker = chat_command_invoker(line);
		if (!invoker.has_value())
		{
			return notice(chat_command_notice::unknown_command, {std::string(line)});
		}
		if (command.role_level > role_level)
		{
			return notice(chat_command_notice::unknown_command, {std::string(*invoker)});
		}
		const std::string_view rest = line.substr(1 + invoker->size());
		const std::vector<std::string> arguments = split_arguments(rest, visible_parameters(command, role_level));
		return validate_chat_command(arguments, command, role_level, out);
	}

	chat_command_parse_result validate_chat_command(std::span<const std::string> arguments,
	                                                const chat_command_def& command, std::uint16_t role_level,
	                                                std::vector<parsed_argument>& out)
	{
		if (command.role_level > role_level)
		{
			return notice(chat_command_notice::unknown_command, {command.invoker});
		}
		const std::vector<const chat_command_parameter_def*> visible = visible_parameters(command, role_level);
		const std::string too_many = std::to_string(visible.size());
		// every word travels as one request argument, so a line past the request's bound cannot be sent whole
		if (arguments.size() > hb::shared::net::chat_command_request::max_arguments)
		{
			return notice(chat_command_notice::too_many_arguments, {too_many});
		}
		const std::vector<chat_word_reading> readings = read_chat_words(arguments, command, role_level);
		std::vector<std::optional<parsed_argument>> bound(visible.size()); // by index in `visible`
		// HB-0734: the flags first, with the value word each named parameter takes
		for (std::size_t at = 0; at < readings.size(); ++at)
		{
			const chat_word_reading& reading = readings[at];
			if (reading.role != chat_word_role::flag)
			{
				continue;
			}
			const std::string& word = arguments[at];
			// unknown, above the role, retired or an unanswerable switch: all read alike, so nothing gated shows
			if (reading.parameter == nullptr)
			{
				return notice(chat_command_notice::bad_value, {word, word});
			}
			const std::size_t index = index_in(visible, reading.parameter);
			if (bound[index].has_value())
			{
				return notice(chat_command_notice::too_many_arguments, {too_many}); // named twice
			}
			if (reading.parameter->value_kind == chat_value_kind::boolean)
			{
				const bool set = reading.state != 0;
				bound[index] = parsed_argument{chat_value_kind::boolean, std::string(set ? flag_set_text : flag_clear_text),
				                               reading.state, true};
				continue;
			}
			const bool has_value_word = at + 1 < readings.size() && readings[at + 1].role == chat_word_role::flag_value;
			if (!has_value_word && reading.parameter->value_optional)
			{
				// HB-0840: `--store` alone - present, with no value word
				bound[index] = parsed_argument{.value_kind = reading.parameter->value_kind, .has_value = false};
				continue;
			}
			if (!has_value_word)
			{
				return notice(chat_command_notice::bad_value, {reading.parameter->name_key, word}); // no value word
			}
			std::optional<parsed_argument> value = check_value(arguments[at + 1], reading.parameter->value_kind);
			if (!value.has_value())
			{
				return notice(chat_command_notice::bad_value, {reading.parameter->name_key, arguments[at + 1]});
			}
			bound[index] = std::move(*value);
		}
		// then the plain word count: one past the last value parameter does not exist for this caller
		std::vector<bool> plain(visible.size(), false);
		for (const chat_word_reading& reading : readings)
		{
			if (reading.role != chat_word_role::positional)
			{
				continue;
			}
			if (reading.parameter == nullptr)
			{
				return notice(chat_command_notice::too_many_arguments, {too_many});
			}
			plain[index_in(visible, reading.parameter)] = true;
		}
		for (std::size_t at = 0; at < visible.size(); ++at)
		{
			if (!bound[at].has_value() && !plain[at] && !visible[at]->is_optional)
			{
				return notice(chat_command_notice::missing_argument, {visible[at]->name_key});
			}
		}
		// then each plain word's value
		for (std::size_t at = 0; at < readings.size(); ++at)
		{
			if (readings[at].role != chat_word_role::positional)
			{
				continue;
			}
			const std::size_t index = index_in(visible, readings[at].parameter);
			std::optional<parsed_argument> value = check_value(arguments[at], visible[index]->value_kind);
			if (!value.has_value())
			{
				return notice(chat_command_notice::bad_value, {visible[index]->name_key, arguments[at]});
			}
			bound[index] = std::move(*value);
		}
		std::size_t given = 0; // one past the last visible index any argument reached
		for (std::size_t at = 0; at < bound.size(); ++at)
		{
			if (bound[at].has_value())
			{
				given = at + 1;
			}
		}
		std::vector<parsed_argument> parsed(given);
		for (std::size_t at = 0; at < given; ++at)
		{
			if (bound[at].has_value())
			{
				parsed[at] = std::move(*bound[at]);
				continue;
			}
			parsed[at].value_kind = visible[at]->value_kind;
			parsed[at].present = false;
		}
		out = std::move(parsed);
		return notice(chat_command_notice::ok);
	}

	std::vector<std::string> chat_command_arguments(std::string_view line, const chat_command_def& command,
	                                               std::uint16_t role_level)
	{
		const std::optional<std::string_view> invoker = chat_command_invoker(line);
		if (!invoker.has_value())
		{
			return {};
		}
		return split_arguments(line.substr(1 + invoker->size()), visible_parameters(command, role_level));
	}

	std::vector<std::uint8_t> serialize_chat_commands_blob(std::span<const chat_command_def> commands,
	                                                       std::uint16_t role_level)
	{
		std::vector<const chat_command_def*> rows;
		for (const chat_command_def& command : commands)
		{
			if (command.role_level <= role_level)
			{
				rows.push_back(&command);
			}
		}
		std::ranges::sort(rows, [](const chat_command_def* a, const chat_command_def* b) { return a->id < b->id; });

		hb::shared::net::payload_writer writer;
		writer.write_u16(static_cast<std::uint16_t>(
			std::min<std::size_t>(rows.size(), std::numeric_limits<std::uint16_t>::max())));
		for (const chat_command_def* command : rows)
		{
			writer.write_u16(command->id);
			writer.write_u8(static_cast<std::uint8_t>(command->category));
			writer.write_string(command->invoker);
			writer.write_string(command->description_key);
			const std::vector<const chat_command_parameter_def*> visible = visible_parameters(*command, role_level);
			writer.write_u8(static_cast<std::uint8_t>(
				std::min<std::size_t>(visible.size(), std::numeric_limits<std::uint8_t>::max())));
			for (const chat_command_parameter_def* parameter : visible)
			{
				writer.write_u8(parameter->position);
				writer.write_u8(static_cast<std::uint8_t>(parameter->value_kind));
				writer.write_u8(chat_parameter_flags_of(*parameter));
				writer.write_string(parameter->name_key);
				writer.write_string(parameter->description_key);
				const std::size_t choice_count = std::min(parameter->choices.size(), max_chat_choices);
				writer.write_u8(static_cast<std::uint8_t>(choice_count));
				for (std::size_t choice = 0; choice < choice_count; ++choice)
				{
					writer.write_string(parameter->choices[choice]);
				}
			}
		}
		return writer.take_bytes();
	}

	std::optional<std::vector<chat_command_def>> parse_chat_commands_blob(std::span<const std::uint8_t> bytes)
	{
		hb::shared::net::payload_reader reader(bytes);
		std::vector<chat_command_def> commands;
		const std::size_t count = reader.read_u16();
		for (std::size_t row = 0; row < count && reader.is_valid(); ++row)
		{
			chat_command_def command;
			command.id = reader.read_u16();
			command.category = chat_command_category_of(reader.read_u8());
			command.invoker = reader.read_string();
			command.description_key = reader.read_string();
			const std::size_t parameter_count = reader.read_u8();
			for (std::size_t at = 0; at < parameter_count && reader.is_valid(); ++at)
			{
				chat_command_parameter_def parameter;
				parameter.position = reader.read_u8();
				const std::uint8_t kind = reader.read_u8();
				if (kind < first_chat_value_kind || kind > last_chat_value_kind)
				{
					return std::nullopt;
				}
				parameter.value_kind = static_cast<chat_value_kind>(kind);
				const std::uint8_t flags = reader.read_u8();
				parameter.is_optional = (flags & chat_parameter_flag_optional) != 0;
				parameter.value_optional = (flags & chat_parameter_flag_value_optional) != 0;
				parameter.flag_only = (flags & chat_parameter_flag_flag_only) != 0;
				parameter.name_key = reader.read_string();
				parameter.description_key = reader.read_string();
				const std::size_t choice_count = reader.read_u8();
				for (std::size_t choice = 0; choice < choice_count && reader.is_valid(); ++choice)
				{
					parameter.choices.push_back(reader.read_string());
				}
				command.parameters.push_back(std::move(parameter));
			}
			commands.push_back(std::move(command));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt;
		}
		return commands;
	}

} // namespace hb::shared::game
