#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0593: /createitem <item> [amount=1] [player=self] [force=false] - items into an online player's bag. The bag
	// limit holds unless force, which fills new rows up to the bag's ceiling; a top-up never needs a slot.
	class cmd_create_item final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

		static constexpr std::int64_t min_amount = 1;
		// The grant path counts in int; anything the bag cannot take is reported as partial, never lost.
		static constexpr std::int64_t max_amount = std::numeric_limits<std::int32_t>::max();
		static constexpr std::int64_t default_amount = 1;

	private:
		static constexpr std::size_t item_at = 0;
		static constexpr std::size_t amount_at = 1;
		static constexpr std::size_t player_at = 2;
		static constexpr std::size_t force_at = 3;
		static constexpr std::string_view amount_name_key = "chatcmd.item_create.param.amount";
		static constexpr std::string_view ok_key = "chatcmd.item_create.ok";
		static constexpr std::string_view partial_key = "chatcmd.item_create.partial";
		static constexpr std::string_view fail_item_key = "chatcmd.item_create.fail.item";
		static constexpr std::string_view fail_ambiguous_key = "chatcmd.item_create.fail.ambiguous";
		static constexpr std::string_view fail_player_key = "chatcmd.item_create.fail.player";
		static constexpr std::string_view fail_full_key = "chatcmd.item_create.fail.full";
	};

} // namespace hb::server::chat_commands
