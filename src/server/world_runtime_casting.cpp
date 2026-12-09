#include "world_runtime.h"

#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's spell casting: the spell book, arm / release / cancel and pending casts.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;
	namespace units = hb::shared::units;

	void world_runtime::load_character_spells(client_session& session, const std::vector<stored_spell>& spells)
	{
		session.known_spells.clear();
		for (const stored_spell& row : spells)
		{
			const auto spell_id = static_cast<int>(row.spell_id);
			if (m_spells.definition_of(spell_id) == nullptr)
			{
				// The key to spells removes a row whose spell left hb_world, so this spell exists but was skipped at
				// load. The row is kept (player data is never destroyed for a content fault) and not served.
				log::warning("spells: character {} holds spell id {}, which the spell catalog did not load - kept in "
				             "the book table, not served",
				             session.character_id, spell_id);
				continue;
			}
			session.known_spells.push_back(spell_id);
		}
	}

	int world_runtime::spell_success_chance(int intelligence)
	{
		// INT only adds: magic failure is not built, so a low INT must not pull mastery below certain.
		const int int_bonus = std::max(0, (intelligence - spell_int_roll_floor) / spell_int_roll_divisor);
		return std::clamp(spell_mastery_default + int_bonus, spell_success_min_pct, spell_success_max_pct);
	}

	bool world_runtime::wears_item(const std::vector<hb::shared::net::inventory_item>& inventory, int item_id)
	{
		for (const hb::shared::net::inventory_item& item : inventory)
		{
			if (item.location != location_equipped || static_cast<int>(item.item_id) != item_id)
			{
				continue;
			}
			if (item.max_durability > 0 && item.current_durability == 0)
			{
				continue; // a broken piece is not worn for any rule (build_combat_profile)
			}
			return true;
		}
		return false;
	}

	bool world_runtime::spell_item_gate_open(const spell_definition& spell,
	                                         const std::vector<hb::shared::net::inventory_item>& inventory)
	{
		return !spell.required_item_id.has_value() || wears_item(inventory, *spell.required_item_id);
	}

	bool world_runtime::spell_hands_gate_open(const spell_definition& spell,
	                                          const std::vector<hb::shared::net::inventory_item>& inventory,
	                                          const item_service& items)
	{
		if (!spell.requires_wand)
		{
			return true;
		}
		hb::shared::game::casting_hands hands;
		for (const hb::shared::net::inventory_item& item : inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			// Broken or not, a worn item fills its hand.
			if (const item_definition* def = items.definition_of(static_cast<int>(item.item_id)))
			{
				hands = hb::shared::game::add_worn_to_hands(hands, def->equip_position, def->item_sub_type);
			}
		}
		return hb::shared::game::hands_free_to_cast(hands);
	}

	world_runtime::worn_cast_gear world_runtime::worn_cast_gear_of(
		const std::vector<hb::shared::net::inventory_item>& inventory, const item_service& items)
	{
		namespace game = hb::shared::game;
		worn_cast_gear gear;
		for (const hb::shared::net::inventory_item& item : inventory)
		{
			if (item.location != location_equipped || (item.max_durability > 0 && item.current_durability == 0))
			{
				continue; // a bag copy or a broken piece gives nothing (the rule build_combat_profile states)
			}
			const item_definition* def = items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			// One on-cast effect, from the type's slots or the copy's affix row (HB-0840 F.9): the same rules for both.
			const auto apply_on_cast = [&gear](int kind, int trigger, int value)
			{
				if (game::is_on_cast_effect(kind, trigger, game::item_effect::mana_save))
				{
					gear.mana_save_pct = game::add_mana_save_pct(gear.mana_save_pct, value);
				}
				else if (game::is_on_cast_effect(kind, trigger, game::item_effect::magic_damage_bonus))
				{
					gear.magic_damage_factor =
						fold_damage_output_factor(gear.magic_damage_factor, game::magic_damage_bonus_factor(value));
				}
				else if (game::is_on_cast_effect(kind, trigger, game::item_effect::magic_damage_penalty))
				{
					gear.magic_damage_factor =
						fold_damage_output_factor(gear.magic_damage_factor, game::magic_damage_penalty_factor(value));
				}
			};
			// F.9: the type's slots and the copy's affix row through the one reader
			for (const effect_definition* effect : items.copy_effects(*def, item.affix.affix_id))
			{
				apply_on_cast(effect->kind, effect->trigger, effect->value_min);
			}
		}
		return gear;
	}

	int world_runtime::cast_mana_cost(const client_session& session, const spell_definition& spell) const
	{
		return mana_cost_after_worn_save(session, spell.mana_cost);
	}

	int world_runtime::mana_cost_after_worn_save(const client_session& session, int base_cost) const
	{
		return hb::shared::game::mana_cost_after_save(base_cost,
		                                              worn_cast_gear_of(session.inventory, m_items).mana_save_pct);
	}

	int world_runtime::payable_mana(int cost) const
	{
		return m_combat.spells.unlimited_mana ? 0 : std::max(0, cost); // HB-0568: unlimited casting spends nothing
	}

	void world_runtime::spend_cast_mana(client_session& session, int cost)
	{
		session.current_mp = std::max(0, session.current_mp - cost);
		send_player_vitals(session);
	}

	bool world_runtime::knows_spell(const client_session& session, int spell_id) const
	{
		return std::find(session.known_spells.begin(), session.known_spells.end(), spell_id) !=
		       session.known_spells.end();
	}

	bool world_runtime::has_spell(const client_session& session, int spell_id)
	{
		return std::ranges::find(session.known_spells, spell_id) != session.known_spells.end() ||
		       std::ranges::find(session.granted_spells, spell_id) != session.granted_spells.end();
	}

	std::vector<int> world_runtime::worn_spell_grants(const client_session& session) const
	{
		namespace game = hb::shared::game;
		std::vector<int> granted;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			for (const int effect_id : def->effect_ids)
			{
				const effect_definition* effect = m_items.effect_of(effect_id);
				if (effect == nullptr ||
				    effect->kind != static_cast<int>(game::item_effect::grants_spell_while_equipped) ||
				    effect->trigger != static_cast<int>(game::effect_trigger::on_equip) ||
				    m_spells.definition_of(effect->spell_id) == nullptr)
				{
					continue;
				}
				granted.push_back(effect->spell_id);
			}
		}
		std::ranges::sort(granted);
		const auto [first, last] = std::ranges::unique(granted);
		granted.erase(first, last);
		return granted;
	}

	void world_runtime::send_spell_grants(client_session& session)
	{
		hb::shared::net::spell_grants grants;
		grants.spell_ids.reserve(session.granted_spells.size());
		for (const int spell_id : session.granted_spells)
		{
			grants.spell_ids.push_back(static_cast<std::uint16_t>(spell_id));
		}
		session.conn.queue_message(grants.serialize());
	}

	void world_runtime::settle_spell_grants(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.grants_stale || !session.entered)
			{
				continue; // an entry builds the set itself (send_entry_snapshot)
			}
			session.grants_stale = false;
			std::vector<int> granted = worn_spell_grants(session);
			if (granted == session.granted_spells)
			{
				continue;
			}
			session.granted_spells = std::move(granted);
			send_spell_grants(session);
			if (session.cast_armed && !has_spell(session, session.cast_spell_id))
			{
				log::debug("cast cancelled: player {} lost spell {} with the item that granted it",
				           session.entity.id(), session.cast_spell_id);
				cancel_cast(session, hb::shared::net::notice_code::spell_not_known, now);
			}
		}
	}

	bool world_runtime::grant_spell(client_session& session, const spell_definition& spell, std::int64_t gold_cost)
	{
		if (knows_spell(session, spell.id))
		{
			return false; // already in the book; UNIQUE (character_id, spell_id) would refuse it too
		}
		// The debit and the book row are one atomic unit (magic-shop.md sect. 8; db_off_tick 3d): they land
		// together or not at all, and the session changes now since nothing waits on MySQL.
		const std::optional<std::vector<gold_debit_step>> debit = plan_currency_debit(session, m_items.gold_item_id(), gold_cost);
		if (!debit.has_value() ||
		    !ledger_covers(bag_of(session.character_id), m_items.gold_item_id(), gold_cost, cause_of(ledger_sink::spell_learn)))
		{
			log::warning("spells: character {} cannot cover {} gold for '{}' - not granted", session.character_id,
			             gold_cost, spell.spell_name);
			return false;
		}
		write_unit unit = atomic_unit(unit_spell_learn);
		const bag_mark before = mark_bag(session); // HB-0845: a refused learn gives the gold back and forgets the spell
		queue_gold_debit(*debit, unix_time::now_unix_seconds(), unit);
		ledger_burn(unit, bag_of(session.character_id), m_items.gold_item_id(), gold_cost, ledger_sink::spell_learn); // HB-0887
		unit.ops.push_back(spell_row_insert(session.account_id, session.character_id, spell.id));
		apply_gold_debit(session, *debit);
		statistics_note_gold_spent(session, m_items.gold_item_id(), gold_cost); // HB-0794
		session.known_spells.push_back(spell.id);
		undo_bag_on_refusal(unit, session, before);
		undo_learning_on_refusal(unit, session.character_id, learned_undo{.spells = {spell.id}});
		enqueue_player_unit(session.character_id, std::move(unit));
		if (gold_cost > 0)
		{
			send_inventory_snapshot(session); // the debit rides inventory_update, ahead of spell_learned
		}
		// Acquisition only: spell_learned never revokes (spells.md 4.17).
		hb::shared::net::spell_learned learned;
		learned.spell_id = static_cast<std::uint16_t>(spell.id);
		learned.result = static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
		session.conn.queue_message(learned.serialize());
		log::info("spells: character {} learned '{}'", session.character_id, spell.spell_name);
		return true;
	}

	void world_runtime::handle_spell_arm(client_session& session,
	                                     const hb::shared::net::spell_arm_request& request, double now)
	{
		namespace game = hb::shared::game;

		// Step 1 of 2 (spells.md 4.32): the five aimless gates. A player-reachable refusal answers with a notice,
		// an anti-cheat one is dropped silently; mana is spent at resolution, and a refusal arms nothing.

		// 0. Never mid-step (HB-0447): the client holds a cast until its step lands, so an arm still sliding between
		//    tiles is not an honest client's. Dropped silently, before the re-arm cancel, so it changes nothing.
		if (now < session.settled_at_seconds - cast_timing_tolerance_seconds)
		{
			log::debug("arm dropped: player {} is mid-step ({:.3f}s before settled)", session.entity.id(),
			           session.settled_at_seconds - now);
			return;
		}

		// 0b. One wind-up at a time (HB-0851): an arm while the standing one is still winding up is dropped silently and
		//     leaves it untouched, so spamming a spell cannot restart the wind-up. Readied (wound up within tolerance,
		//     the same test the release uses) or released, a new arm replaces it as below.
		if (session.cast_armed && !session.cast_released &&
		    now < session.cast_resolve_seconds - cast_timing_tolerance_seconds)
		{
			log::debug("arm dropped: player {} is still winding up cast {} ({:.3f}s left)", session.entity.id(),
			           session.cast_id, session.cast_resolve_seconds - now);
			return;
		}

		// A re-arm replaces the arm (spells.md 4.35d), cancelled before every gate: the client has already moved on.
		cancel_cast(session, std::nullopt, now);
		interrupt_station_use(session); // casting ends a station use (HB-0661)
		interrupt_fishing(session);     // and a line (HB-0715)
		interrupt_gathering(session);   // and a herb pick (HB-0815)

		// 1. alive, entered, not flinching - and not gated by a status
		if (session.dead || now < session.flinch_until)
		{
			return;
		}
		if (gates_of(session.statuses).blocks_cast)
		{
			// Refused with status_forbids: nothing was interrupted, and the client disarms its optimistic row.
			log::debug("arm refused: player {} is silenced by a status - '{}' not armed", session.entity.id(),
			           request.spell_id);
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// 2. the spell exists AND the character has learned it. Both halves are anti-cheat, so both are silent.
		const spell_definition* spell = m_spells.definition_of(static_cast<int>(request.spell_id));
		if (spell == nullptr)
		{
			log::debug("cast dropped: player {} named unknown spell {}", session.entity.id(), request.spell_id);
			return;
		}
		if (!has_spell(session, spell->id))
		{
			// Silent and logged (the explicit rule of spells.md 4.32 wins over its spell_not_known code).
			log::debug("cast dropped: player {} does not know '{}'", session.entity.id(), spell->spell_name);
			return;
		}
		if (spell->behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
		{
			// Seeded but not built: reachable only by racing a content edit, so it is said.
			send_action_notice(session, hb::shared::net::notice_code::cast_failed);
			return;
		}

		// 3. cooldown
		const auto cooling = session.spell_cooldown_until.find(spell->id);
		if (cooling != session.spell_cooldown_until.end() && now < cooling->second)
		{
			send_action_notice(session, hb::shared::net::notice_code::spell_on_cooldown);
			return;
		}

		// 4. INT, level, SPI: defence in depth behind the learn gate. Three codes since 2026-09-09; the first
		//    unmet wins, in the order stat_gate_notice pins (see decisions/world-self-test.md).
		const std::optional<hb::shared::net::notice_code> unmet = cast_stat_gate(session, *spell);
		if (unmet.has_value())
		{
			log::debug("cast refused: player {} fails a stat requirement for '{}' (notice {}) - "
			           "int {}/{} level {}/{} spi {}/{}",
			           session.entity.id(), spell->spell_name, static_cast<int>(*unmet),
			           session.stats.intelligence, spell->required_int, session.stats.level,
			           spell->required_level, session.stats.spirit, spell->required_spirit);
			send_action_notice(session, *unmet);
			return;
		}

		// 4b. The hand rule (HB-0388; 1999 Game.cpp:17586): free hands or a wand, refused before any cost.
		if (!spell_hands_gate_open(*spell, session.inventory, m_items))
		{
			log::debug("cast refused: player {} holds something other than a wand - '{}' needs free hands",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::hands_not_free);
			return;
		}

		// 4c. The item gate (HB-0388): a spell naming an item arms only while it is worn, refused before any cost.
		if (!spell_item_gate_open(*spell, session.inventory))
		{
			log::debug("cast refused: player {} does not wear item {} that '{}' requires", session.entity.id(),
			           spell->required_item_id.value_or(0), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::item_required);
			return;
		}

		// 5. mana, less the worn mana save, then player_on_cast: worked out once, here (HB-0395), and charged at
		//    resolution; never below 0.
		const int base_cost = cast_mana_cost(session, *spell);
		int mana_cost = base_cost;
		static_cast<void>(fire_hook<scripts::hook_player_on_cast>(
			session, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_player_on_cast{.context = context,
				                                    .player_id = session.entity.id(),
				                                    .spell_id = spell->id,
				                                    .base_mana_cost = base_cost,
				                                    .mana_cost = mana_cost};
			}));
		mana_cost = payable_mana(mana_cost);
		if (session.current_mp < mana_cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::not_enough_mana);
			return;
		}

		// Armed. Holding still is the player's choice, never a lock: a move cancels (spells.md 4.35b).
		session.cast_armed = true;
		session.cast_released = false;
		session.cast_spell_id = spell->id;
		session.cast_mana_cost = mana_cost;
		session.cast_target_id = 0; // no aim yet - it arrives on spell_release_request
		session.cast_tile_x = session.entity.tile_x();
		session.cast_tile_y = session.entity.tile_y();
		session.cast_resolve_seconds = now + static_cast<double>(spell->cast_ms) / units::milliseconds_per_second;
		session.cast_id = m_next_cast_id++;
		// No aim yet: the reported facing, wrapped to 0-7, until the release brings a real aim.
		session.entity.set_direction(request.direction);
		// casting breaks off any open conversation, exactly as swinging does
		end_npc_interaction(session, true);

		// The wind-up breaks a concealment (user, 2026-09-08; see decisions/world-self-test.md): after the aimless
		// gates, before spell_cast_begin, so an enemy is shown the caster before the rune circle.
		if (break_statuses_on_cast(carrier_of(session), session.statuses))
		{
			log::debug("statuses: player {} broke a status by winding up '{}'", session.entity.id(),
			           spell->spell_name);
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}

		hb::shared::net::spell_cast_begin begin;
		begin.caster_id = session.entity.id();
		begin.spell_id = static_cast<std::uint16_t>(spell->id);
		// No aim at arm time: no target and the caster's own tile, where the rune circle spawns anyway.
		begin.target_id = 0;
		begin.tile_x = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_x())));
		begin.tile_y = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_y())));
		begin.direction = session.entity.facing();
		// Authoritative: observers pace the rune circle to this, never a client constant.
		begin.cast_ms = static_cast<std::uint16_t>(std::clamp(spell->cast_ms, 0, wire_u16_max));
		broadcast_to_observers_of(session.entity.id(), begin.serialize(), true);
	}

	// --- spell diagnostics: enum names for log lines only, kept here so nothing on the wire depends on them ---
	[[nodiscard]] std::string_view world_runtime::outcome_kind_name(int kind)
	{
		switch (static_cast<hb::shared::game::outcome_kind>(kind))
		{
		case hb::shared::game::outcome_kind::none:
			return "none";
		case hb::shared::game::outcome_kind::damage:
			return "damage";
		case hb::shared::game::outcome_kind::heal:
			return "heal";
		case hb::shared::game::outcome_kind::restore_pool:
			return "restore_pool";
		case hb::shared::game::outcome_kind::drain_pool:
			return "drain_pool";
		case hb::shared::game::outcome_kind::satiate_hunger:
			return "satiate_hunger";
		case hb::shared::game::outcome_kind::apply_status:
			return "apply_status";
		case hb::shared::game::outcome_kind::remove_status:
			return "remove_status";
		case hb::shared::game::outcome_kind::create_item:
			return "create_item";
		case hb::shared::game::outcome_kind::summon:
			return "summon";
		case hb::shared::game::outcome_kind::teleport:
			return "teleport";
		case hb::shared::game::outcome_kind::resurrect:
			return "resurrect";
		case hb::shared::game::outcome_kind::place_field:
			return "place_field";
		case hb::shared::game::outcome_kind::scan_vitals:
			return "scan_vitals";
		case hb::shared::game::outcome_kind::steal_ground_item:
			return "steal_ground_item";
		case hb::shared::game::outcome_kind::damage_durability:
			return "damage_durability";
		case hb::shared::game::outcome_kind::teleport_to_aim:
			return "teleport_to_aim";
		}
		return "unknown";
	}

	[[nodiscard]] std::string_view world_runtime::stat_pool_name(int pool)
	{
		switch (static_cast<hb::shared::game::stat_pool>(pool))
		{
		case hb::shared::game::stat_pool::none:
			return "none";
		case hb::shared::game::stat_pool::hp:
			return "hp";
		case hb::shared::game::stat_pool::mp:
			return "mp";
		case hb::shared::game::stat_pool::sp:
			return "sp";
		}
		return "unknown";
	}

	[[nodiscard]] std::string_view world_runtime::outcome_target_name(int target)
	{
		switch (static_cast<hb::shared::game::outcome_target>(target))
		{
		case hb::shared::game::outcome_target::caster:
			return "caster";
		case hb::shared::game::outcome_target::target_entity:
			return "target_entity";
		case hb::shared::game::outcome_target::target_tile:
			return "target_tile";
		case hb::shared::game::outcome_target::area_around_target:
			return "area_around_target";
		case hb::shared::game::outcome_target::area_around_caster:
			return "area_around_caster";
		case hb::shared::game::outcome_target::line_caster_to_target:
			return "line_caster_to_target";
		case hb::shared::game::outcome_target::impact_line:
			return "impact_line";
		case hb::shared::game::outcome_target::ray_band:
			return "ray_band";
		case hb::shared::game::outcome_target::ray_impact:
			return "ray_impact";
		}
		return "unknown";
	}

	// The beat mode for the resolution record, leading space included; per_tile prints blank, and the modes
	// that draw less than the footprint are named, since their beat counts look like faults (spells.md 4.42).
	[[nodiscard]] std::string_view world_runtime::beat_mode_note(beat_draw_mode mode)
	{
		switch (mode)
		{
		case beat_draw_mode::none:
			return " UNDRAWN";
		case beat_draw_mode::single_at_aim:
			return " ONE-BEAT-AT-AIM";
		case beat_draw_mode::direct_only:
			return " DIRECT-ONLY";
		case beat_draw_mode::per_tile:
			return "";
		}
		return "";
	}

	// A volley's strike tiles for the resolution record (spells.md 4.48), capped like the victim notes.
	[[nodiscard]] std::string world_runtime::strike_list_note(const std::vector<strike_point>& strikes,
	                                                           int strike_step_ms)
	{
		std::string note;
		std::size_t printed = 0;
		for (const strike_point& strike : strikes)
		{
			if (printed >= spell_debug_max_strike_notes)
			{
				note += std::format("(+{} more)", strikes.size() - printed);
				break;
			}
			// The stagger prints with the tile when authored: it explains which strikes landed together.
			note += strike_step_ms > 0
			            ? std::format("({},{})@{}ms", strike.tile.x, strike.tile.y,
			                          strike.roll_index * strike_step_ms)
			            : std::format("({},{})", strike.tile.x, strike.tile.y);
			++printed;
		}
		return note.empty() ? std::string("none") : note;
	}

	// An impact_line cast's rolled impacts for the resolution record (HB-0883), in landing order; Z marks the zone.
	[[nodiscard]] std::string world_runtime::impact_list_note(const std::vector<impact_point>& impacts)
	{
		std::string note;
		std::size_t printed = 0;
		for (const impact_point& impact : impacts)
		{
			if (printed >= spell_debug_max_impact_notes)
			{
				note += std::format("(+{} more)", impacts.size() - printed);
				break;
			}
			note += std::format("({},{}){}@{}ms", impact.tile.x, impact.tile.y, impact.in_zone ? "Z" : "",
			                    impact.offset_ms);
			++printed;
		}
		return note.empty() ? std::string("none") : note;
	}

	[[nodiscard]] std::string_view world_runtime::attack_permission_name(
		hb::shared::game::attack_permission permission)
	{
		switch (permission)
		{
		case hb::shared::game::attack_permission::allowed:
			return "allowed";
		case hb::shared::game::attack_permission::needs_force_friendly:
			return "needs_force_friendly";
		case hb::shared::game::attack_permission::needs_force_neutral:
			return "needs_force_neutral";
		case hb::shared::game::attack_permission::forbidden:
			return "forbidden";
		}
		return "unknown";
	}

	bool world_runtime::destination_open(const client_session& caster, const spell_definition& spell, int x, int y) const
	{
		namespace game = hb::shared::game;

		// Through walls is fine (user, HB-0411): no line of sight, only reach and a standable, free tile.
		const game::map_data* map = m_maps.map_of(caster.map_id);
		if (map == nullptr || !game::within_attack_reach(x - caster.entity.tile_x(), y - caster.entity.tile_y(), spell.cast_range_tiles))
		{
			return false;
		}
		return destination_tile_open(caster, x, y);
	}

	bool world_runtime::destination_tile_open(const client_session& caster, int x, int y) const
	{
		const hb::shared::game::map_data* map = m_maps.map_of(caster.map_id);
		if (map == nullptr || (x == caster.entity.tile_x() && y == caster.entity.tile_y()))
		{
			return false;
		}
		// A corpse does not occupy (tile_occupied lists living bodies only).
		return map->is_passable(x, y) && !tile_occupied(caster.map_id, x, y, caster.entity.id());
	}

	void world_runtime::handle_spell_release(client_session& session,
	                                         const hb::shared::net::spell_release_request& request, double now)
	{
		namespace game = hb::shared::game;

		// Step 2 of 2: the aim gates. A refusal refuses this click only and leaves the cast armed (spells.md
		// 4.35a); only the fizzle roll spends it.

		// Nothing armed, or a different spell: unreachable from a correct client, so silent and logged.
		if (!session.cast_armed || session.dead)
		{
			log::debug("release dropped: player {} has nothing armed", session.entity.id());
			return;
		}
		if (session.cast_released)
		{
			log::debug("release dropped: player {} already released cast {}", session.entity.id(),
			           session.cast_id);
			return;
		}
		if (static_cast<int>(request.spell_id) != session.cast_spell_id)
		{
			log::debug("release dropped: player {} released spell {} but armed {}", session.entity.id(),
			           request.spell_id, session.cast_spell_id);
			return;
		}
		// No aim during the wind-up (HB-0447): the client opens targeting only once it is wound up, so an earlier
		// release is dropped silently and the cast stays armed for the honest one.
		if (now < session.cast_resolve_seconds - cast_timing_tolerance_seconds)
		{
			log::debug("release dropped: player {} aimed {:.3f}s before cast {} was wound up", session.entity.id(),
			           session.cast_resolve_seconds - now, session.cast_id);
			return;
		}
		const spell_definition* spell = m_spells.definition_of(session.cast_spell_id);
		if (spell == nullptr)
		{
			// the catalog changed under a live wind-up (a cache force-push after a content edit)
			cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, now);
			return;
		}

		// 5b. The silence re-asked where a cast is spent (spells.md 4.50 item 19), since an arm has no expiry. It
		//     refuses the click and holds the arm (4.35a2), answering status_forbids; the gates feed the roll too.
		const status_gates gates = gates_of(session.statuses);
		if (gates.blocks_cast)
		{
			log::debug("release refused: player {} is silenced by a status - '{}' held armed, nothing spent",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// 5c. The two gear gates re-asked (HB-0388): the hands may have changed since the arm. Each refuses the click
		//     and holds the arm, as the silence does; nothing is spent.
		if (!spell_hands_gate_open(*spell, session.inventory, m_items))
		{
			log::debug("release refused: player {} holds something other than a wand - '{}' held armed",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::hands_not_free);
			return;
		}
		if (!spell_item_gate_open(*spell, session.inventory))
		{
			log::debug("release refused: player {} no longer wears item {} that '{}' requires - held armed",
			           session.entity.id(), spell->required_item_id.value_or(0), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::item_required);
			return;
		}

		// Safe attack mode, sampled at the release (the cast's swing; spells.md 4.58) and snapshot onto the cast.
		const bool safe_attack = hb::shared::net::attack_modes_safe(request.attack_modes);
		const bool force_held = hb::shared::net::attack_modes_force(request.attack_modes);
		session.last_attack_modes = request.attack_modes;

		// 6. The aim: an in-bounds tile within range - deliberately not walkable (user, 2026-09-06): a spell may
		//    land on water or a wall.
		int aim_x = static_cast<int>(request.tile_x);
		int aim_y = static_cast<int>(request.tile_y);
		// An entity only chooses a tile (spells.md 4.56): the server resolves the id to its own tile. An unknown
		// id refuses an entity-aimed spell but falls back to the sent tile for a ground-aimed one.
		const bool entity_aimed = spell->target_kind == static_cast<int>(game::spell_target::entity);
		client_session* target_player = nullptr;
		npc* target_npc = nullptr;
		// The id that resolved, re-read by the one-tile tolerance; 0 once the aim fell back to the tile.
		std::uint32_t aimed_entity_id = 0;
		if (request.target_id != 0)
		{
			const bool aimed_at_self = request.target_id == session.entity.id();
			target_npc = find_npc(request.target_id);
			if (target_npc == nullptr && !aimed_at_self)
			{
				target_player = find_session(request.target_id);
			}
			if (target_npc != nullptr)
			{
				aim_x = target_npc->entity.tile_x();
				aim_y = target_npc->entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (target_player != nullptr)
			{
				aim_x = target_player->entity.tile_x();
				aim_y = target_player->entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (aimed_at_self)
			{
				// The caster's own id, resolved to their real tile; kept out of target_player so the permission
				// gate never asks about ourselves.
				aim_x = session.entity.tile_x();
				aim_y = session.entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (entity_aimed)
			{
				// Each refusal logs itself; the arm is still held.
				log::debug("release refused: player {} aimed at unknown entity {}", session.entity.id(),
				           request.target_id);
				send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
				return;
			}
			else
			{
				log::debug("release: player {} named unknown entity {} aiming '{}' - ground-aimed, so the cast "
				           "falls back to the sent tile ({}, {})",
				           session.entity.id(), request.target_id, spell->spell_name, aim_x, aim_y);
			}
		}
		if (spell->target_kind == static_cast<int>(game::spell_target::self))
		{
			aim_x = session.entity.tile_x();
			aim_y = session.entity.tile_y();
		}
		const game::map_data* map = m_maps.map_of(session.map_id);
		if (map == nullptr)
		{
			log::debug("release refused: player {} is on unknown map '{}'", session.entity.id(),
			           m_maps.label_of(session.map_id));
			return; // a server-side state fault; nothing the player did
		}
		// Range first, so an out-of-range aim always answers out_of_range.
		const int aim_dx = aim_x - session.entity.tile_x();
		const int aim_dy = aim_y - session.entity.tile_y();
		if (!game::within_attack_reach(aim_dx, aim_dy, spell->cast_range_tiles))
		{
			log::debug("release refused: player {} aimed '{}' at ({}, {}) - {},{} tiles away, range {}",
			           session.entity.id(), spell->spell_name, aim_x, aim_y, aim_dx, aim_dy,
			           spell->cast_range_tiles);
			send_action_notice(session, hb::shared::net::notice_code::out_of_range);
			return;
		}
		if (!map->in_bounds(aim_x, aim_y))
		{
			log::debug("release refused: player {} aimed '{}' off the map at ({}, {})", session.entity.id(),
			           spell->spell_name, aim_x, aim_y);
			send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
			return;
		}

		// 7. ZONE, at the action gate where the actor is known (spells.md 4.31); creatures are never zone-gated.
		//    castable_in_no_damage_zone exempts a spell (spells.md 4.57): the zone stops damage, not offence.
		{
			const bool zone_forbids =
				!m_maps.damage_allowed(session.map_id) ||
				hb::shared::game::is_no_damage_tile(*map, session.entity.tile_x(), session.entity.tile_y()) ||
				hb::shared::game::is_no_damage_tile(*map, aim_x, aim_y);
			if (zone_refuses_spell(spell->category, zone_forbids, spell->castable_in_no_damage_zone))
			{
				log::debug("release refused: player {} - no-damage zone (map '{}' allows {}, caster tile {}, "
				           "aim tile {}, castable_in_no_damage_zone {})",
				           session.entity.id(), m_maps.label_of(session.map_id),
				           m_maps.damage_allowed(session.map_id) ? 1 : 0,
				           hb::shared::game::is_no_damage_tile(*map, session.entity.tile_x(), session.entity.tile_y()) ? "nodamage"
				                                                                             : "ok",
				           hb::shared::game::is_no_damage_tile(*map, aim_x, aim_y) ? "nodamage" : "ok",
				           spell->castable_in_no_damage_zone ? 1 : 0);
				send_action_notice(session, hb::shared::net::notice_code::magic_forbidden);
				return;
			}
		}

		if (const std::optional<hb::shared::net::notice_code> refused = release_target_refusal(
		        session, *spell, target_player, target_npc, entity_aimed, aim_x, aim_y, safe_attack, force_held, now))
		{
			send_action_notice(session, *refused);
			return;
		}

		// No concealment break here, deliberately: it moved to the wind-up (handle_spell_arm).

		// 9. The success roll, the one gate that spends the cast. It lives here, at the target click, never in the
		//    wind-up. A fizzle costs no mana (1999); none can happen yet (spell_success_chance), and no status
		//    shifts the roll since legacy world 0106.
		const int success_chance = spell_success_chance(session.stats.intelligence);
		if (m_roll.range(1, spell_success_max_pct) > success_chance)
		{
			cancel_cast(session, hb::shared::net::notice_code::cast_failed, now);
			return;
		}

		// Every gate passed; the cast resolves at the wind-up fixed at arm time, never as fast as the player clicks.
		session.cast_released = true;
		// The resolved id, not the requested one.
		session.cast_target_id = aimed_entity_id;
		session.cast_tile_x = aim_x;
		session.cast_tile_y = aim_y;
		// The safe mode it was released under, carried rather than re-read a wind-up later.
		session.cast_safe_attack = safe_attack;
		session.cast_force_held = force_held;
		// Face the aim (a self-cast keeps its facing).
		if (aim_x != session.entity.tile_x() || aim_y != session.entity.tile_y())
		{
			session.entity.set_direction(static_cast<std::uint8_t>(game::direction_from_delta(
				aim_x - session.entity.tile_x(), aim_y - session.entity.tile_y())));
		}
	}

	std::optional<hb::shared::net::notice_code> world_runtime::release_target_refusal(
		client_session& session, const spell_definition& spell, const client_session* target_player, const npc* target_npc,
		bool entity_aimed, int aim_x, int aim_y, bool safe_attack, bool force_held, double now)
	{
		namespace game = hb::shared::game;

		// 7b. A field spell is not castable in safe attack mode (user rule, 2026-09-07): a placed field burns
		//     everyone, its caster included, so it cannot keep safe mode's promise. Keyed on the outcome kind.
		if (safe_attack && spell_places_a_field(spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - it places a ground field and safe attack "
			           "mode is on",
			           session.entity.id(), spell.spell_name);
			return hb::shared::net::notice_code::safe_mode_forbids;
		}

		// 8. Permission, for an entity-aimed spell's named target only (melee's pair); a ground spell's aim names
		//    a tile, and its victims are judged at the beat.
		if (entity_aimed && spell.category == static_cast<int>(game::spell_category::offensive) &&
		    (target_player != nullptr || target_npc != nullptr))
		{
			const game::attack_permission permission = game::attack_permission_of(
				game::identity_of_player(session.entity),
				target_player != nullptr ? game::identity_of_player(target_player->entity)
				                         : game::identity_of_creature(target_npc->entity),
				m_combat.pvp);
			// Refused when either the player's safe mode or the spell's can_target_friendly protects the
			// target (spells.md 4.58), outright like melee, holding the arm.
			if (!spell_may_strike(permission, safe_attack, force_held, spell.can_target_friendly))
			{
				log::debug("release refused: player {} may not aim '{}' at {} {} - permission={} "
				           "(safe_attack {}, ctrl {}, can_target_friendly {})",
				           session.entity.id(), spell.spell_name, target_player != nullptr ? "player" : "npc",
				           target_player != nullptr ? target_player->entity.id() : target_npc->entity.id(),
				           attack_permission_name(permission), safe_attack ? 1 : 0,
				           force_held ? 1 : 0, spell.can_target_friendly ? 1 : 0);
				return hb::shared::net::notice_code::no_valid_target;
			}
		}

		// 8b. The bag for grants to the caster, judged before the cost as the resolve judges it: every item whole
		//     (one stack per id) and the new slots; a roll group counts its worst member. apply_spell_beat
		//     re-checks what this cannot see.
		{
			const self_grant_need need = self_grant_need_of(session, spell);
			const int slots_used = bag_slots_used(session);
			if (!need.fits_whole || need.slots_wanted > std::max(0, m_ground.inventory_max - slots_used))
			{
				log::debug("release refused: player {} cannot cast '{}' - bag holds {}/{} slot(s), the cast would "
				           "take {} more, every grant fits whole: {}",
				           session.entity.id(), spell.spell_name, slots_used, m_ground.inventory_max,
				           need.slots_wanted, need.fits_whole ? 1 : 0);
				return hb::shared::net::notice_code::inventory_full;
			}
			if (!need.unique_room)
			{
				// HB-0843: required_value 0 here - the release gate names no group; the beat's own refusal would
				log::debug("release refused: player {} cannot cast '{}' - a grant would pass a unique group",
				           session.entity.id(), spell.spell_name);
				return hb::shared::net::notice_code::item_unique_held;
			}
		}

		// 8c. One ward at a time (spells.md 4.46): refused, not replaced, before anything is spent (1999 charged
		//     the mana first, Game.cpp:19327).
		{
			std::string blocked_by;
			if (exclusive_ward_blocked(session, spell, aim_x, aim_y, safe_attack, force_held, now, blocked_by))
			{
				log::debug("release refused: player {} cannot cast '{}' - {}", session.entity.id(),
				           spell.spell_name, blocked_by);
				return hb::shared::net::notice_code::already_protected;
			}
		}

		// 8c2. A map at its creature limit (HB-0416): every creature counts, so a summon is refused before the cost.
		//      no_valid_target is the nearest existing code; the player sees the same walk-back as a boxed-in cast.
		if (summon_map_full(session, spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - map {} holds its creature limit of {}",
			           session.entity.id(), spell.spell_name, m_maps.label_of(session.map_id),
			           m_creatures.creature_limit_of(session.map_id));
			return hb::shared::net::notice_code::no_valid_target;
		}

		// 8d. No free tile for a summon (user, 2026-09-08): refused before the cost; summon_creature re-checks.
		//     no_valid_target is the nearest existing code (a dedicated one is a wire change).
		if (summon_placement_blocked(session, spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - no free tile within {} of ({}, {})",
			           session.entity.id(), spell.spell_name, m_combat.spells.summon_placement_radius_tiles,
			           session.entity.tile_x(), session.entity.tile_y());
			return hb::shared::net::notice_code::no_valid_target;
		}

		// 8e. Teleport (HB-0411): the aimed tile must be one the caster can stand on - their own tile, a wall, water or a
		//     living body refuses the click, holding the arm. no_valid_target is the code that walks the client back.
		if (spell.target_kind == static_cast<int>(game::spell_target::destination) &&
		    !destination_open(session, spell, aim_x, aim_y))
		{
			log::debug("release refused: player {} aimed '{}' at ({}, {}) - not a free tile to stand on",
			           session.entity.id(), spell.spell_name, aim_x, aim_y);
			return hb::shared::net::notice_code::no_valid_target;
		}
		return std::nullopt;
	}

	bool world_runtime::cast_from_item(client_session& session, int spell_id, double now)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::notice_code;
		const spell_definition* spell = m_spells.definition_of(spell_id);
		if (spell == nullptr || spell->behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
		{
			log::warning("item cast: player {} used an item naming spell {}, which is not castable", session.entity.id(),
			             spell_id);
			send_action_notice(session, notice_code::cast_failed);
			return false;
		}
		if (gates_of(session.statuses).blocks_cast)
		{
			send_action_notice(session, notice_code::status_forbids);
			return false;
		}
		const game::map_data* map = m_maps.map_of(session.map_id);
		if (map == nullptr)
		{
			return false; // a server-side state fault; nothing the player did
		}
		if (zone_refuses_cast_here(session, *spell))
		{
			send_action_notice(session, notice_code::magic_forbidden);
			return false;
		}
		constexpr bool item_safe_attack = true; // the user is the only target
		constexpr bool item_force_held = false;
		// HB-0834 C.7: one ward at a time, as a cast (8c); a ward potion under a live rival ward is refused, not spent.
		{
			std::string blocked_by;
			if (exclusive_ward_blocked(session, *spell, session.entity.tile_x(), session.entity.tile_y(),
			                           item_safe_attack, item_force_held, now, blocked_by))
			{
				log::debug("item cast: player {} cannot cast '{}' from an item - {}", session.entity.id(),
				           spell->spell_name, blocked_by);
				send_action_notice(session, notice_code::already_protected);
				return false;
			}
		}
		// The item replaces any arm in hand, then resolves at once on the user: the item is the whole cost.
		cancel_cast(session, std::nullopt, now);
		session.cast_id = m_next_cast_id++;
		session.cast_spell_id = spell->id;
		session.cast_mana_cost = 0;
		session.cast_target_id = session.entity.id();
		session.cast_tile_x = session.entity.tile_x();
		session.cast_tile_y = session.entity.tile_y();
		session.cast_safe_attack = item_safe_attack;
		session.cast_force_held = item_force_held;
		resolve_spell_cast(session, *spell, now);
		advance_pending_casts(now); // its t = 0 beats land now, as a released cast's would on this poll
		log::info("item cast: player {} ('{}') cast '{}' from an item", session.entity.id(), session.name,
		          spell->spell_name);
		return true;
	}

	std::optional<hb::shared::net::notice_code> world_runtime::cast_stat_gate(const client_session& session,
	                                                                         const spell_definition& spell) const
	{
		return stat_gate_notice(session.stats.intelligence, session.stats.level, session.stats.spirit,
		                        m_combat.spells.ignore_int_requirement ? 0 : spell.required_int, spell.required_level,
		                        spell.required_spirit);
	}

	bool world_runtime::zone_refuses_cast_here(const client_session& session, const spell_definition& spell) const
	{
		const hb::shared::game::map_data* map = m_maps.map_of(session.map_id);
		const bool zone_forbids = !m_maps.damage_allowed(session.map_id) ||
		                          (map != nullptr && hb::shared::game::is_no_damage_tile(*map, session.entity.tile_x(), session.entity.tile_y()));
		return zone_refuses_spell(spell.category, zone_forbids, spell.castable_in_no_damage_zone);
	}

	void world_runtime::handle_spell_cancel(client_session& session, const hb::shared::net::spell_cancel_request&,
	                                        double now)
	{
		cancel_cast(session, std::nullopt, now);
	}

	// HB-0678: DELIBERATELY duplicates the Teleport spell's warp (perform_warp, exact landing, the tile rule) so a GM
	// tool never depends on player content: no spell row, definition or cast pipeline is read here, and the art is the
	// client's own. See .claude/design/decisions/gm-tools.md, "GM commands are self-contained".
	void world_runtime::handle_gm_teleport(client_session& session, const hb::shared::net::gm_teleport_request& request)
	{
		// Asked on every request, never cached: a role change or a toggle applies at once. Refused = silent. The role
		// gate is the /teleport row's own role_level, so the command and the click always agree; no row, no click.
		const hb::shared::game::chat_command_def* command =
			m_chat_commands.find(static_cast<std::uint16_t>(chat_commands::chat_command_id::teleport));
		if (!session.entered || session.dead || !session.gm_teleport || command == nullptr ||
		    effective_role(session) < command->role_level)
		{
			log::debug("gm teleport dropped: player {} (role {}, toggle {}, command row {})", session.entity.id(),
			           effective_role(session), session.gm_teleport, command != nullptr);
			return;
		}
		const int to_x = request.tile_x;
		const int to_y = request.tile_y;
		if (!destination_tile_open(session, to_x, to_y))
		{
			log::debug("gm teleport refused: player {} aimed at ({}, {}) - not a free tile to stand on",
			           session.entity.id(), to_x, to_y);
			send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
			return;
		}
		const std::uint32_t mover_id = session.entity.id();
		hb::shared::net::gm_teleport_visual visual;
		visual.mover_id = mover_id;
		visual.from_x = static_cast<std::uint16_t>(session.entity.tile_x());
		visual.from_y = static_cast<std::uint16_t>(session.entity.tile_y());
		visual.to_x = static_cast<std::uint16_t>(to_x);
		visual.to_y = static_cast<std::uint16_t>(to_y);
		visual.direction = session.entity.facing(); // the exact landing keeps it
		const hb::shared::net::message packed = visual.serialize();
		// Everyone who sees the origin now gets it BEFORE the warp (the mover included); everyone who sees the
		// destination afterwards and did not already, once the warp has landed: one copy per recipient.
		std::unordered_set<std::uint32_t> told;
		for (client_session& observer : m_clients)
		{
			if (observer.entered && (observer.entity.id() == mover_id || known_contains(observer.known_ids, mover_id)))
			{
				observer.conn.queue_message(packed);
				told.insert(observer.entity.id());
			}
		}
		map_teleport destination{};
		destination.dest_map_id = session.map_id;
		destination.dest_x = to_x;
		destination.dest_y = to_y;
		if (!perform_warp(session, destination, warp_landing::exact))
		{
			log::warning("gm teleport: the warp refused player {} -> ({}, {})", mover_id, to_x, to_y);
			return;
		}
		session.teleport_pending = false; // a step onto a teleport tile that was still sliding is void
		for (client_session& observer : m_clients)
		{
			if (observer.entered && !told.contains(observer.entity.id()) && known_contains(observer.known_ids, mover_id))
			{
				observer.conn.queue_message(packed);
			}
		}
		log::info("gm teleport: player {} ('{}') -> ({}, {})", mover_id, session.name, to_x, to_y);
	}

	bool world_runtime::end_cast(client_session& session, double now)
	{
		if (!session.cast_armed)
		{
			return false;
		}
		session.cast_armed = false;
		session.cast_released = false;
		session.cast_spell_id = 0;
		session.cast_target_id = 0;
		session.cast_id = 0;
		session.cast_mana_cost = 0;
		// Any cancel, by any route, starts the post-action move hold (HB-0354).
		hold_movement_after(session, now);
		return true;
	}

	void world_runtime::cancel_cast(client_session& session,
	                                std::optional<hb::shared::net::notice_code> reason, double now)
	{
		// A staff's waiting bolt rides its pending swing (HB-0637), which the flinch, death, step and warp paths
		// cancel themselves; an item use or a re-arm cancels neither.
		if (!end_cast(session, now))
		{
			return;
		}
		if (!session.entered)
		{
			return;
		}
		// The retraction, on every route (spells.md 4.35e), to the begin's audience including the caster.
		hb::shared::net::spell_cast_cancelled cancelled;
		cancelled.caster_id = session.entity.id();
		broadcast_to_observers_of(session.entity.id(), cancelled.serialize(), true);
		// A player-caused cancel is silent; a world-caused one (death, a warp) explains itself.
		if (reason.has_value())
		{
			send_action_notice(session, *reason);
		}
	}

	void world_runtime::resolve_pending_casts(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.cast_armed)
			{
				continue;
			}
			// An unreleased arm has no expiry (spells.md 4.35a): every exit is under the player's hand.
			if (!session.cast_released)
			{
				continue;
			}
			// RELEASED, but the wind-up may still be running: a release that beat it waits out the remainder.
			if (now < session.cast_resolve_seconds)
			{
				continue;
			}
			const spell_definition* spell = m_spells.definition_of(session.cast_spell_id);
			if (spell == nullptr)
			{
				// the catalog changed under a live wind-up (a cache force-push after a content edit)
				cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, now);
				continue;
			}
			// The book's last ask (HB-0643): settle_spell_grants already ends a cast whose granting item came off;
			// this backstop holds should anything else take the spell away.
			if (!has_spell(session, spell->id))
			{
				cancel_cast(session, hb::shared::net::notice_code::spell_not_known, now);
				continue;
			}
			// The gear gates' last ask (HB-0388), where the mana is paid: a change of hands after the release ends the
			// cast unpaid rather than letting it resolve without its gear.
			if (!spell_hands_gate_open(*spell, session.inventory, m_items))
			{
				log::debug("cast cancelled: player {} took up something other than a wand before '{}' resolved",
				           session.entity.id(), spell->spell_name);
				cancel_cast(session, hb::shared::net::notice_code::hands_not_free, now);
				continue;
			}
			if (!spell_item_gate_open(*spell, session.inventory))
			{
				log::debug("cast cancelled: player {} let go of item {} before '{}' resolved", session.entity.id(),
				           spell->required_item_id.value_or(0), spell->spell_name);
				cancel_cast(session, hb::shared::net::notice_code::item_required, now);
				continue;
			}
			// Teleport's tile re-asked where the mana is paid (HB-0411): someone may have stepped onto it during the
			// wind-up. Un-released and held armed, nothing spent, as the release gate would have.
			if (spell->target_kind == static_cast<int>(hb::shared::game::spell_target::destination) &&
			    !destination_open(session, *spell, session.cast_tile_x, session.cast_tile_y))
			{
				log::debug("cast un-released: player {} - ({}, {}) is no longer a free tile for '{}'",
				           session.entity.id(), session.cast_tile_x, session.cast_tile_y, spell->spell_name);
				session.cast_released = false;
				send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
				continue;
			}
			session.cast_armed = false;
			session.cast_released = false;
			// Resolved at this poll, the moment spell_cast_resolved goes out: the hold's cast anchor (HB-0354).
			hold_movement_after(session, now);
			resolve_spell_cast(session, *spell, now);
		}
		// Then drain the scheduled beats (spells.md 4.4a), on the same poll so t = 0 beats land this pass.
		advance_pending_casts(now);
	}

	void world_runtime::advance_pending_casts(double now)
	{
		// A beat can start a cast of its own (a creature's death blast) whose scheduling calls back in. This pass
		// reaches that cast through its loop below, and only the outermost pass retires casts, so no cast it is
		// applying moves or goes (HB-0407).
		if (m_advancing_casts)
		{
			return;
		}
		m_advancing_casts = true;
		// Indexed, with the casts in a deque: a cast pushed mid-beat leaves the one being applied where it stands.
		for (std::size_t index = 0; index < m_pending_casts.size(); ++index)
		{
			pending_cast& pending = m_pending_casts[index];
			while (!pending.abandoned && pending.next < pending.applications.size())
			{
				const scheduled_application& application = pending.applications[pending.next];
				if (now < pending.started_at + application.offset_ms / units::milliseconds_per_second)
				{
					break; // sorted by offset, so the first one that is not due ends the drain
				}
				// A player caster is found by id per beat, never held: dead or warped, the beats land on the cast's
				// map; gone, the rest is abandoned, since a null caster cannot be branded for a kill. A creature's
				// cast has no session and lands whatever befalls its caster (a death blast, HB-0395).
				client_session* caster = nullptr;
				if (pending.kind == caster_kind::player)
				{
					caster = find_session(pending.caster_id);
					if (caster == nullptr)
					{
						pending.abandoned = true;
						break;
					}
				}
				apply_spell_beat(pending, application, caster, now);
				++pending.next;
			}
		}

		// The record, one line per retiring cast: sweep, off-map, cap truncation, and every victim's outcome.
		for (const pending_cast& pending : m_pending_casts)
		{
			if (!pending.abandoned && pending.next < pending.applications.size())
			{
				continue;
			}
			// Gain 2 (HB-0490): a completed player cast trains Magic; reaching a target +2, an empty tile +1. A fizzle,
			// no mana or out of range never made a pending cast, so it trains nothing.
			if (pending.kind == caster_kind::player && !pending.abandoned)
			{
				if (client_session* caster = find_session(pending.caster_id))
				{
					static_cast<void>(raise_mastery(*caster, mastery_for_gain(mastery_gain_type::magic_cast),
					                                pending.affected_target ? mastery_units_success
					                                                        : mastery_units_attempt));
				}
			}
			// Walk-outs: anchored at the resolve but never reached (4.4a), stated rather than inferred.
			std::string walked_out;
			for (const std::uint32_t anchored_id : pending.anchored)
			{
				if (pending.found.contains(anchored_id))
				{
					continue;
				}
				walked_out += walked_out.empty() ? std::format("{}", anchored_id) : std::format(",{}", anchored_id);
			}
			log::debug("spell resolve: caster {} '{}' cast {} {}{} | victims: {}{}{}", pending.caster_id,
			           pending.spell.spell_name, pending.cast_id, pending.schedule_note,
			           pending.abandoned
			               ? std::format(" | ABANDONED after {}/{} (caster gone)", pending.next,
			                             pending.applications.size())
			               : std::string(),
			           pending.victim_notes.empty() ? std::string("none") : pending.victim_notes,
			           pending.victim_notes_dropped > 0
			               ? std::format(" (+{} more not shown)", pending.victim_notes_dropped)
			               : std::string(),
			           walked_out.empty() ? std::string()
			                              : std::format(" | WALKED-OUT (anchored, never reached): {}", walked_out));
		}
		std::erase_if(m_pending_casts, [](const pending_cast& pending)
		              { return pending.abandoned || pending.next >= pending.applications.size(); });
		m_advancing_casts = false;
	}
} // namespace hb::server
