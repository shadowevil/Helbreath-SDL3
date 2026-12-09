#pragma once

#include "shared/net/protocol.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// HB-0478: the chat command definitions both sides hold, and the ONE parser both run (the client pre-checks a
	// line with it, the server re-runs it on the arguments that arrive). Dispatch is by id; an invoker is only text.

	// What one parameter accepts (hb_world chat_command_parameters.value_kind). Never renumber a value.
	enum class chat_value_kind : std::uint8_t
	{
		integer = 1,       // optional '-', then digits; fits int64
		unsigned_integer = 2, // digits only; fits int64 (never negative)
		text_word = 3,     // one printable word, no spaces
		text_rest = 4,     // the rest of the line, spaces included; only as the LAST parameter
		player_name = 5,   // letters and digits, 1..character_name_size
		item_ref = 6,      // a numeric id or an internal name; whether it exists is the command's check
		creature_ref = 7,  // the same shape as item_ref
		map_ref = 8,       // the same shape as item_ref
		boolean = 9,       // set only by a flag (HB-0734): --<name>, or --on/--true/--off/--false when it is the only one and a switch
		// HB-0593: parsed as item_ref; its dropdown lists the items held by the player named in the nearest earlier
		// player_name argument (chat_value_query / chat_value_options)
		held_item_ref = 10,
		// HB-0840: parsed as item_ref; names an affix (its dropdown lists the affixes), whether it exists is the
		// command's check against the affix catalog
		affix_ref = 11,
	};
	inline constexpr std::uint8_t first_chat_value_kind = 1;
	inline constexpr std::uint8_t last_chat_value_kind = 11;

	// The palette group a command lists under (hb_world chat_commands.category, HB-0529). Never renumber a value.
	enum class chat_command_category : std::uint8_t
	{
		general = 0,
		admin = 1,
		movement = 2,
		items = 3,
		social = 4,
	};
	inline constexpr std::uint8_t last_chat_command_category = 4;

	// A stored category byte; an unknown value lists as general.
	[[nodiscard]] constexpr chat_command_category chat_command_category_of(std::uint8_t value)
	{
		if (value > last_chat_command_category)
		{
			return chat_command_category::general;
		}
		return static_cast<chat_command_category>(value);
	}

	// The leading byte that makes a chat line a command.
	inline constexpr char chat_command_prefix = '/';
	// The lowest role: a player. A missing character_roles row, or is_gm_available = 0, means this.
	inline constexpr std::uint16_t player_role_level = 0;
	// The lowest Game Master role (hb_world roles 'role.gm', HB-0479): GM mode is open at this effective role and up.
	inline constexpr std::uint16_t gm_role_level = 50;

	struct chat_command_parameter_def
	{
		std::uint8_t position = 0; // 0-based argument position
		chat_value_kind value_kind = chat_value_kind::text_word;
		bool is_optional = false;
		std::uint16_t role_level = player_role_level; // server only: not in the cache blob (the blob is filtered)
		std::string name_key;
		std::string description_key;
		std::vector<std::string> choices; // HB-0570: raw allowed values, empty = free input; at most max_chat_choices
		bool value_optional = false; // HB-0840: `--<name>` may stand without its value word
		bool flag_only = false;      // HB-0840: bound only as `--<name>`, never by a plain word
	};

	// Most choices one parameter advertises (the blob carries the count in a u8).
	inline constexpr std::size_t max_chat_choices = 255;

	struct chat_command_def
	{
		std::uint16_t id = 0;
		chat_command_category category = chat_command_category::general;
		std::string invoker; // without the leading '/'
		std::uint16_t role_level = player_role_level; // server only: not in the cache blob (the blob is filtered)
		std::string description_key;
		std::vector<chat_command_parameter_def> parameters; // sorted by position, positions 0..n-1
	};

	// One argument that passed its value_kind check. `text` is always the raw argument; `number` holds an integer,
	// unsigned or boolean (0/1) value.
	struct parsed_argument
	{
		chat_value_kind value_kind = chat_value_kind::text_word;
		std::string text;
		std::int64_t number = 0;
		// false for a left-out optional that a later parameter was given past: it holds no value
		bool present = true;
		// HB-0840: false for a value_optional flag given alone (`--store`): present, but no value word
		bool has_value = true;
	};

	// Whether the argument at `at` was given: within the list and not a skipped optional.
	[[nodiscard]] inline bool has_argument(std::span<const parsed_argument> args, std::size_t at)
	{
		return at < args.size() && args[at].present;
	}

	// HB-0734: options are double-dash flags, anywhere after the invoker, any case. <name> is a parameter's name_key
	// last segment ("chatcmd.learn_spell.param.force" -> force).
	//   --<name>          sets a boolean parameter
	//   --on / --true     set, --off / --false clear, the command's only visible boolean when it is an on/off
	//                     switch (named state or force; HB-0910), else unknown; a parameter named so wins
	//   --<name> <value>  gives any other parameter by name; the next word is its value
	// The remaining plain words bind, in order, to the value parameters not named. A boolean is never a plain word,
	// and a single-dash word ("-force", a dash then a letter) is refused; "-5" stays a value. Commands with a
	// text_rest parameter take flags only when they also have a boolean or flag_only parameter (HB-0886); such a
	// command reads its words left to right, and the first plain word that lands on the text_rest slot takes the rest
	// of the line whole (a dash word after it is text).
	inline constexpr char chat_flag_dash = '-';
	// what starts every flag word; a flag's name follows it
	inline constexpr std::string_view chat_flag_prefix = "--";
	inline constexpr char chat_name_key_separator = '.';

	// The lowered name of a flag word ("--" then a letter); nullopt otherwise, the refused single-dash form included.
	[[nodiscard]] std::optional<std::string> chat_flag_name(std::string_view word);
	// Whether a word is dash-shaped (one or two dashes, then a letter): a flag or the refused single-dash form, never
	// a value.
	[[nodiscard]] bool is_chat_flag(std::string_view word);
	// The name a flag sets a parameter by: its name_key's last segment, lowered.
	[[nodiscard]] std::string chat_parameter_flag_name(const chat_command_parameter_def& parameter);
	// HB-0910: the parameter --on / --true / --off / --false set or clear at `role_level`: the command's sole visible
	// boolean, when it is an on/off switch by name (state or force); null when switch words reach nothing. The parser
	// and the client's completion both ask this one rule.
	[[nodiscard]] const chat_command_parameter_def* chat_switch_target(const chat_command_def& command,
	                                                                   std::uint16_t role_level);
	// Whether the command reads flags at all: false for a text_rest command with no boolean or flag_only parameter.
	[[nodiscard]] bool chat_command_takes_flags(const chat_command_def& command);

	// How the parser reads one word (HB-0734); the client's completion walks the same reading.
	enum class chat_word_role : std::uint8_t
	{
		positional = 0, // binds to the next value parameter not named; `parameter` null past the last one
		flag = 1,       // a dash word; `parameter` null when it names nothing the caller can see
		flag_value = 2, // the word after a --<name> of a value parameter
	};

	struct chat_word_reading
	{
		chat_word_role role = chat_word_role::positional;
		const chat_command_parameter_def* parameter = nullptr; // points into the command passed in
		std::int64_t state = 1; // a flag on a boolean: 1 sets it, 0 clears it
	};

	// One reading per word, at the caller's role. Readings never refuse: validate_chat_command does.
	[[nodiscard]] std::vector<chat_word_reading> read_chat_words(std::span<const std::string> words,
	                                                             const chat_command_def& command,
	                                                             std::uint16_t role_level);

	// The outcome of a parse: the wire code, and its raw arguments for the notice (at most
	// chat_command_result::max_arguments).
	//   ok                 - no arguments
	//   unknown_command    - {0} the invoker as typed (also the answer for a command above the caller's role); the
	//                        SERVER's reply carries no argument, so it reads the same whether the id is gated or absent
	//   missing_argument   - {0} the missing parameter's name_key
	//   bad_value          - {0} the parameter's name_key, {1} the raw value
	//   too_many_arguments - {0} how many arguments the command takes at the caller's role
	struct chat_command_parse_result
	{
		hb::shared::net::chat_command_notice code = hb::shared::net::chat_command_notice::ok;
		std::vector<std::string> notice_arguments;
	};

	// The invoker of a command line: the word after the '/', nullopt when `line` is not a command.
	[[nodiscard]] std::optional<std::string_view> chat_command_invoker(std::string_view line);

	// Splits a whole command line ("/invoker a b rest of line") by `command`'s parameters, then validates it; a
	// text_rest parameter takes the remainder whole. Fills `out` only on ok.
	[[nodiscard]] chat_command_parse_result parse_chat_command(std::string_view line, const chat_command_def& command,
	                                                           std::uint16_t role_level,
	                                                           std::vector<parsed_argument>& out);

	// The line's arguments as typed, split as parse_chat_command splits them: what a client sends on the wire, flags
	// included (the server re-runs validate_chat_command on them).
	[[nodiscard]] std::vector<std::string> chat_command_arguments(std::string_view line, const chat_command_def& command,
	                                                             std::uint16_t role_level);

	// Validates arguments already split (the server's path: they arrive one per wire argument). Order: the
	// command's role (above it = unknown_command), more words than a request carries (too_many_arguments), the
	// flags (an unknown one, one above the role, a single-dash word, or --on/--off without exactly one visible
	// boolean is bad_value {flag, flag}; a parameter named twice is too_many_arguments; a --<name> with no value
	// word is bad_value {name_key, flag}, a value that does not fit bad_value {name_key, value}), the plain word
	// count (a parameter above the role does not exist, so supplying it is too_many_arguments), then each plain
	// word's value_kind. Fills `out` only on ok: one entry per visible parameter up to the last given, a skipped
	// optional marked not present.
	[[nodiscard]] chat_command_parse_result validate_chat_command(std::span<const std::string> arguments,
	                                                              const chat_command_def& command,
	                                                              std::uint16_t role_level,
	                                                              std::vector<parsed_argument>& out);

	// Cache resource chat_commands (19), little-endian: u16 row count, then per row u16 id, u8 category, string
	// invoker, string description_key, u8 param_count, then per param u8 position, u8 value_kind, u8 flags (bit 0
	// optional, bit 1 value_optional, bit 2 flag_only; HB-0840), string name_key, string description_key, u8
	// choice_count, then choice_count strings (HB-0570, raw values). A string is u16 length + bytes. Rows are only
	// those at or below the session's role, each with only its parameters at or below it; the role levels themselves
	// never travel.
	[[nodiscard]] std::vector<std::uint8_t> serialize_chat_commands_blob(std::span<const chat_command_def> commands,
	                                                                     std::uint16_t role_level);
	// The client's parse of that blob; nullopt on a malformed blob.
	[[nodiscard]] std::optional<std::vector<chat_command_def>> parse_chat_commands_blob(
		std::span<const std::uint8_t> bytes);

} // namespace hb::shared::game
