#pragma once

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0843: a localized text the SERVER names but never resolves. A system letter's subject or body may hold one; the
// client turns it into its own lang.json phrase, with each argument resolved from the cache. Only a SYSTEM letter's
// text is read this way (a player can never send one), so a player cannot forge it; anything malformed is shown raw.
//
//   reference := "@loc|" key { "|" name "=" kind "," value }
//   key, name := [a-z0-9_.]+, at most reference_token_max bytes
//   kind      := item         value = an item's internal name        -> item.<value>.name (loc_item)
//              | unique_group value = a uniqueness group's name      -> item.unique_group.<value>.name (loc_item)
//              | spell / creature / map / affix   value = that content's internal name (HB-0902)
//              | int          value = a signed decimal integer       -> the number
//              | text         value = printable ASCII without '|'    -> shown as it is
//
// The phrase's {name} placeholders take the arguments. Example: "@loc|mail.unique_moved.body|item=item,xelima_blade|
// group=unique_group,special_ability|n=int,1".
namespace hb::shared::game::loc_reference
{

	inline constexpr std::string_view prefix = "@loc|";
	inline constexpr char field_separator = '|';
	inline constexpr char name_separator = '=';
	inline constexpr char kind_separator = ',';
	// a key, a name or a content internal name: the authored names' bound, with room to spare
	inline constexpr std::size_t reference_token_max = 96;

	enum class argument_kind : std::uint8_t
	{
		item,
		unique_group,
		spell,
		creature,
		map,
		affix,
		integer,
		text,
	};

	struct argument
	{
		std::string name;
		argument_kind kind = argument_kind::text;
		std::string value;

		[[nodiscard]] bool operator==(const argument&) const = default;
	};

	struct reference
	{
		std::string key;
		std::vector<argument> arguments;

		[[nodiscard]] bool operator==(const reference&) const = default;
	};

	// HB-0902: a chat-command reply argument that names server content travels as one typed token
	// "@ref|<kind>,<value>" (kind: item, unique_group, spell, creature, map, affix; value = the internal name). The client
	// resolves it from its cache and shows the raw value when the content has no localization; any other argument is plain.
	inline constexpr std::string_view argument_prefix = "@ref|";
	// The token for a content name; the value itself when it does not fit the kind (shown raw).
	[[nodiscard]] std::string typed_argument(argument_kind kind, std::string_view value);
	// Player-typed or player-owned text echoed in a reply goes through here: a leading space keeps an "@ref|" text from
	// matching argument_prefix, so the client shows it as received. typed_argument is the only token producer.
	[[nodiscard]] std::string plain_arg(std::string_view text);
	// The argument (name empty) a token holds; nullopt when the text is not a well-formed token (show it raw).
	[[nodiscard]] std::optional<argument> parse_typed_argument(std::string_view text);
	// The wire spelling of a kind ("item", "unique_group", "int", "text").
	[[nodiscard]] std::string_view kind_name(argument_kind kind);
	// The reference as text; nullopt when a key, name or value breaks the grammar (the caller logs and sends nothing).
	[[nodiscard]] std::optional<std::string> build(const reference& text);
	// The reference a text holds; nullopt when it is not one or is malformed (show the text raw).
	[[nodiscard]] std::optional<reference> parse(std::string_view text);

#ifdef DEF_CLAUDE_TESTING
	// build and parse round-trip every kind; a bad key, name, kind or value is refused both ways; plain text is none.
	[[nodiscard]] bool self_test();
#endif

} // namespace hb::shared::game::loc_reference
