#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{
	struct affix_grant;
	struct item_definition;
	class item_service;
} // namespace hb::server

namespace hb::server::chat_commands
{

	// HB-0593: /createitem <item> [amount=1] [player=self] [force=false] - items into an online player's bag. The bag
	// limit holds unless force, which fills new rows up to the bag's ceiling; a top-up never needs a slot.
	// HB-0840 (item_affixes_contracts.md E.14): --store [id] rolls each copy from an affix store, --affix
	// <id or name> places one (F.5); neither = no roll.
	class cmd_create_item final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

		// E.14's checks in order; empty on success with `plan` filled (what --store / --affix ask for), else
		// the refusal's notice arguments.
		[[nodiscard]] static std::vector<std::string> check_affix_request(
			const item_service& items, const item_definition& def,
			std::span<const hb::shared::game::parsed_argument> args, affix_grant& plan);

		static constexpr std::int64_t min_amount = 1;
		// The grant path counts in int; anything the bag cannot take is reported as partial, never lost.
		static constexpr std::int64_t max_amount = std::numeric_limits<std::int32_t>::max();
		static constexpr std::int64_t default_amount = 1;

	private:
		static constexpr std::size_t item_at = 0;
		static constexpr std::size_t amount_at = 1;
		static constexpr std::size_t player_at = 2;
		static constexpr std::size_t force_at = 3;
		static constexpr std::size_t store_at = 4;
		static constexpr std::size_t affix_at = 5;
		static constexpr std::string_view ok_affix_key = "chatcmd.item_create.ok_affix";
		static constexpr std::string_view ok_no_affix_key = "chatcmd.item_create.ok_no_affix";
		static constexpr std::string_view ok_store_key = "chatcmd.item_create.ok_store";
		static constexpr std::string_view fail_store_and_affix_key = "chatcmd.item_create.fail.store_and_affix";
		static constexpr std::string_view fail_item_class_key = "chatcmd.item_create.fail.item_class";
		static constexpr std::string_view fail_no_store_key = "chatcmd.item_create.fail.no_store";
		static constexpr std::string_view fail_store_key = "chatcmd.item_create.fail.store";
		static constexpr std::string_view fail_store_item_key = "chatcmd.item_create.fail.store_item";
		static constexpr std::string_view fail_affix_key = "chatcmd.item_create.fail.affix";
		static constexpr std::string_view fail_affix_item_key = "chatcmd.item_create.fail.affix_item";
		static constexpr std::string_view amount_name_key = "chatcmd.item_create.param.amount";
		static constexpr std::string_view ok_key = "chatcmd.item_create.ok";
		static constexpr std::string_view partial_key = "chatcmd.item_create.partial";
		static constexpr std::string_view fail_item_key = "chatcmd.item_create.fail.item";
		static constexpr std::string_view fail_ambiguous_key = "chatcmd.item_create.fail.ambiguous";
		static constexpr std::string_view fail_player_key = "chatcmd.item_create.fail.player";
		static constexpr std::string_view fail_full_key = "chatcmd.item_create.fail.full";
		static constexpr std::string_view fail_unique_key = "chatcmd.item_create.fail.unique";
		static constexpr std::string_view partial_unique_key = "chatcmd.item_create.partial_unique";
	};

} // namespace hb::server::chat_commands
