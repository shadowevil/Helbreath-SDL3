#include "server/chat_commands/cmd_remove_item.h"

#include "server/world_runtime.h"

#include <optional>
#include <string>
#include <vector>

namespace hb::server::chat_commands
{

	chat_command_result cmd_remove_item::execute(chat_command_context& context,
	                                             std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: player_name, held_item_ref, then an optional unsigned
		const std::int64_t amount =
			hb::shared::game::has_argument(args, amount_at) ? args[amount_at].number : default_amount;
		if (amount < min_amount || amount > max_amount)
		{
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(amount_name_key), plain_arg(args[amount_at].text)};
			return result;
		}
		const std::string& player_text = args[player_at].text;
		const std::optional<std::int64_t> target = context.world.character_by_name(player_text);
		if (!target.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(player_text)};
			return result;
		}
		result.target_character_id = *target;
		bool ambiguous = false;
		const item_definition* def = context.world.held_item_by_ref(*target, args[item_at].text, ambiguous);
		if (ambiguous)
		{
			result.args = {std::string(fail_ambiguous_key), plain_arg(args[item_at].text)};
			return result;
		}
		std::vector<world_runtime::item_row_change> rows;
		const int removed =
			def != nullptr ? context.world.take_item(*target, def->id, static_cast<int>(amount), rows) : 0;
		if (removed <= 0)
		{
			// an unknown item is one the player does not hold; the text reads "{0} holds no {1}"
			result.args = {std::string(fail_none_key), plain_arg(player_text), plain_arg(args[item_at].text)};
			return result;
		}
		for (const world_runtime::item_row_change& row : rows)
		{
			result.created_items.push_back({.player_item_id = row.row_id, .item_id = def->id, .quantity = row.quantity,
			                                .color_id = def->color_id,
			                                .direction = chat_command_item_direction::removed,
			                                .uiid = row.uiid});
		}
		result.code = net::chat_command_notice::ok;
		if (removed < amount)
		{
			// the text reads "Removed {0} {1} from {2}; that was all they held."
			result.args = {std::string(partial_key), std::to_string(removed),
					content_ref(loc_argument_kind::item, def->item_name), plain_arg(player_text)};
			return result;
		}
		result.args = {std::string(ok_key), std::to_string(removed),
				content_ref(loc_argument_kind::item, def->item_name), plain_arg(player_text)};
		return result;
	}

} // namespace hb::server::chat_commands
