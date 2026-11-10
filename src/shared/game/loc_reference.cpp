#include "shared/game/loc_reference.h"

#include "shared/util/ascii.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace hb::shared::game::loc_reference
{

	namespace
	{
		struct kind_spelling
		{
			argument_kind kind = argument_kind::text;
			std::string_view name;
		};
		constexpr std::array<kind_spelling, 8> kind_spellings{{
			{argument_kind::item, "item"},
			{argument_kind::unique_group, "unique_group"},
			{argument_kind::spell, "spell"},
			{argument_kind::creature, "creature"},
			{argument_kind::map, "map"},
			{argument_kind::affix, "affix"},
			{argument_kind::integer, "int"},
			{argument_kind::text, "text"},
		}};

		[[nodiscard]] bool is_token_char(char raw)
		{
			return (raw >= 'a' && raw <= 'z') || (raw >= '0' && raw <= '9') || raw == '_' || raw == '.';
		}

		[[nodiscard]] bool is_name_char(char raw)
		{
			return raw != '.' && is_token_char(raw);
		}

		[[nodiscard]] bool is_token(std::string_view text)
		{
			return !text.empty() && text.size() <= reference_token_max && std::ranges::all_of(text, is_token_char);
		}

		[[nodiscard]] bool is_integer(std::string_view text)
		{
			const std::string_view digits = !text.empty() && text.front() == '-' ? text.substr(1) : text;
			return !digits.empty() && digits.size() <= reference_token_max &&
			       std::ranges::all_of(digits, [](char raw) { return raw >= '0' && raw <= '9'; });
		}

		[[nodiscard]] bool is_plain_text(std::string_view text)
		{
			return std::ranges::all_of(text, [](char raw)
			{
				const auto byte = static_cast<std::uint8_t>(raw);
				return raw != field_separator && byte >= hb::shared::ascii::printable_first &&
				       byte <= hb::shared::ascii::printable_last;
			});
		}

		[[nodiscard]] bool value_fits(argument_kind kind, std::string_view value)
		{
			switch (kind)
			{
			case argument_kind::item:
			case argument_kind::unique_group:
			case argument_kind::spell:
			case argument_kind::creature:
			case argument_kind::map:
			case argument_kind::affix:
				return !value.empty() && value.size() <= reference_token_max && std::ranges::all_of(value, is_name_char);
			case argument_kind::integer:
				return is_integer(value);
			case argument_kind::text:
				return is_plain_text(value);
			}
			return false;
		}

		[[nodiscard]] std::optional<argument_kind> kind_of(std::string_view name)
		{
			const auto found = std::ranges::find(kind_spellings, name, &kind_spelling::name);
			return found != kind_spellings.end() ? std::optional<argument_kind>(found->kind) : std::nullopt;
		}

		[[nodiscard]] std::optional<argument> parse_argument(std::string_view field)
		{
			const std::size_t name_end = field.find(name_separator);
			if (name_end == std::string_view::npos)
			{
				return std::nullopt;
			}
			const std::size_t kind_end = field.find(kind_separator, name_end + 1);
			if (kind_end == std::string_view::npos)
			{
				return std::nullopt;
			}
			const std::string_view name = field.substr(0, name_end);
			const std::optional<argument_kind> kind = kind_of(field.substr(name_end + 1, kind_end - name_end - 1));
			const std::string_view value = field.substr(kind_end + 1);
			if (!is_token(name) || !kind.has_value() || !value_fits(*kind, value))
			{
				return std::nullopt;
			}
			return argument{.name = std::string(name), .kind = *kind, .value = std::string(value)};
		}
	} // namespace

	std::string_view kind_name(argument_kind kind)
	{
		const auto found = std::ranges::find(kind_spellings, kind, &kind_spelling::kind);
		return found != kind_spellings.end() ? found->name : std::string_view{};
	}

	std::optional<std::string> build(const reference& text)
	{
		if (!is_token(text.key))
		{
			return std::nullopt;
		}
		std::string built(prefix);
		built.append(text.key);
		for (const argument& arg : text.arguments)
		{
			if (!is_token(arg.name) || !value_fits(arg.kind, arg.value))
			{
				return std::nullopt;
			}
			built.append(1, field_separator).append(arg.name).append(1, name_separator);
			built.append(kind_name(arg.kind)).append(1, kind_separator).append(arg.value);
		}
		return built;
	}

	std::string typed_argument(argument_kind kind, std::string_view value)
	{
		if (!value_fits(kind, value))
		{
			return std::string(value); // not expressible: shown raw, as an un-localized name is
		}
		std::string built(argument_prefix);
		built.append(kind_name(kind)).append(1, kind_separator).append(value);
		return built;
	}

	std::string plain_arg(std::string_view text)
	{
		std::string plain;
		if (text.starts_with(argument_prefix))
		{
			plain.push_back(' ');
		}
		plain.append(text);
		return plain;
	}

	std::optional<argument> parse_typed_argument(std::string_view text)
	{
		if (!text.starts_with(argument_prefix))
		{
			return std::nullopt;
		}
		const std::string_view rest = text.substr(argument_prefix.size());
		const std::size_t kind_end = rest.find(kind_separator);
		if (kind_end == std::string_view::npos)
		{
			return std::nullopt;
		}
		const std::optional<argument_kind> kind = kind_of(rest.substr(0, kind_end));
		const std::string_view value = rest.substr(kind_end + 1);
		if (!kind.has_value() || !value_fits(*kind, value))
		{
			return std::nullopt;
		}
		return argument{.name = {}, .kind = *kind, .value = std::string(value)};
	}

	std::optional<reference> parse(std::string_view text)
	{
		if (!text.starts_with(prefix))
		{
			return std::nullopt;
		}
		std::string_view rest = text.substr(prefix.size());
		reference parsed;
		bool first = true;
		while (true)
		{
			const std::size_t end = rest.find(field_separator);
			const std::string_view field = rest.substr(0, end);
			if (first)
			{
				if (!is_token(field))
				{
					return std::nullopt;
				}
				parsed.key = std::string(field);
				first = false;
			}
			else
			{
				std::optional<argument> arg = parse_argument(field);
				if (!arg.has_value())
				{
					return std::nullopt;
				}
				parsed.arguments.push_back(std::move(*arg));
			}
			if (end == std::string_view::npos)
			{
				break;
			}
			rest = rest.substr(end + 1);
		}
		return parsed;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test()
	{
		hb::shared::util::self_test_checks check;
		const reference full{.key = "mail.unique_moved.body",
		                     .arguments = {{.name = "item", .kind = argument_kind::item, .value = "xelima_blade"},
		                                   {.name = "group", .kind = argument_kind::unique_group, .value = "special_ability"},
		                                   {.name = "n", .kind = argument_kind::integer, .value = "-12"},
		                                   {.name = "why", .kind = argument_kind::text, .value = "Moved, (see below)."}}};
		const std::optional<std::string> built = build(full);
		check(built.has_value() &&
		          *built == "@loc|mail.unique_moved.body|item=item,xelima_blade|group=unique_group,special_ability|"
		                    "n=int,-12|why=text,Moved, (see below).",
		      "loc reference: the documented spelling");
		check(built.has_value() && parse(*built) == full, "loc reference: build and parse round-trip every kind");
		const reference bare{.key = "mail.unique_moved.subject"};
		check(build(bare) == "@loc|mail.unique_moved.subject" && parse("@loc|mail.unique_moved.subject") == bare,
		      "loc reference: a key with no argument");
		check(!build({.key = "Mail.Bad"}).has_value() && !build({.key = ""}).has_value(),
		      "loc reference: a key outside [a-z0-9_.] is refused");
		check(!build({.key = "k", .arguments = {{.name = "n", .kind = argument_kind::integer, .value = "1x"}}})
		           .has_value() &&
		          !build({.key = "k", .arguments = {{.name = "t", .kind = argument_kind::text, .value = "a|b"}}})
		               .has_value() &&
		          !build({.key = "k", .arguments = {{.name = "i", .kind = argument_kind::item, .value = "a.b"}}})
		               .has_value(),
		      "loc reference: a value breaking its kind is refused");
		check(!parse("plain letter text").has_value() && !parse("@loc|").has_value() &&
		          !parse("@loc|key|n=float,1").has_value() && !parse("@loc|key|n").has_value() &&
		          !parse("@loc|key|n=int,").has_value() && !parse("@loc|key||n=int,1").has_value(),
		      "loc reference: plain text, an empty key, an unknown kind or a broken field is not one");
		const std::string typed = typed_argument(argument_kind::item, "staff_of_resurrection");
		check(typed == "@ref|item,staff_of_resurrection" &&
		          parse_typed_argument(typed) ==
		              argument{.name = {}, .kind = argument_kind::item, .value = "staff_of_resurrection"},
		      "typed argument: item round-trips");
		check(typed_argument(argument_kind::map, "Bad Name") == "Bad Name" && !parse_typed_argument("@ref|item,A.b") &&
		          !parse_typed_argument("@ref|bogus,x") && !parse_typed_argument("@ref|item") &&
		          !parse_typed_argument("plain") && !parse_typed_argument("@ref|item,") &&
		          parse_typed_argument(typed_argument(argument_kind::creature, "slime")).has_value(),
		      "typed argument: an unfit value stays raw, a malformed token is not one");
		check(plain_arg(typed) == " " + typed && !parse_typed_argument(plain_arg(typed)).has_value() &&
		          plain_arg("Bob") == "Bob" && plain_arg("") == "",
		      "typed argument: plain_arg turns a typed echo into plain text and leaves other text alone");
		return check.ok();
	}
#endif

} // namespace hb::shared::game::loc_reference
