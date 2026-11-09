#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0593: /removeitem <player> <item> [amount=1] - takes items from an online player, bag and worn rows lowest
	// row id first (a currency from its stacks). Asking for more than is held takes everything held.
	class cmd_remove_item final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

		static constexpr std::int64_t min_amount = 1;
		// The removal path counts in int.
		static constexpr std::int64_t max_amount = std::numeric_limits<std::int32_t>::max();
		static constexpr std::int64_t default_amount = 1;

	private:
		static constexpr std::size_t player_at = 0;
		static constexpr std::size_t item_at = 1;
		static constexpr std::size_t amount_at = 2;
		static constexpr std::string_view amount_name_key = "chatcmd.item_remove.param.amount";
		static constexpr std::string_view ok_key = "chatcmd.item_remove.ok";
		static constexpr std::string_view partial_key = "chatcmd.item_remove.partial";
		static constexpr std::string_view fail_player_key = "chatcmd.item_remove.fail.player";
		static constexpr std::string_view fail_none_key = "chatcmd.item_remove.fail.none";
		// the create command's text says it whole: several items share that name, use its id
		static constexpr std::string_view fail_ambiguous_key = "chatcmd.item_create.fail.ambiguous";
	};

} // namespace hb::server::chat_commands
