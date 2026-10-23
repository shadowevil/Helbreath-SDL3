#include "chat_command_parse.h"

#include <algorithm>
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
		// an internal content name: lowercase [a-z0-9_], the map_name_size cap less its terminator
		constexpr std::size_t max_internal_name_size = hb::shared::net::map_name_size - 1;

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

		// HB-0732: a dash flag is one or two dashes and then a letter (so "-5" stays a negative integer)
		constexpr std::size_t max_flag_dashes = 2;
		constexpr std::string_view flag_on_text = "on"; // the raw text a flag stands for

		[[nodiscard]] std::optional<std::int64_t> to_boolean(std::string_view text)
		{
			const std::string value = lowered(text);
			if (value == "1" || value == "true" || value == "on" || value == "yes")
			{
				return 1;
			}
			if (value == "0" || value == "false" || value == "off" || value == "no")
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
			{
				const std::optional<std::int64_t> value = to_boolean(raw);
				if (!value.has_value())
				{
					return std::nullopt;
				}
				parsed.number = *value;
				return parsed;
			}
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
		std::size_t dashes = 0;
		while (dashes < word.size() && dashes < max_flag_dashes && word[dashes] == chat_flag_dash)
		{
			++dashes;
		}
		if (dashes == 0 || dashes >= word.size() || std::isalpha(static_cast<unsigned char>(word[dashes])) == 0)
		{
			return std::nullopt;
		}
		return lowered(word.substr(dashes));
	}

	bool is_chat_flag(std::string_view word)
	{
		return chat_flag_name(word).has_value();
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
		// HB-0732: the dash flags leave the stream first; each sets a visible boolean on, by its index in `visible`
		const bool takes_flags = chat_command_takes_flags(command);
		std::vector<std::size_t> flagged;
		std::vector<std::string_view> positional;
		for (const std::string& argument : arguments)
		{
			const std::optional<std::string> name = takes_flags ? chat_flag_name(argument) : std::nullopt;
			if (!name.has_value())
			{
				positional.emplace_back(argument);
				continue;
			}
			// only a visible boolean answers to a flag: one above the role reads as unknown, never as gated
			const auto shown = std::ranges::find_if(visible, [&name](const chat_command_parameter_def* parameter)
			{
				return parameter->value_kind == chat_value_kind::boolean && chat_parameter_flag_name(*parameter) == *name;
			});
			if (shown == visible.end())
			{
				return notice(chat_command_notice::bad_value, {argument, argument});
			}
			const auto index = static_cast<std::size_t>(shown - visible.begin());
			if (std::ranges::find(flagged, index) != flagged.end())
			{
				return notice(chat_command_notice::too_many_arguments, {too_many}); // the same flag twice
			}
			flagged.push_back(index);
		}
		// the positional tokens bind, in order, to the visible parameters no flag set
		std::vector<std::size_t> slots;
		for (std::size_t at = 0; at < visible.size(); ++at)
		{
			if (std::ranges::find(flagged, at) == flagged.end())
			{
				slots.push_back(at);
			}
		}
		if (positional.size() > slots.size())
		{
			return notice(chat_command_notice::too_many_arguments, {too_many});
		}
		for (std::size_t at = positional.size(); at < slots.size(); ++at)
		{
			if (!visible[slots[at]]->is_optional)
			{
				return notice(chat_command_notice::missing_argument, {visible[slots[at]]->name_key});
			}
		}
		std::size_t given = 0; // one past the last visible index any argument reached
		for (std::size_t at = 0; at < positional.size(); ++at)
		{
			given = std::max(given, slots[at] + 1);
		}
		for (const std::size_t index : flagged)
		{
			given = std::max(given, index + 1);
		}
		std::vector<parsed_argument> parsed(given);
		for (std::size_t at = 0; at < given; ++at)
		{
			parsed[at].value_kind = visible[at]->value_kind;
			parsed[at].present = false;
		}
		for (std::size_t at = 0; at < positional.size(); ++at)
		{
			const std::size_t index = slots[at];
			std::optional<parsed_argument> value = check_value(positional[at], visible[index]->value_kind);
			if (!value.has_value())
			{
				return notice(chat_command_notice::bad_value, {visible[index]->name_key, std::string(positional[at])});
			}
			parsed[index] = std::move(*value);
		}
		for (const std::size_t index : flagged)
		{
			parsed[index].text = std::string(flag_on_text);
			parsed[index].number = 1;
			parsed[index].present = true;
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
				writer.write_u8(parameter->is_optional ? 1 : 0);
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
				parameter.is_optional = reader.read_u8() != 0;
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
