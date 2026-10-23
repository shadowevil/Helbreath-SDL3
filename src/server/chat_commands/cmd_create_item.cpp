#include "server/chat_commands/cmd_create_item.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <optional>
#include <string>
#include <vector>

namespace hb::server::chat_commands
{

	chat_command_result cmd_create_item::execute(chat_command_context& context,
	                                             std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: item_ref, then optional unsigned, player_name and boolean
		const std::int64_t amount =
			hb::shared::game::has_argument(args, amount_at) ? args[amount_at].number : default_amount;
		if (amount < min_amount || amount > max_amount)
		{
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(amount_name_key), args[amount_at].text};
			return result;
		}
		const std::string& item_text = args[item_at].text;
		bool ambiguous = false;
		const item_definition* def = context.world.item_by_ref(item_text, ambiguous);
		if (def == nullptr)
		{
			result.args = {std::string(ambiguous ? fail_ambiguous_key : fail_item_key), item_text};
			return result;
		}
		const std::optional<command_target> resolved = resolve_command_target(context, args, player_at);
		if (!resolved.has_value())
		{
			result.args = {std::string(fail_player_key), args[player_at].text};
			return result;
		}
		const std::int64_t target = resolved->character_id;
		const std::string& target_name = resolved->name;
		result.target_character_id = target;
		const bool force = hb::shared::game::has_argument(args, force_at) && args[force_at].number != 0;
		std::vector<world_runtime::item_row_change> rows;
		const int granted = context.world.give_item(target, def->id, static_cast<int>(amount), force, rows);
		for (const world_runtime::item_row_change& row : rows)
		{
			result.created_items.push_back({.player_item_id = row.guid, .item_id = def->id, .quantity = row.quantity,
			                                .color_id = def->color_id,
			                                .direction = chat_command_item_direction::created});
		}
		if (granted <= 0)
		{
			result.args = {std::string(fail_full_key), target_name};
			return result;
		}
		result.code = net::chat_command_notice::ok;
		if (granted < amount)
		{
			result.args = {std::string(partial_key), std::to_string(granted), std::to_string(amount), def->item_name,
			               target_name};
			return result;
		}
		result.args = {std::string(ok_key), std::to_string(granted), def->item_name, target_name};
		return result;
	}

} // namespace hb::server::chat_commands
