#pragma once

#include "shared/game/chat_command_parse.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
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

	// HB-0570: one value a parameter can take: `label` is what the list shows (a localized name), `value` is what
	// is inserted (the internal name, or a choice's raw text).
	struct chat_value_candidate
	{
		std::string label;
		std::string value;
		bool placeholder = false; // HB-0593: a status line ("loading", "not online"): shown, never filtered or picked
	};
	// The source of the cache-backed candidates (item_ref, creature_ref, affix_ref), the nearby players (player_name) and the server-backed ones
	// (held_item_ref, which reads the player named in `earlier_args` and asks the server under `command_id`); other
	// kinds return nothing. A parameter's own `choices` need no provider. `earlier_args` are the finished arguments
	// before the caret's, so their count is the caret's parameter position.
	using chat_value_provider = std::function<std::vector<chat_value_candidate>(
		hb::shared::game::chat_value_kind kind, std::uint16_t command_id, std::span<const std::string> earlier_args)>;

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

		// HB-0529 palette: how well a typed query matches a command's invoker and its description text.
		// -1 = no match, 0 = an empty query (everything), higher = better (invoker prefix, invoker substring,
		// description substring, then loose in-order letters of either).
		[[nodiscard]] static int match_score(std::string_view query, std::string_view invoker,
		                                     std::string_view description);
		// The 0-based parameter the caret is on, for `typed` (no leading '/') once its invoker is resolved: the
		// finished words after the invoker, held at the last parameter (a text_rest one swallows the rest).
		[[nodiscard]] static std::size_t argument_index(std::string_view typed,
		                                                const hb::shared::game::chat_command_def& entry);
		// The part of `typed` (no leading '/') the live check may judge: without the word under the caret when a
		// completion (`completing`) or a flag still being typed holds it, and without a trailing flag that waits for its
		// value. Finished words stay, so their errors still show.
		[[nodiscard]] static std::string checkable_line(std::string_view typed, const hb::shared::game::chat_command_def& entry,
		                                                bool completing);
		// The grey completion of the word being typed: the rest of an invoker, or of a parameter's --name (and
		// --on / --off / --true / --false for a sole boolean). Empty when nothing completes it.
		[[nodiscard]] static std::string ghost_suffix(const chat_command_defs& commands, std::string_view typed,
		                                              const chat_value_provider* provider = nullptr);
		// HB-0570: the text typed so far for the parameter the caret is on ("" = a fresh word), or nullopt once every
		// parameter already has its finished word.
		[[nodiscard]] static std::optional<std::string> value_query(std::string_view typed,
		                                                            const hb::shared::game::chat_command_def& entry);
		// HB-0593: the finished argument words of `typed` (no leading '/') before the caret's word.
		[[nodiscard]] static std::vector<std::string> finished_arguments(std::string_view typed,
		                                                                           const hb::shared::game::chat_command_def& entry);
		// The values `param` offers for `query`, best match first: its own choices, else the provider's list for its
		// kind (placeholders first, unfiltered). Empty when the parameter has no list.
		[[nodiscard]] static std::vector<chat_value_candidate> value_candidates(
			const hb::shared::game::chat_command_parameter_def& param, const chat_value_provider* provider,
			std::string_view query, std::uint16_t command_id = 0, std::span<const std::string> earlier_args = {});
		// HB-0840: whether a kind reads a typed number as an id (the ref kinds), so a typed number is already a value
		[[nodiscard]] static bool reads_numeric_id(hb::shared::game::chat_value_kind kind);
		// HB-0840: whether `word` is already a finished value for a parameter of `kind`, so Enter sends it as typed:
		// one of `values` exactly (case counts: the server's refs are case-sensitive), or a number the kind reads as
		// an id
		[[nodiscard]] static bool value_already_typed(std::string_view word, hb::shared::game::chat_value_kind kind,
		                                              std::span<const std::string> values);

#ifdef DEF_CLAUDE_TESTING
		static bool self_test();
#endif
	};

} // namespace hb::client
