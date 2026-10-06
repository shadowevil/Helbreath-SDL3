#include "in_game_screen.h"

#include "content_cache.h"
#include "dialogs.h"
#include "lang.h"

#include "shared/game/item.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

// The in-game screen's items: item rows, bag lookups, drops and their quantity / confirm prompts, item requests.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	std::vector<panel_item> in_game_screen::worn_to_panel_items(const std::vector<hb::shared::net::worn_item>& worn)
	{
		std::vector<panel_item> items;
		items.reserve(worn.size());
		for (const hb::shared::net::worn_item& piece : worn)
		{
			panel_item entry;
			entry.display_id = piece.display_id;
			entry.equip_position = piece.equip_position;
			entry.location = static_cast<int>(game::item_location::equipped);
			items.push_back(entry);
		}
		return items;
	}

	void in_game_screen::apply_item_definition(panel_item& entry, const hb::shared::net::item_cache_row& def)
	{
		entry.display_id = static_cast<int>(def.display_id);
		entry.item_type = static_cast<int>(def.item_type);
		entry.item_sub_type = static_cast<int>(def.item_sub_type);
		entry.material_type = static_cast<int>(def.material_type);
		entry.equip_position = static_cast<int>(def.equip_position);
		entry.effect_id = static_cast<int>(def.effect_id);
		entry.effect_type = static_cast<int>(def.effect_type);
		entry.effect_value1 = def.effect_value1;
		entry.effect_value2 = def.effect_value2;
		entry.damage_min = static_cast<int>(def.damage_min);
		entry.damage_max = static_cast<int>(def.damage_max);
		entry.defense = static_cast<int>(def.defense);
		entry.sex_restriction = static_cast<int>(def.sex_restriction);
		entry.sell_price = def.sell_price;
		entry.effect_name = def.effect_name;
		entry.name = def.item_name; // the raw internal name doubles as the loc key (localized at render)
	}

	const panel_item* in_game_screen::find_owned_item_by_guid(std::uint64_t guid) const
	{
		for (const panel_item& owned : m_owned_items)
		{
			if (owned.guid == guid)
			{
				return &owned;
			}
		}
		for (const panel_item& worn : m_equipped_items)
		{
			if (worn.guid == guid)
			{
				return &worn;
			}
		}
		return nullptr;
	}

	bool in_game_screen::drop_item_on_player_tile(const drag_payload& payload)
	{
		if (m_player_dead)
		{
			return false; // no dropping while dead (the source snaps the icon back)
		}
		// Drop on the player's tile only when released over the world, not over a window.
		if (m_dialogs.point_over_any_open_window(m_context))
		{
			return false;
		}
		if (!m_networked)
		{
			return false; // no server to drop onto (the source snaps the icon back)
		}
		// With the drop warning on, the confirm comes first and chains into the amount picker for a stack.
		if (m_context.game.warn_before_dropping)
		{
			m_pending_drop_guid = payload.guid;
			m_dialogs.open(dialog_id::drop_confirm);
			if (auto* confirm = m_dialogs.find_as<drop_confirm_dialog>(dialog_id::drop_confirm))
			{
				confirm->set_message(drop_confirm_message(payload.guid));
			}
			return true; // handled: the source clears its drag; the modal decides the item's fate
		}
		if (item_bag_quantity(payload.guid) > 1)
		{
			m_pending_drop_guid = payload.guid;
			open_drop_quantity(payload.guid);
			return true;
		}
		perform_drop(payload.guid, 1);
		return true; // handled: the drag does not snap back
	}

	void in_game_screen::open_drop_quantity(std::uint64_t guid)
	{
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_drop_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("world.quantity_drop_prompt")), item_bag_quantity(guid),
			                  std::string(lang::get("world.drop_confirm_yes")));
		}
	}

	int in_game_screen::item_bag_quantity(std::uint64_t guid) const
	{
		// one owned-then-equipped scan (equipped items never stack, but the lookup still covers them)
		const panel_item* item = find_owned_item_by_guid(guid);
		return item != nullptr ? item->quantity : 0;
	}

	void in_game_screen::perform_drop(std::uint64_t guid, int quantity)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::drop_item_request request;
		request.guid = guid;
		request.quantity = static_cast<std::uint32_t>(std::max(0, quantity));
		m_connection.queue(request.serialize());
		// the thud of it landing, at the player's feet (it drops on our own tile). Positional, so another
		// player dropping something nearby is audible - unlike equip, which stays private.
		play_sound_at(m_player, sound_bindings::event("item_drop"));
		// Reflect the drop optimistically; the server's inventory_update corrects a rejection.
		const auto apply = [&](std::vector<panel_item>& items)
		{
			for (auto it = items.begin(); it != items.end(); ++it)
			{
				if (it->guid != guid)
				{
					continue;
				}
				if (quantity <= 0 || quantity >= it->quantity)
				{
					items.erase(it);
				}
				else
				{
					it->quantity -= quantity;
				}
				return;
			}
		};
		apply(m_owned_items);
		apply(m_equipped_items);
	}

	void in_game_screen::on_drop_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_drop_guid != 0 && quantity > 0)
		{
			perform_drop(m_pending_drop_guid, quantity);
		}
		m_pending_drop_guid = 0;
	}

	void in_game_screen::on_drop_confirm(bool confirmed, bool dont_ask_again)
	{
		if (dont_ask_again)
		{
			m_context.game.warn_before_dropping = false; // future drops skip the confirm
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
		}
		if (!confirmed || m_pending_drop_guid == 0)
		{
			m_pending_drop_guid = 0;
			return;
		}
		// a confirmed STACK now goes to the amount picker (which keeps m_pending_drop_guid for on_drop_quantity);
		// a single confirmed item drops at once.
		if (item_bag_quantity(m_pending_drop_guid) > 1)
		{
			open_drop_quantity(m_pending_drop_guid);
			return; // leave m_pending_drop_guid set - the amount picker resolves it
		}
		perform_drop(m_pending_drop_guid, 1);
		m_pending_drop_guid = 0;
	}

	std::string in_game_screen::drop_confirm_message(std::uint64_t guid) const
	{
		namespace loc = hb::shared::game::localization;
		// name the item in the prompt when we can, localized through the content cache (key 'item.<name>.name') so
		// it matches the tooltip; the raw internal name is the key + the fallback. Else a generic prompt.
		const panel_item* item = find_owned_item_by_guid(guid);
		if (item != nullptr && !item->name.empty())
		{
			std::string display =
				m_context.content.localization().resolve(loc::ns_item, item->name, loc::field_name, item->name);
			return std::vformat(lang::get("world.drop_confirm"), std::make_format_args(display));
		}
		return std::string(lang::get("world.drop_confirm_generic"));
	}

	void in_game_screen::send_inventory_move(std::uint64_t guid, int pos_x, int pos_y, int pos_z)
	{
		if (m_player_dead)
		{
			return; // no item actions while dead (the icon snaps back; the server also rejects it)
		}
		if (!m_networked)
		{
			return; // local test: the drag is kept in memory only, nothing to persist to
		}
		hb::shared::net::inventory_move_request request;
		request.guid = guid;
		request.pos_x = static_cast<std::int16_t>(pos_x);
		request.pos_y = static_cast<std::int16_t>(pos_y);
		request.pos_z = static_cast<std::uint8_t>(pos_z);
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_equip(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no equipping while dead
		}
		// Gender gate: block a wrong-sex equip before it leaves the bag; the server enforces it too.
		for (const panel_item& item : m_owned_items)
		{
			if (item.guid == guid && !game::sex_can_wear(item.sex_restriction, m_player.look().sex))
			{
				hb::log::info("equip blocked: item '{}' is sex-restricted ({}) - wearer sex {}", item.name,
				              item.sex_restriction, static_cast<int>(m_player.look().sex));
				// A local notice: this refusal is decided here and never travels.
				show_local_notice("world.local_notice.wrong_sex");
				return;
			}
		}
		// broken gate: a 0-durability item is unusable until repaired (.claude/design/plans/completed/shop-dialog.md) - block it
		// up front like the sex restriction; the server enforces the same rule as the backstop.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			hb::log::info("equip blocked: item '{}' is broken (0/{} durability)", item->name, item->max_durability);
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		hb::shared::net::equip_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		// Interface feedback for OUR OWN equip only - never for a remote player's. entity_equipment_updated
		// deliberately stays silent: you do not hear what other people put on.
		m_context.audio.play(sound_bindings::event("item_equip"));
	}

	void in_game_screen::send_unequip(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no unequipping while dead
		}
		hb::shared::net::unequip_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		m_context.audio.play(sound_bindings::event("item_place")); // ours only, as above
	}

	void in_game_screen::send_use_item(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no using items while dead
		}
		// broken gate: a 0-durability item cannot be used until repaired (consumables are indestructible
		// today, so this future-proofs a wearable-with-use); the server enforces the same rule.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		hb::shared::net::use_item_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		// Consuming plays the character's gulp, for every consumable.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->item_type == static_cast<int>(game::item_type::consumable))
		{
			play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::consume,
			                                                  m_player.look().sex));
		}
	}
} // namespace hb::client
