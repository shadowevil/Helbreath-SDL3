#include "server/chat_commands/cmd_create_item.h"

#include "server/chat_commands/command_target.h"
#include "server/item_affix.h"
#include "server/item_service.h"
#include "server/world_runtime.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace hb::server::chat_commands
{

	std::vector<std::string> cmd_create_item::check_affix_request(const item_service& items, const item_definition& def,
	                                                              std::span<const hb::shared::game::parsed_argument> args,
	                                                              affix_grant& plan)
	{
		namespace game = hb::shared::game;
		const bool store_given = game::has_argument(args, store_at);
		const bool affix_given = game::has_argument(args, affix_at);
		if (store_given && affix_given)
		{
			return {std::string(fail_store_and_affix_key)};
		}
		if (!store_given && !affix_given)
		{
			return {}; // D4: no roll, exactly the plain grant
		}
		const game::affix_item_class item_class = item_service::affix_class_of(def);
		if (item_class == game::affix_item_class::none)
		{
			return {std::string(fail_item_class_key), content_ref(loc_argument_kind::item, def.item_name)};
		}
		if (store_given)
		{
			const game::parsed_argument& store_arg = args[store_at];
			if (!store_arg.has_value && def.affix_store_id == 0)
			{
				return {std::string(fail_no_store_key), content_ref(loc_argument_kind::item, def.item_name)};
			}
			const std::int64_t store_id = store_arg.has_value ? store_arg.number : def.affix_store_id;
			plan.store = store_id <= std::numeric_limits<int>::max() ? items.affix_store_of(static_cast<int>(store_id))
			                                                         : nullptr;
			if (plan.store == nullptr)
			{
				return {std::string(fail_store_key), std::to_string(store_id)};
			}
			const auto admits = [&items, &def](const affix_store_entry& entry)
			{
				const affix_definition* affix = items.affix_of(entry.affix_id);
				return affix != nullptr && entry.chance > 0 && item_service::affix_admits_item(*affix, def);
			};
			const bool admitted = std::ranges::any_of(plan.store->entries, admits);
			if (!admitted)
			{
				return {std::string(fail_store_item_key), plan.store->internal_name,
						content_ref(loc_argument_kind::item, def.item_name)};
			}
			return {};
		}
		// F.5, #5: an affix_ref - an affix id, a version's name (sharp_v3) or an attribute's (sharp: its lowest
		// version), parsed as item_ref; its values are the affix's own
		const std::string& affix_ref = args[affix_at].text;
		plan.affix = items.affix_by_ref(affix_ref);
		if (plan.affix == nullptr)
		{
			return {std::string(fail_affix_key), plain_arg(affix_ref)};
		}
		if (!item_service::affix_admits_item(*plan.affix, def)) // G.7: Absorption on a cape is refused here too
		{
			return {std::string(fail_affix_item_key), content_ref(loc_argument_kind::affix, plan.affix->internal_name),
					content_ref(loc_argument_kind::item, def.item_name)};
		}
		return {};
	}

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
			result.args = {std::string(amount_name_key), plain_arg(args[amount_at].text)};
			return result;
		}
		const std::string& item_text = args[item_at].text;
		bool ambiguous = false;
		const item_definition* def = context.world.item_by_ref(item_text, ambiguous);
		if (def == nullptr)
		{
			result.args = {std::string(ambiguous ? fail_ambiguous_key : fail_item_key), plain_arg(item_text)};
			return result;
		}
		affix_grant plan;
		std::vector<std::string> refused = check_affix_request(context.world.items(), *def, args, plan);
		if (!refused.empty())
		{
			result.args = std::move(refused);
			return result;
		}
		const std::optional<command_target> resolved = resolve_command_target(context, args, player_at);
		if (!resolved.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(args[player_at].text)};
			return result;
		}
		const std::int64_t target = resolved->character_id;
		const std::string& target_name = resolved->name;
		result.target_character_id = target;
		const bool force = hb::shared::game::has_argument(args, force_at) && args[force_at].number != 0;
		const bool affixing = plan.store != nullptr || plan.affix != nullptr;
		std::vector<world_runtime::item_row_change> rows;
		int granted = 0;
		if (affixing)
		{
			granted = context.world.give_affixed_item(target, def->id, static_cast<int>(amount), force, plan, rows,
			                                          {context.character_id, context.log_id});
		}
		else
		{
			granted = context.world.give_item(target, def->id, static_cast<int>(amount), force, rows,
			                                  {context.character_id, context.log_id});
		}
		int affixed = 0;
		std::uint16_t last_affix_id = 0;
		for (const world_runtime::item_row_change& row : rows)
		{
			result.created_items.push_back({.player_item_id = row.row_id, .item_id = def->id, .quantity = row.quantity,
			                                .color_id = def->color_id,
			                                .direction = chat_command_item_direction::created,
			                                .affix_id = row.affix_id,
			                                .uiid = row.uiid});
			if (row.affix_id != 0)
			{
				++affixed;
				last_affix_id = row.affix_id;
			}
		}
		// HB-0843: a short grant names the owned uniqueness group that capped it; only a grant no group caps ran out of
		// bag room. A store roll asks about the plain type (its next roll is unknown).
		std::optional<world_runtime::unique_limit> capped;
		if (granted < amount)
		{
			capped = context.world.owned_unique_limit(
				target, def->id, plan.affix != nullptr ? plan.affix->id : hb::shared::game::no_affix);
		}
		if (granted <= 0)
		{
			if (capped)
			{
				result.args = {std::string(fail_unique_key), plain_arg(target_name),
						content_ref(loc_argument_kind::item, def->item_name),
						content_ref(loc_argument_kind::unique_group, capped->group_name),
						std::to_string(capped->max_count)};
				return result;
			}
			result.args = {std::string(fail_full_key), plain_arg(target_name)};
			return result;
		}
		result.code = net::chat_command_notice::ok;
		if (granted < amount)
		{
			if (capped)
			{
				result.args = {std::string(partial_unique_key), std::to_string(granted), std::to_string(amount),
						content_ref(loc_argument_kind::item, def->item_name),
						content_ref(loc_argument_kind::unique_group, capped->group_name)};
				return result;
			}
			result.args = {std::string(partial_key), std::to_string(granted), std::to_string(amount),
					content_ref(loc_argument_kind::item, def->item_name), plain_arg(target_name)};
			return result;
		}
		const std::string count = std::to_string(granted);
		if (!affixing)
		{
			result.args = {std::string(ok_key), count, content_ref(loc_argument_kind::item, def->item_name),
					plain_arg(target_name)};
			return result;
		}
		const affix_definition* named = plan.affix;
		if (named == nullptr && granted == 1 && affixed == 1)
		{
			named = context.world.items().affix_of(last_affix_id); // one rolled copy names its affix
		}
		if (named != nullptr)
		{
			result.args = {std::string(ok_affix_key), count, content_ref(loc_argument_kind::item, def->item_name),
					content_ref(loc_argument_kind::affix, named->internal_name), plain_arg(target_name)};
			return result;
		}
		if (affixed == 0)
		{
			result.args = {std::string(ok_no_affix_key), count, content_ref(loc_argument_kind::item, def->item_name),
					plain_arg(target_name)};
			return result;
		}
		result.args = {std::string(ok_store_key), count, content_ref(loc_argument_kind::item, def->item_name),
				std::to_string(affixed), plain_arg(target_name)};
		return result;
	}

} // namespace hb::server::chat_commands
