#include "packet_journal.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_journal.h"

#include "shared/net/protocol.h"

#include <array>
#include <cstdint>
#include <format>
#include <utility>

namespace hb::client::packet_journal
{
	using hb::shared::net::message_id;

	// A table rather than a switch so it stays in step with protocol.h's enum.
	constexpr auto message_names = std::to_array<std::pair<message_id, std::string_view>>({
		{message_id::account_create_request, "account_create_request"},
		{message_id::account_create_response, "account_create_response"},
		{message_id::login_request, "login_request"},
		{message_id::login_response, "login_response"},
		{message_id::character_create_request, "character_create_request"},
		{message_id::character_create_response, "character_create_response"},
		{message_id::change_password_request, "change_password_request"},
		{message_id::change_password_response, "change_password_response"},
		{message_id::delete_character_request, "delete_character_request"},
		{message_id::delete_character_response, "delete_character_response"},
		{message_id::enter_game_request, "enter_game_request"},
		{message_id::enter_game_response, "enter_game_response"},
		{message_id::world_enter_request, "world_enter_request"},
		{message_id::world_enter_response, "world_enter_response"},
		{message_id::move_request, "move_request"},
		{message_id::move_confirm, "move_confirm"},
		{message_id::move_reject, "move_reject"},
		{message_id::entity_appeared, "entity_appeared"},
		{message_id::entity_vanished, "entity_vanished"},
		{message_id::creature_spawn_region, "creature_spawn_region"},
		{message_id::object_appeared, "object_appeared"},
		{message_id::object_vanished, "object_vanished"},
		{message_id::world_warp, "world_warp"},
		{message_id::gm_teleport_request, "gm_teleport_request"},
		{message_id::gm_teleport_visual, "gm_teleport_visual"},
		{message_id::teleport_tile_appeared, "teleport_tile_appeared"},
		{message_id::teleport_tile_vanished, "teleport_tile_vanished"},
		{message_id::attack_request, "attack_request"},
		{message_id::attack_event, "attack_event"},
		{message_id::swing_resolutions, "swing_resolutions"},
		{message_id::entity_hp, "entity_hp"},
		{message_id::entity_experience, "entity_experience"},
		{message_id::vitals_update, "vitals_update"},
		{message_id::ground_item_appeared, "ground_item_appeared"},
		{message_id::ground_item_vanished, "ground_item_vanished"},
		{message_id::ground_field_appeared, "ground_field_appeared"},
		{message_id::ground_field_vanished, "ground_field_vanished"},
		{message_id::resurrect_offer, "resurrect_offer"},
		{message_id::resurrect_answer, "resurrect_answer"},
		{message_id::spell_scan_result, "spell_scan_result"},
		{message_id::pickup_request, "pickup_request"},
		{message_id::inventory_update, "inventory_update"},
		{message_id::item_durability_update, "item_durability_update"},
		{message_id::inventory_move_request, "inventory_move_request"},
		{message_id::equip_request, "equip_request"},
		{message_id::unequip_request, "unequip_request"},
		{message_id::entity_equipment_updated, "entity_equipment_updated"},
		{message_id::entity_status_changed, "entity_status_changed"},
		{message_id::stance_change_request, "stance_change_request"},
		{message_id::facing_change_request, "facing_change_request"},
		{message_id::drop_item_request, "drop_item_request"},
		{message_id::action_notice, "action_notice"},
		{message_id::use_item_request, "use_item_request"},
		{message_id::use_item_on_item_request, "use_item_on_item_request"},
		{message_id::server_time_request, "server_time_request"},
		{message_id::server_time_response, "server_time_response"},
		{message_id::revive_request, "revive_request"},
		{message_id::allocate_stats_request, "allocate_stats_request"},
		{message_id::stats_updated, "stats_updated"},
		{message_id::cache_ledger_request, "cache_ledger_request"},
		{message_id::cache_ledger, "cache_ledger"},
		{message_id::cache_sync_request, "cache_sync_request"},
		{message_id::cache_sync_response, "cache_sync_response"},
		{message_id::cache_update, "cache_update"},
		{message_id::cache_update_batch, "cache_update_batch"},
		{message_id::world_clock, "world_clock"},
		{message_id::map_weather, "map_weather"},
		{message_id::npc_interact_request, "npc_interact_request"},
		{message_id::npc_interact_open, "npc_interact_open"},
		{message_id::npc_offering_request, "npc_offering_request"},
		{message_id::npc_talk_state, "npc_talk_state"},
		{message_id::npc_choice_request, "npc_choice_request"},
		{message_id::npc_leave_request, "npc_leave_request"},
		{message_id::npc_interact_end, "npc_interact_end"},
		{message_id::path_choice_request, "path_choice_request"},
		{message_id::path_choice_result, "path_choice_result"},
		{message_id::shop_open_request, "shop_open_request"},
		{message_id::shop_open, "shop_open"},
		{message_id::spell_shop_open_request, "spell_shop_open_request"},
		{message_id::spell_shop_open, "spell_shop_open"},
		{message_id::spell_learn_request, "spell_learn_request"},
		{message_id::shop_buy_request, "shop_buy_request"},
		{message_id::shop_sell_request, "shop_sell_request"},
		{message_id::shop_buyback_request, "shop_buyback_request"},
		{message_id::shop_repair_request, "shop_repair_request"},
		{message_id::shop_state, "shop_state"},
		{message_id::warehouse_open_request, "warehouse_open_request"},
		{message_id::warehouse_open, "warehouse_open"},
		{message_id::warehouse_store_request, "warehouse_store_request"},
		{message_id::warehouse_take_request, "warehouse_take_request"},
		{message_id::warehouse_expand_request, "warehouse_expand_request"},
		{message_id::warehouse_tab_update, "warehouse_tab_update"},
		{message_id::warehouse_closed, "warehouse_closed"},
		{message_id::session_ended, "session_ended"},
		{message_id::chat_send_request, "chat_send_request"},
		{message_id::chat_message, "chat_message"},
		{message_id::chat_rejected, "chat_rejected"},
		{message_id::chat_command_request, "chat_command_request"},
		{message_id::chat_command_result, "chat_command_result"},
		{message_id::chat_value_query, "chat_value_query"},
		{message_id::chat_value_options, "chat_value_options"},
		{message_id::debug_kill_request, "debug_kill_request"},
		{message_id::debug_status_request, "debug_status_request"},
		{message_id::debug_teleport_query, "debug_teleport_query"},
		{message_id::debug_teleport_table, "debug_teleport_table"},
		{message_id::preload_request, "preload_request"},
		{message_id::preload_response, "preload_response"},
		{message_id::preload_cancel, "preload_cancel"},
		{message_id::spell_arm_request, "spell_arm_request"},
		{message_id::spell_release_request, "spell_release_request"},
		{message_id::spell_cancel_request, "spell_cancel_request"},
		{message_id::spell_cast_begin, "spell_cast_begin"},
		{message_id::spell_cast_cancelled, "spell_cast_cancelled"},
		{message_id::spell_cast_resolved, "spell_cast_resolved"},
		{message_id::spell_hit, "spell_hit"},
		{message_id::spell_learned, "spell_learned"},
		{message_id::spell_grants, "spell_grants"},
		{message_id::spell_forgotten, "spell_forgotten"},
		{message_id::profession_skills, "profession_skills"},
		{message_id::profession_learn_request, "profession_learn_request"},
		{message_id::profession_learn_result, "profession_learn_result"},
		{message_id::profession_unlearn_request, "profession_unlearn_request"},
		{message_id::profession_unlearn_result, "profession_unlearn_result"},
		{message_id::entity_status_effects, "entity_status_effects"},
		{message_id::world_rules, "world_rules"},
		{message_id::combat_stats, "combat_stats"},
		{message_id::holiday_changed, "holiday_changed"},
		{message_id::object_interact_request, "object_interact_request"},
		{message_id::object_dialog_open, "object_dialog_open"},
		{message_id::object_dialog_close_request, "object_dialog_close_request"},
		{message_id::object_dialog_end, "object_dialog_end"},
		{message_id::jail_status, "jail_status"},
		{message_id::entity_subtitle_changed, "entity_subtitle_changed"},
		{message_id::script_text, "script_text"},
		{message_id::ranged_impact, "ranged_impact"},
		{message_id::entity_motion_bundle, "entity_motion_bundle"},
	});
	constexpr std::string_view unnamed_message = "unknown"; // a payload too short to carry an id

	std::string message_name(const hb::shared::net::message& carried)
	{
		const auto id = hb::shared::net::peek_message_id(carried);
		if (!id.has_value())
		{
			return std::string(unnamed_message);
		}
		for (const auto& [known, name] : message_names)
		{
			if (known == *id)
			{
				return std::string(name);
			}
		}
		return std::format("0x{:04x}", static_cast<std::uint16_t>(*id));
	}

	void record(std::string_view journal_type, const hb::shared::net::message& carried, std::string_view socket,
	            const std::optional<arrival>& timing)
	{
		journal_record(journal_channel::net_packet, journal_type, [&](journal_fields& fields)
		{
			fields.add("message", message_name(carried)).add("bytes", carried.payload.size());
			if (!socket.empty())
			{
				fields.add("socket", socket);
			}
			if (timing.has_value())
			{
				fields.add("read_us", agent_journal::get().micros_at(timing->read_at))
					.add("read_to_drain_us", journal_micros(timing->drained_at - timing->read_at));
			}
		});
	}

} // namespace hb::client::packet_journal

#endif // DEF_CLAUDE_TESTING
