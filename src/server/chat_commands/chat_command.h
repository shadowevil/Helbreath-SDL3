#pragma once

#include "shared/game/account_bans.h"
#include "shared/game/chat_command_parse.h"
#include "shared/game/loc_reference.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{
	class world_runtime;
}

namespace hb::server::chat_commands
{

	// WHY a command ended as it did - server only, for the log and the audit's result_code (hb_player
	// chat_command_log.result_code). The wire never carries role_too_low or parameter_gated: those answer as
	// unknown_command and too_many_arguments. Never renumber a value.
	enum class chat_command_reason : std::uint16_t
	{
		ok = 0,
		unknown_command = 1,
		role_too_low = 2,       // the command exists above the caller's role
		missing_argument = 3,
		bad_value = 4,
		too_many_arguments = 5,
		parameter_gated = 6,    // an argument for a parameter above the caller's role
		rate_limited = 7,
		command_failed = 8,
		malformed = 9,          // a request that did not deserialize
	};

	// HB-0902: a reply argument naming server content, as a typed token the client resolves from its cache.
	using loc_argument_kind = hb::shared::game::loc_reference::argument_kind;

	[[nodiscard]] inline std::string content_ref(loc_argument_kind kind, std::string_view internal_name)
	{
		return hb::shared::game::loc_reference::typed_argument(kind, internal_name);
	}

	// HB-0902: every reply argument that echoes player-typed or player-owned text goes through plain_arg (shared, one
	// definition), so only content_ref() makes a typed token.
	using hb::shared::game::loc_reference::plain_arg;

	// Who ran a command: the caller, as the world knew them when it dispatched.
	struct chat_command_context
	{
		world_runtime& world;
		std::int64_t character_id = 0;
		std::int64_t account_id = 0;
		std::uint16_t role_level = hb::shared::game::player_role_level;
		std::string_view caller_name;
		std::uint16_t request_id = 0; // the request's, for a command that answers later (HB-0477)
		// HB-0885: the chat_command_log id this run's audit row takes; nullopt when none is written (a player's command)
		std::optional<std::int64_t> log_id;
#ifdef DEF_CLAUDE_TESTING
		// HB-0732: a bot running a bot-granted command with no GM role - it may name only bots as its target
		bool bot_grant = false;
#endif
	};

	// Which way an audited item moved (hb_player chat_command_log_items.direction, HB-0593). Never renumber a value.
	enum class chat_command_item_direction : std::uint8_t
	{
		created = 0,
		removed = 1,
	};

	// One item row a command created or removed, for the audit (hb_player chat_command_log_items).
	struct chat_command_created_item
	{
		std::int64_t player_item_id = 0; // player_items.id
		std::int64_t item_id = 0;        // hb_world items id
		std::int64_t quantity = 0;
		std::int64_t color_id = 0;
		chat_command_item_direction direction = chat_command_item_direction::created;
		std::int64_t affix_id = 0; // HB-0840: the copy's affix (chat_command_log_items.affix_id); 0 = none
		std::uint32_t uiid = 0;    // HB-0898: the copy's uiid (chat_command_log_items.uiid); 0 = a stack
	};

	// What a command answers: the wire code and its raw arguments (at most chat_command_result::max_arguments),
	// plus the server-only audit detail: whom it targeted and what it created or removed.
	struct chat_command_result
	{
		hb::shared::net::chat_command_notice code = hb::shared::net::chat_command_notice::ok;
		std::vector<std::string> args;
		std::optional<std::int64_t> target_character_id;
		std::vector<chat_command_created_item> created_items; // removed rows too, by their direction
		// The command answers later itself, echoing context.request_id; nothing is sent at dispatch (HB-0477).
		bool deferred = false;
		// HB-0886: a ban command's database half. The dispatch runs it off the tick with the audit row in its own
		// transaction (deferred), so nothing is audited at dispatch.
		std::optional<hb::shared::game::ban_command> ban_job;
	};

	// HB-0478: one chat command. Its arguments arrive already validated against its hb_world rows by the shared
	// parser; one .h/.cpp per command, registered in all_chat_commands.h.
	class chat_command
	{
	public:
		virtual ~chat_command() = default;

		[[nodiscard]] virtual chat_command_result execute(chat_command_context& context,
		                                                  std::span<const hb::shared::game::parsed_argument> args) = 0;
	};

} // namespace hb::server::chat_commands
