#include "in_game_screen.h"

#include "attribute_labels.h" // the attribute indices own_full_stats reads
#include "content_box.h" // draw_hint_tooltip: a link's short status line
#include "content_cache.h"
#include "dialogs.h"
#include "item_art.h"  // color_of_copy: the drop prompt's name ink
#include "item_text.h" // instance_name: the drop prompt names the copy as the tooltip does
#include "lang.h"
#include "rich_text.h" // template_text

#include "shared/game/item.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The in-game screen's items: item rows, bag lookups, drops and their quantity / confirm prompts, item requests.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	std::vector<panel_item> in_game_screen::worn_to_panel_items(const std::vector<hb::shared::net::worn_item>& worn,
	                                                                const std::vector<std::uint8_t>& worn_glow)
	{
		std::vector<panel_item> items;
		items.reserve(worn.size());
		for (std::size_t index = 0; index < worn.size(); ++index)
		{
			const hb::shared::net::worn_item& piece = worn[index];
			panel_item entry;
			entry.glow = index < worn_glow.size() ? worn_glow[index] : std::uint8_t{0}; // one per piece, worn order
			entry.display_id = piece.display_id;
			entry.equip_position = piece.equip_position;
			entry.worn_slot = piece.equip_position;
			entry.color_id = piece.color_id;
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
		entry.effect_ids = def.effect_ids;
		entry.damage_min = static_cast<int>(def.damage_min);
		entry.damage_max = static_cast<int>(def.damage_max);
		entry.damage_dice = static_cast<int>(def.damage_dice);
		entry.defense = static_cast<int>(def.defense);
		entry.block_chance = static_cast<int>(def.block_chance);
		entry.sex_restriction = static_cast<int>(def.sex_restriction);
		entry.faction_restriction = static_cast<int>(def.faction_restriction);
		entry.sell_price = def.sell_price;
		entry.sellable = def.is_sellable != 0;
		entry.mastery_id = static_cast<int>(def.mastery_id);
		entry.profession_id = static_cast<int>(def.profession_id);
		entry.unique_group_id = static_cast<int>(def.unique_group_id);
		entry.bind_type = static_cast<int>(def.bind_type);
		entry.is_dyable = def.is_dyable != 0;
		// HB-0775: the server's own rule, so the pre-check and the tooltip judge what the server does
		entry.requirements = hb::shared::game::requirements_of(def);
		entry.name = def.item_name; // the raw internal name doubles as the loc key (localized at render)
	}

	game::requirement_stats in_game_screen::own_full_stats() const
	{
		const game::requirement_stats base{.level = m_vitals.level,
		                                   .strength = m_stats.attributes[attribute_strength],
		                                   .vitality = m_stats.attributes[attribute_vitality],
		                                   .dexterity = m_stats.attributes[attribute_dexterity],
		                                   .intelligence = m_stats.attributes[attribute_intelligence],
		                                   .magic = m_stats.attributes[attribute_magic],
		                                   .spirit = m_stats.attributes[attribute_spirit],
		                                   .agility = m_stats.attributes[attribute_agility]};
		// HB-0776: worn stat-bonus effects (kinds 52-58) fold through add_stat_bonus as the server's combat profile
		// does; a broken piece gives nothing (worn_effect_total). No status grants a stat yet (HB-0775).
		constexpr std::array stat_bonus_kinds{game::item_effect::strength_bonus,     game::item_effect::vitality_bonus,
		                                      game::item_effect::dexterity_bonus,    game::item_effect::intelligence_bonus,
		                                      game::item_effect::magic_bonus,        game::item_effect::spirit_bonus,
		                                      game::item_effect::agility_bonus};
		game::requirement_stats gear_bonus{};
		for (const game::item_effect kind : stat_bonus_kinds)
		{
			static_cast<void>(
				game::add_stat_bonus(gear_bonus, kind, worn_effect_total(m_context.content, m_equipped_items, kind)));
		}
		constexpr game::requirement_stats no_status_bonus{};
		return game::full_stats(base, gear_bonus, no_status_bonus);
	}

	std::string in_game_screen::cached_item_name(std::uint32_t item_id) const
	{
		// the cache row carries the internal name that keys the item's localized name
		const hb::shared::net::item_cache_row* row =
			item_id <= std::numeric_limits<std::uint16_t>::max()
				? m_context.content.item_of(static_cast<std::uint16_t>(item_id))
				: nullptr;
		return item_text::display_name(m_context.content, row != nullptr ? row->item_name : std::string_view{});
	}

	void in_game_screen::apply_cache_updates(std::span<const hb::shared::net::cache_update> updates)
	{
		using resource = hb::shared::net::cache_resource;
		bool items_changed = false;
		bool colors_changed = false;
		for (const hb::shared::net::cache_update& update : updates)
		{
			if (!m_context.content.apply(update))
			{
				continue;
			}
			items_changed = items_changed || update.resource == static_cast<std::uint16_t>(resource::items);
			colors_changed = colors_changed || update.resource == static_cast<std::uint16_t>(resource::appearance_colors);
		}
		if (items_changed)
		{
			// bag and worn entries copy their definition at snapshot time; re-read it from the fresh rows
			for (std::vector<panel_item>* list : {&m_owned_items, &m_equipped_items})
			{
				for (panel_item& entry : *list)
				{
					if (const auto* def = m_context.content.item_of(static_cast<std::uint16_t>(entry.item_id)))
					{
						apply_item_definition(entry, *def);
					}
				}
			}
			m_spell_book_dirty = true;
		}
		if (items_changed || colors_changed)
		{
			// tinted variants are keyed by the old tint; drop them so the new colours bake on next draw. Item text,
			// tooltips, the inventory, Character window and portrait read the cache live each frame.
			m_context.item_atlases.drop_recolored();
		}
	}

	const panel_item* in_game_screen::find_owned_item_by_row_id(std::uint64_t row_id) const
	{
		for (const panel_item& owned : m_owned_items)
		{
			if (owned.row_id == row_id)
			{
				return &owned;
			}
		}
		for (const panel_item& worn : m_equipped_items)
		{
			if (worn.row_id == row_id)
			{
				return &worn;
			}
		}
		return nullptr;
	}

	bool in_game_screen::drop_item_on_player_tile(const drag_payload& payload)
	{
		if (m_player_dead || payload.source_kind == drag_source_kind::warehouse_row)
		{
			return false; // no dropping while dead; a stored row is not in the bag (the source leaves it put)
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
		// HB-0511: a bound item is refused here, before any prompt, sound or request; GM mode included
		const panel_item* item = find_owned_item_by_row_id(payload.row_id);
		if (item != nullptr && item_text::is_bound(item->bind_type, item->is_soulbound))
		{
			show_notice(hb::shared::net::notice_code::item_bound);
			return false;
		}
		// With the drop warning on, the confirm comes first and chains into the amount picker for a stack.
		if (m_context.game.warn_before_dropping)
		{
			m_pending_drop_row_id = payload.row_id;
			m_dialogs.open(dialog_id::drop_confirm);
			if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::drop_confirm))
			{
				rich_text::template_text message = drop_confirm_message(payload.row_id);
				confirm->set_message(std::move(message.text), std::move(message.arguments),
				                     std::move(message.argument_inks));
			}
			return true; // handled: the source clears its drag; the modal decides the item's fate
		}
		if (refuse_held_item(payload.row_id))
		{
			return false; // a fully held stack drops nothing
		}
		if (item_free_quantity(payload.row_id) > 1)
		{
			m_pending_drop_row_id = payload.row_id;
			open_drop_quantity(payload.row_id);
			return true;
		}
		perform_drop(payload.row_id, 1);
		return true; // handled: the drag does not snap back
	}

	void in_game_screen::open_drop_quantity(std::uint64_t row_id)
	{
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_drop_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("world.quantity_drop_prompt")), item_free_quantity(row_id),
			                  std::string(lang::get("world.drop_confirm_yes")));
		}
	}

	int in_game_screen::item_bag_quantity(std::uint64_t row_id) const
	{
		// one owned-then-equipped scan (equipped items never stack, but the lookup still covers them)
		const panel_item* item = find_owned_item_by_row_id(row_id);
		return item != nullptr ? item->quantity : 0;
	}

	void in_game_screen::perform_drop(std::uint64_t row_id, int quantity)
	{
		const int free_units = item_free_quantity(row_id);
		if (!m_networked || refuse_held_item(row_id) || free_units < 1)
		{
			return;
		}
		hb::shared::net::drop_item_request request;
		request.row_id = row_id;
		// never held units, and never 0: 0 means the whole stack on the wire
		request.quantity = static_cast<std::uint32_t>(std::clamp(quantity, 1, free_units));
		m_connection.queue(request.serialize());
		// HB-0511: the bag changes and the thud plays only once the server's snapshot proves the drop (a refusal
		// sends a notice and no snapshot, so it stays silent and the item never vanishes)
		m_pending_drop_sound_row_id = row_id;
		m_pending_drop_quantity_before = item_bag_quantity(row_id);
		m_pending_drop_seconds = pickup_report_window_seconds;
	}

	void in_game_screen::report_drop()
	{
		if (m_pending_drop_sound_row_id == 0)
		{
			return;
		}
		const int now_held = item_bag_quantity(m_pending_drop_sound_row_id);
		if (now_held >= m_pending_drop_quantity_before)
		{
			return; // a snapshot from something else: the drop is still pending
		}
		// the thud and dust come from the ground_item_appeared the server sends for it (play_drop_landing)
		m_pending_drop_sound_row_id = 0;
		m_pending_drop_seconds = 0.0;
	}

	void in_game_screen::play_drop_landing(std::uint32_t ground_instance_id, int tile_x, int tile_y)
	{
		const double centre_x = tile_x * tile_pixels + tile_pixels / 2.0;
		const double centre_y = tile_y * tile_pixels + tile_pixels / 2.0;
		m_context.audio.play(sound_bindings::event("item_drop"), centre_x, centre_y, ground_instance_id);
		for (int puff = 0; puff < drop_landing_dust_count; ++puff)
		{
			const int reach = puff == 0 ? drop_landing_dust_centre_jitter_pixels : drop_landing_dust_scatter_pixels;
			const auto jitter = [&]() { return static_cast<double>(m_drop_dust_rng.range(-reach, reach)); };
			m_effects.spawn_once(run_dust_effect, centre_x + jitter(), centre_y + jitter(), m_context.target,
			                     m_context.archives);
		}
	}

	void in_game_screen::on_drop_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_drop_row_id != 0 && quantity > 0)
		{
			perform_drop(m_pending_drop_row_id, quantity);
		}
		m_pending_drop_row_id = 0;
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
		if (!confirmed || m_pending_drop_row_id == 0)
		{
			m_pending_drop_row_id = 0;
			return;
		}
		// a confirmed STACK now goes to the amount picker (which keeps m_pending_drop_row_id for on_drop_quantity);
		// a single confirmed item drops at once.
		if (item_free_quantity(m_pending_drop_row_id) > 1)
		{
			open_drop_quantity(m_pending_drop_row_id);
			return; // leave m_pending_drop_row_id set - the amount picker resolves it
		}
		perform_drop(m_pending_drop_row_id, 1);
		m_pending_drop_row_id = 0;
	}

	rich_text::template_text in_game_screen::drop_confirm_message(std::uint64_t row_id) const
	{
		// name the item in the prompt when we can, by the name the tooltip shows (item_text::display_name); the
		// raw internal name is the fallback. Else a generic prompt.
		const panel_item* item = find_owned_item_by_row_id(row_id);
		if (item != nullptr && !item->name.empty())
		{
			// the name is an argument: server content, inserted as data and never parsed; HB-0840: the copy's
			// composed name, in its pale tint when it has one
			rich_text::template_text message{std::string(lang::get("world.drop_confirm")),
			                                 {item_text::instance_name(m_context.content, item->name, item->affix_id)},
			                                 {}};
			message.argument_inks.resize(feed_name_argument + 1);
			message.argument_inks[feed_name_argument] = item_text::copy_tint_name_ink(
				m_context.content, item->item_id, item->color_id, item->affix_id);
			return message;
		}
		return rich_text::template_text{std::string(lang::get("world.drop_confirm_generic")), {}, {}};
	}

	void in_game_screen::send_inventory_move(std::uint64_t row_id, int pos_x, int pos_y, int pos_z)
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
		request.row_id = row_id;
		request.pos_x = static_cast<std::int16_t>(pos_x);
		request.pos_y = static_cast<std::int16_t>(pos_y);
		request.pos_z = static_cast<std::uint16_t>(std::clamp(pos_z, 0, hb::shared::net::inventory_pos_z_max));
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_equip(std::uint64_t row_id, std::uint8_t target_slot)
	{
		if (m_player_dead || !m_networked || refuse_held_item(row_id, true))
		{
			return; // no equipping while dead, nor one a window holds
		}
		// Gender gate: block a wrong-sex equip before it leaves the bag; the server enforces it too.
		for (const panel_item& item : m_owned_items)
		{
			if (item.row_id == row_id && !game::sex_can_wear(item.sex_restriction, m_player.look().sex))
			{
				hb::log::info("equip blocked: item '{}' is sex-restricted ({}) - wearer sex {}", item.name,
				              item.sex_restriction, static_cast<int>(m_player.look().sex));
				// A local notice: this refusal is decided here and never travels.
				show_local_notice("world.local_notice.wrong_sex", status_kind::warning);
				return;
			}
		}
		// Faction gate (HB-0463): the other side's item is refused up front; the server enforces it too.
		// GM mode wears any side's item (HB-0492), as the server allows.
		if (const panel_item* item = find_owned_item_by_row_id(row_id);
		    item != nullptr && !m_self_gm_mode && !game::faction_can_use(item->faction_restriction, static_cast<int>(m_player.get_faction())))
		{
			show_notice(hb::shared::net::notice_code::item_wrong_faction);
			return;
		}
		// broken gate: a 0-durability item is unusable until repaired (.claude/design/plans/completed/shop-dialog.md) - block it
		// up front like the sex restriction; the server enforces the same rule as the backstop.
		if (const panel_item* item = find_owned_item_by_row_id(row_id);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			hb::log::info("equip blocked: item '{}' is broken (0/{} durability)", item->name, item->max_durability);
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		// HB-0775 requirement gate: the shared rule on full stats, so the player hears the server's own refusal at
		// once; the server decides and answers with the same notice
		if (const panel_item* item = find_owned_item_by_row_id(row_id); item != nullptr)
		{
			if (const game::requirement_check check = game::check_requirements(own_full_stats(), item->requirements);
			    !check.met())
			{
				show_notice(hb::shared::game::equip_notice_of(check.unmet),
				            static_cast<std::uint32_t>(item->item_id), static_cast<std::uint16_t>(check.required));
				return;
			}
		}
		hb::shared::net::equip_request request;
		request.row_id = row_id;
		request.target_slot = target_slot;
		m_connection.queue(request.serialize());
		// Interface feedback for OUR OWN equip only - never for a remote player's. entity_equipment_updated
		// deliberately stays silent: you do not hear what other people put on.
		m_context.audio.play(sound_bindings::event("item_equip"));
	}

	void in_game_screen::send_unequip(std::uint64_t row_id)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no unequipping while dead
		}
		hb::shared::net::unequip_request request;
		request.row_id = row_id;
		m_connection.queue(request.serialize());
		m_context.audio.play(sound_bindings::event("item_place")); // ours only, as above
	}

	int in_game_screen::item_free_quantity(std::uint64_t row_id)
	{
		return m_dialogs.broker().reservations().free_units(row_id, item_bag_quantity(row_id));
	}

	bool in_game_screen::refuse_held_item(std::uint64_t row_id, bool any_unit)
	{
		// a count-taking action refuses only a stack with no free unit (a partly held one acts on its free units,
		// item_free_quantity); an action on the item itself (equip, dye) refuses at the first held unit
		const bag_reservations& holds = m_dialogs.broker().reservations();
		if (any_unit ? !holds.reserved(row_id) : !holds.disabled(row_id, item_bag_quantity(row_id)))
		{
			return false;
		}
		show_local_notice("feed.item_held", status_kind::warning);
		return true;
	}

	void in_game_screen::send_use_item(std::uint64_t row_id)
	{
		if (m_player_dead || !m_networked || refuse_held_item(row_id))
		{
			return; // no using items while dead, nor one a window holds
		}
		// broken gate: a 0-durability item cannot be used until repaired (consumables are indestructible
		// today, so this future-proofs a wearable-with-use); the server enforces the same rule.
		if (const panel_item* item = find_owned_item_by_row_id(row_id);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		// HB-0597: a dye is not used on its own; it arms a pick of the item it colours
		if (const panel_item* item = find_owned_item_by_row_id(row_id); item != nullptr && is_dye(*item))
		{
			begin_dye_target(*item);
			return;
		}
		// HB-0660: a placeable (the cooking kit) is not used on its own; it arms the ghost, and the click places it.
		// HB-0715: nor is a fishing rod; it arms a cast, and a click on water casts it
		if (const panel_item* item = find_owned_item_by_row_id(row_id); item != nullptr)
		{
			if (is_fishing_rod(item->item_sub_type))
			{
				begin_fishing(*item);
				return;
			}
			if (const hb::shared::net::item_effect_cache_row* place =
			        effect_of_kind(*item, game::item_effect::places_gameobject);
			    place != nullptr)
			{
				begin_placing_object(*item, *place);
				return;
			}
		}
		hb::shared::net::use_item_request request;
		request.row_id = row_id;
		m_connection.queue(request.serialize());
		m_last_use_row_id = row_id; // an on_cooldown reply names this item (HB-0480)
		m_last_use_seconds = item_use_report_window_seconds;
		// Consuming plays the character's gulp, for every consumable but a recipe note, which is read (HB-0834). It
		// waits for the server: a spent use re-sends the bag with less of that item, a refused one (a ward already
		// held, a cooldown) leaves it whole and the entry expires.
		const panel_item* item = find_owned_item_by_row_id(row_id);
		if (item != nullptr && item->item_type == static_cast<int>(game::item_type::consumable)
		    && effect_of_kind(*item, game::item_effect::learn_recipe) == nullptr)
		{
			m_pending_use_gulps.push_back(pending_use_gulp{row_id, use_gulp_wait_seconds});
		}
	}

	void in_game_screen::play_confirmed_use_gulps(const std::vector<panel_item>& bag_before)
	{
		// Units each item lost since the last snapshot (computed on first sight of its row_id). One gulp per unit lost,
		// at most one per pending use, oldest first; a refused use leaves its entry to expire and takes no unit.
		std::unordered_map<std::uint64_t, int> units_left;
		std::erase_if(m_pending_use_gulps, [&](const pending_use_gulp& use)
		{
			auto found = units_left.find(use.row_id);
			if (found == units_left.end())
			{
				int before = 0;
				for (const panel_item& held : bag_before)
				{
					before += held.row_id == use.row_id ? held.quantity : 0;
				}
				const panel_item* now = find_owned_item_by_row_id(use.row_id);
				found = units_left.emplace(use.row_id, before - (now != nullptr ? now->quantity : 0)).first;
			}
			if (found->second <= 0)
			{
				return false;
			}
			--found->second;
			play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::consume,
			                                                  m_player.look().sex));
			return true;
		});
	}

	const hb::shared::net::item_effect_cache_row* in_game_screen::effect_of_kind(const panel_item& item,
	                                                                             game::item_effect kind) const
	{
		for (const std::uint16_t effect_id : item.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != game::no_item_effect ? m_context.content.item_effect_of(effect_id) : nullptr;
			if (effect != nullptr && static_cast<game::item_effect>(effect->kind) == kind)
			{
				return effect;
			}
		}
		return nullptr;
	}

	void in_game_screen::cancel_dye_target()
	{
		if (m_dye_tool_row_id == 0)
		{
			return;
		}
		m_dye_tool_row_id = 0;
		show_local_notice("feed.dye_cancelled", status_kind::info);
	}

	void in_game_screen::begin_dye_target(const panel_item& dye)
	{
		m_dye_tool_row_id = dye.row_id;
		m_status_feed.push(status_kind::info, "feed.dye_pick_target", {item_text::display_name(m_context.content, dye.name)});
	}

	bool in_game_screen::handle_dye_target_event(const event& incoming)
	{
		const bool escape = incoming.type == event_type::key_down && incoming.key == key_code::escape;
		const bool right_click = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::right;
		if (escape || right_click)
		{
			cancel_dye_target();
			return true;
		}
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return false;
		}
		const std::uint64_t target = item_under_cursor(incoming.x, incoming.y);
		if (target == 0)
		{
			return false; // not an item: the HUD and windows still answer; the world ignores it (handle_event)
		}
		pick_dye_target(target);
		return true;
	}

	std::uint64_t in_game_screen::item_under_cursor(int screen_x, int screen_y)
	{
		// only the window a click reaches first: an item under another window (or a modal) is not picked
		const dialog* front = m_dialogs.front_dialog_at(m_context, screen_x, screen_y);
		if (front == nullptr)
		{
			return 0;
		}
		if (front->id() == dialog_id::inventory)
		{
			return m_dialogs.find_as<inventory_dialog>(dialog_id::inventory)->item_at_screen(screen_x, screen_y, m_context);
		}
		if (front->id() == dialog_id::character_sheet)
		{
			return m_dialogs.find_as<character_sheet_dialog>(dialog_id::character_sheet)
				->worn_item_at_screen(screen_x, screen_y, m_context);
		}
		return 0;
	}

	void in_game_screen::pick_dye_target(std::uint64_t target_row_id)
	{
		// a local refusal keeps the pick armed for another try; the server checks the same again
		if (refuse_held_item(target_row_id, true))
		{
			return;
		}
		if (target_row_id == m_dye_tool_row_id)
		{
			show_notice(hb::shared::net::notice_code::dye_target_missing);
			return;
		}
		const panel_item* target = find_owned_item_by_row_id(target_row_id);
		if (target == nullptr || !target->is_dyable)
		{
			show_notice(hb::shared::net::notice_code::item_not_dyable);
			return;
		}
		// the same colour again spends a dye for nothing (Clear on an undyed item included)
		if (const panel_item* dye = find_owned_item_by_row_id(m_dye_tool_row_id); dye != nullptr)
		{
			const hb::shared::net::item_effect_cache_row* effect = effect_of_kind(*dye, game::item_effect::dye_item);
			if (effect != nullptr && static_cast<int>(target->color_id) == effect->value_min)
			{
				show_notice(hb::shared::net::notice_code::item_already_that_colour);
				return;
			}
		}
		if (m_player_dead || !m_networked)
		{
			m_dye_tool_row_id = 0;
			return;
		}
		hb::shared::net::use_item_on_item_request request;
		request.tool_row_id = m_dye_tool_row_id;
		request.target_row_id = target_row_id;
		m_connection.queue(request.serialize());
		m_dye_tool_row_id = 0;
	}

	//==========================================================================
	// chat item links (HB-0844)
	//==========================================================================

	namespace
	{
		// lang.json: the short line a link's tooltip shows while it waits, and for each answer that has no copy
		constexpr std::string_view id_link_looking_up = "chat.item_link.looking_up";
		constexpr std::string_view id_link_gone = "chat.item_link.gone";
		constexpr std::string_view id_link_unavailable = "chat.item_link.unavailable";
		constexpr std::string_view id_link_not_seen = "chat.item_link.not_seen";
		constexpr std::string_view id_link_rate_limited = "chat.item_link.rate_limited";
	} // namespace

	void in_game_screen::wire_chat_links()
	{
		chat_link_book& links = m_chat.links();
		links.m_on_lookup = [this](std::uint32_t uiid)
		{
			if (!m_networked)
			{
				return; // a local test has no server to ask
			}
			hb::shared::net::chat_item_lookup_request request;
			request.uiid = uiid;
			m_connection.queue(request.serialize());
		};
		m_say.set_links(&links);
		links.m_own_copy = [this](std::uint32_t uiid) { return own_copy_by_uiid(uiid); };
		// Shift+click on a bag or worn copy puts its link in the open chat input
		m_context.insert_chat_item_link = [this](std::uint32_t uiid) { return m_chat.insert_item_link(uiid); };
	}

	const panel_item* in_game_screen::own_copy_by_uiid(std::uint32_t uiid) const
	{
		if (uiid == 0)
		{
			return nullptr;
		}
		for (const std::vector<panel_item>* list : {&m_owned_items, &m_equipped_items})
		{
			const auto found = std::ranges::find_if(*list, [uiid](const panel_item& item) { return item.uiid == uiid; });
			if (found != list->end())
			{
				return &*found;
			}
		}
		return nullptr;
	}

	panel_item in_game_screen::link_item_from_answer(const hb::shared::net::chat_item_lookup_result& answer) const
	{
		// the same per-copy state a bag row carries; the definition resolves from the items cache
		panel_item entry;
		entry.uiid = answer.uiid;
		entry.item_id = static_cast<int>(answer.item_id);
		entry.location = static_cast<int>(game::item_location::inventory);
		entry.current_durability = static_cast<int>(answer.current_durability);
		entry.max_durability = static_cast<int>(answer.max_durability);
		entry.is_soulbound = answer.is_soulbound != 0;
		entry.color_id = answer.color_id;
		entry.apply_affix_block(hb::shared::net::item_affix_block{answer.affix_id}, answer.unit_value);
		if (const hb::shared::net::item_cache_row* def =
		        answer.item_id <= std::numeric_limits<std::uint16_t>::max()
		            ? m_context.content.item_of(static_cast<std::uint16_t>(answer.item_id))
		            : nullptr;
		    def != nullptr)
		{
			apply_item_definition(entry, *def);
		}
		return entry;
	}

	void in_game_screen::render_chat_link_tooltip(renderer& target, const tooltip_style::scope& tip)
	{
		const chat_link_book& links = m_chat.links();
		const std::uint32_t uiid = links.hovered();
		if (uiid == 0)
		{
			return;
		}
		if (const panel_item* own = own_copy_by_uiid(uiid); own != nullptr)
		{
			inventory_panel::render_item_tooltip(target, m_context, tip, *own); // the bag copy's own tooltip
			return;
		}
		std::string_view line_id = id_link_looking_up;
		switch (links.phase_of(uiid))
		{
		case chat_link_book::phase::ready:
			if (const auto* answer = links.held(uiid); answer != nullptr)
			{
				inventory_panel::render_item_tooltip(target, m_context, tip, link_item_from_answer(*answer));
				return;
			}
			break;
		case chat_link_book::phase::gone:
			line_id = id_link_gone;
			break;
		case chat_link_book::phase::unavailable:
			line_id = id_link_unavailable;
			break;
		case chat_link_book::phase::not_seen:
			line_id = id_link_not_seen;
			break;
		case chat_link_book::phase::rate_limited:
			line_id = id_link_rate_limited;
			break;
		case chat_link_book::phase::looking_up:
			break;
		}
		draw_hint_tooltip(target, tip, m_context.dialog_font_regular, lang::get(line_id), m_context.mouse_x,
		                  m_context.mouse_y, m_context.target.ui_width(), native_height);
	}
} // namespace hb::client
