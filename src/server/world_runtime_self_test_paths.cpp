#include "world_runtime.h"

#include "shared/game/dialogue.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0629: the path wire, the creation set at a first entry and the path NPC's choice. Debug builds only. Members
// declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_path_choice_wire()
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr std::uint32_t guide_guid = 0x01020304;
		constexpr std::uint8_t mage_id = 3;
		constexpr std::size_t request_bytes = net::message_id_size + sizeof(std::uint32_t) + sizeof(std::uint8_t);
		constexpr std::uint16_t first_spell = 12;
		constexpr std::uint16_t second_spell = 340;
		constexpr std::size_t result_bytes = net::message_id_size + 3 * sizeof(std::uint8_t) + 2 * sizeof(std::uint16_t);
		constexpr std::uint32_t character = 0x00ABCDEF;
		constexpr std::size_t tail_bytes = sizeof(std::uint8_t) + sizeof(std::uint32_t);

		check(static_cast<std::uint16_t>(net::message_id::path_choice_request) == 0x021F &&
		          static_cast<std::uint16_t>(net::message_id::path_choice_result) == 0x0220 &&
		          static_cast<std::uint16_t>(net::cache_resource::archetypes) == 24 &&
		          !net::is_localized_cache_resource(net::cache_resource::archetypes) &&
		          static_cast<int>(hb::shared::game::offering_kind::path_choice) == 8,
		      "path wire: request 0x021F, result 0x0220, cache resource 24 (structure), offering kind 8");

		net::path_choice_request request;
		request.npc_guid = guide_guid;
		request.archetype_id = mage_id;
		const net::message request_wire = request.serialize();
		const std::optional<net::path_choice_request> request_back = net::path_choice_request::deserialize(request_wire);
		check(request_wire.payload.size() == request_bytes && request_back.has_value() &&
		          request_back->npc_guid == guide_guid && request_back->archetype_id == mage_id,
		      "path wire: the request round-trips as u32 npc_guid + u8 archetype_id (5 bytes)");

		net::path_choice_result result;
		result.result = net::path_choice_outcome::granted;
		result.archetype_id = mage_id;
		result.spell_ids = {first_spell, second_spell};
		const net::message result_wire = result.serialize();
		const std::optional<net::path_choice_result> result_back = net::path_choice_result::deserialize(result_wire);
		check(result_wire.payload.size() == result_bytes && result_back.has_value() &&
		          result_back->result == net::path_choice_outcome::granted && result_back->archetype_id == mage_id &&
		          result_back->spell_ids == result.spell_ids,
		      "path wire: the result round-trips as u8 result, u8 archetype, u8 count, count x u16 spell");

		net::world_enter_response enter;
		enter.result = net::world_enter_result::ok;
		enter.archetype_id = mage_id;
		enter.character_id = character;
		const net::message enter_wire = enter.serialize();
		net::world_enter_response without_tail = enter;
		without_tail.archetype_id = 0;
		without_tail.character_id = 0;
		const std::optional<net::world_enter_response> enter_back = net::world_enter_response::deserialize(enter_wire);
		check(enter_back.has_value() && enter_back->archetype_id == mage_id && enter_back->character_id == character,
		      "path wire: world_enter_response carries the archetype and character id as its trailing pair");
		// HB-0751 appended the holiday byte after the pair
		// HB-0752 then appended the fixed layout name after the holiday byte, and HB-0757 the u32 map id after that
		constexpr std::size_t holiday_tail_bytes = sizeof(std::uint8_t) + net::map_name_size + sizeof(std::uint32_t);
		check(enter_wire.payload.size() >= tail_bytes + holiday_tail_bytes &&
		          enter_wire.payload[enter_wire.payload.size() - tail_bytes - holiday_tail_bytes] == mage_id,
		      "path wire: the pair is the 5 bytes before the holiday byte (u8 archetype_id, then u32 character_id)");

		net::archetype_cache_row row;
		row.id = mage_id;
		row.internal_name = "mage";
		row.sort_order = 20;
		row.items = {{.item_id = 2, .count = 1, .is_equipped = 0}, {.item_id = 43, .count = 5, .is_equipped = 0}};
		row.spell_ids = {first_spell};
		net::archetype_cache_row creation;
		creation.id = 1;
		creation.internal_name = "all";
		creation.flags = net::archetype_flag_granted_at_creation;
		creation.items = {{.item_id = 36, .count = 1, .is_equipped = 1}};
		const std::vector<net::archetype_cache_row> rows = {creation, row};
		const std::vector<std::uint8_t> blob = net::serialize_archetypes_blob(rows);
		check(net::parse_archetypes_blob(blob) == rows && net::parse_archetypes_blob(blob).front().granted_at_creation(),
		      "path wire: the archetypes blob round-trips, flags included");
		std::vector<std::uint8_t> trailing = blob;
		trailing.push_back(0);
		check(net::parse_archetypes_blob(trailing).empty() &&
		          net::parse_archetypes_blob(std::span(blob).first(blob.size() - 1)).empty(),
		      "path wire: a short or trailing archetypes blob parses as nothing");
		return check.ok();
	}

	bool world_runtime::self_test_paths(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 2;
		constexpr std::uint32_t player_id = 0x7F000171;
		constexpr std::int64_t player_character = 9171;
		constexpr std::int64_t player_account = 9172;
		constexpr std::uint32_t guide_guid = creature_guid_base + 171;
		constexpr std::int64_t minted_row_id_floor = 471'000;
		constexpr int creature_id_scan_end = 1000; // past every authored creature id
		constexpr int lowest_intelligence = 1;     // below every spell's required_int

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "paths: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		const std::vector<net::archetype_cache_row> roster = sim.archetype_roster();
		const auto creation = std::ranges::find_if(roster, [](const net::archetype_cache_row& r) { return r.granted_at_creation(); });
		const auto traveler = std::ranges::find(roster, std::string("traveler"), &net::archetype_cache_row::internal_name);
		const auto mage = std::ranges::find(roster, std::string("mage"), &net::archetype_cache_row::internal_name);
		check(creation != roster.end() && traveler != roster.end() && mage != roster.end() && !creation->items.empty() &&
		          !mage->spell_ids.empty(),
		      std::format("paths: the archetypes cache holds the creation set, traveler and mage with spells ({} rows)",
		                  roster.size()));
		int guide_creature = 0;
		for (int id = 1; id < creature_id_scan_end && guide_creature == 0; ++id)
		{
			for (const npc_offering& offering : rig.dialogue.offerings_of(id))
			{
				guide_creature = offering.kind == static_cast<int>(game::offering_kind::path_choice) ? id : guide_creature;
			}
		}
		check(guide_creature != 0, std::format("paths: a creature carries the path_choice offering ({})", guide_creature));
		if (creation == roster.end() || traveler == roster.end() || mage == roster.end() || guide_creature == 0)
		{
			return check.ok();
		}

		sim.m_clients.reserve(1); // the session is held by reference below
		const game::tile_coord centre = field->centre;
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x,
		                                                    centre.y);
		player.account_id = player_account;
		const auto units_of = [&rig](std::string_view label)
		{
			std::vector<write_unit> found;
			for (const write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found.push_back(unit);
				}
			}
			return found;
		};
		const auto worn_count = [&player]
		{
			return std::ranges::count(player.inventory, location_equipped, &net::inventory_item::location);
		};

		// 1. The creation set at a first entry: the clothing worn, the rest in the bag, the flag in the same unit.
		sim.grant_creation_set(player);
		const std::vector<write_unit> creation_units = units_of(unit_starter_items);
		const bool flag_in_unit =
			creation_units.size() == 1 && creation_units.front().atomic &&
			std::ranges::any_of(creation_units.front().ops, [](const write_op& op)
			                    { return op.must_match && op.values.contains("starter_items_granted"); });
		const auto creation_worn = std::ranges::count_if(creation->items, [](const net::archetype_item_cache_row& item)
		                                                 { return item.is_equipped != 0; });
		check(player.starter_items_granted && flag_in_unit && worn_count() == creation_worn && !player.inventory.empty(),
		      std::format("paths: the creation set is granted in one atomic unit with the flag ({} worn of {} rows)",
		                  worn_count(), player.inventory.size()));

		// 2. Traveler is no server default: a character that never chose holds 0, and a choice of 0 is dropped.
		npc guide_row = self_test_creature(guide_guid, field->identity.id, centre.x + 1, centre.y);
		guide_row.creature_id = guide_creature;
		sim.add_npc(std::move(guide_row), 0.0);
		player.talk_npc_guid = guide_guid;
		std::size_t mark = player.conn.queued_bytes().size();
		net::path_choice_request request;
		request.npc_guid = guide_guid;
		request.archetype_id = 0;
		sim.handle_path_choice(player, request);
		check(player.archetype_id == 0 && self_test_queued_messages(player, mark).empty(),
		      "paths: no path is chosen by default; a choice of archetype 0 is dropped unanswered");
		request.archetype_id = creation->id;
		sim.handle_path_choice(player, request);
		check(player.archetype_id == 0 && self_test_queued_messages(player, mark).empty(),
		      "paths: the creation set is never a choice (dropped unanswered)");
		player.talk_npc_guid = 0;
		request.archetype_id = traveler->id;
		sim.handle_path_choice(player, request);
		check(player.archetype_id == 0 && self_test_queued_messages(player, mark).empty(),
		      "paths: a choice with no open conversation is dropped unanswered");

		// 3. The choice: a low-INT mage still gets every listed spell; the items go to the bag, none worn.
		player.talk_npc_guid = guide_guid;
		player.stats.intelligence = lowest_intelligence;
		const auto worn_before = worn_count();
		const std::size_t rows_before = player.inventory.size();
		request.archetype_id = mage->id;
		mark = player.conn.queued_bytes().size();
		sim.handle_path_choice(player, request);
		std::optional<net::path_choice_result> granted;
		bool learned_sent = false;
		bool snapshot_first = false;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			const auto id = net::peek_message_id(sent);
			snapshot_first = snapshot_first || (id == net::message_id::inventory_update && !granted.has_value());
			learned_sent = learned_sent || id == net::message_id::spell_learned;
			if (id == net::message_id::path_choice_result)
			{
				granted = net::path_choice_result::deserialize(sent);
			}
		}
		std::vector<std::uint16_t> granted_spells = granted.has_value() ? granted->spell_ids : std::vector<std::uint16_t>{};
		std::ranges::sort(granted_spells);
		check(granted.has_value() && granted->result == net::path_choice_outcome::granted &&
		          granted->archetype_id == mage->id && player.archetype_id == mage->id,
		      "paths: a valid choice is granted and the session holds the path");
		check(granted_spells == mage->spell_ids &&
		          std::ranges::all_of(mage->spell_ids, [&](std::uint16_t id) { return sim.knows_spell(player, id); }),
		      std::format("paths: INT {} still learns every listed spell ({} of {})", lowest_intelligence,
		                  granted_spells.size(), mage->spell_ids.size()));
		check(!learned_sent && snapshot_first, "paths: no spell_learned; the inventory snapshot comes before the result");
		check(worn_count() == worn_before && player.inventory.size() > rows_before,
		      std::format("paths: path items go to the bag only ({} new row(s), worn unchanged at {})",
		                  player.inventory.size() - rows_before, worn_count()));
		const std::vector<write_unit> path_units = units_of(unit_path_choice);
		check(path_units.size() == 1 && path_units.front().atomic && static_cast<bool>(path_units.front().on_refused) &&
		          std::ranges::any_of(path_units.front().ops, [](const write_op& op)
		                              { return op.must_match && op.values.contains("archetype_id"); }),
		      "paths: one atomic unit writes the archetype (must match) with the items and spells");

		// 4. A second confirm is refused, and grants nothing.
		const std::size_t rows_after = player.inventory.size();
		mark = player.conn.queued_bytes().size();
		request.archetype_id = traveler->id;
		sim.handle_path_choice(player, request);
		std::optional<net::path_choice_result> second;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			if (net::peek_message_id(sent) == net::message_id::path_choice_result)
			{
				second = net::path_choice_result::deserialize(sent);
			}
		}
		check(second.has_value() && second->result == net::path_choice_outcome::already_chosen &&
		          second->archetype_id == mage->id && player.inventory.size() == rows_after &&
		          units_of(unit_path_choice).size() == 1,
		      "paths: a second confirm answers already_chosen with the held path and grants nothing");

		// 5. The bag-only rule holds even for a path row marked is_equipped.
		net::archetype_cache_row marked = *traveler;
		for (net::archetype_item_cache_row& item : marked.items)
		{
			item.is_equipped = 1;
		}
		std::vector<starter_item_plan> plan;
		check(sim.plan_starter_items(player, marked, false, plan) &&
		          std::ranges::none_of(plan, [](const starter_item_plan& item) { return item.wear; }),
		      "paths: a path plan never wears an item, is_equipped or not");

		// 5b. Until the unit completes nothing may leave the character: a drop of a granted row is refused.
		const std::uint64_t granted_row_id = player.inventory.back().id;
		mark = player.conn.queued_bytes().size();
		net::drop_item_request drop;
		drop.row_id = granted_row_id;
		sim.handle_drop(player, drop);
		const bool drop_refused =
			player.starter_grants_pending == 2 && std::ranges::any_of(player.inventory, [granted_row_id](const net::inventory_item& owned)
			                                                    { return owned.id == granted_row_id; }) &&
			std::ranges::any_of(self_test_queued_messages(player, mark), [](const net::message& sent)
			                    { return net::peek_message_id(sent) == net::message_id::inventory_update; });
		check(drop_refused, "paths: a drop while two grants are pending is refused, the item kept and the bag re-sent");
		sim.settle_starter_grant(player_character); // the creation grant lands; the path grant is still in flight
		check(player.starter_grants_pending == 1 && !items_may_leave(player, "self-test"),
		      "paths: one grant settled of two keeps the items locked");

		// 6. A refused path unit is taken back out of the session.
		const std::vector<std::uint64_t> held_before_revert = [&player]
		{
			std::vector<std::uint64_t> row_ids;
			for (const net::inventory_item& owned : player.inventory)
			{
				row_ids.push_back(owned.id);
			}
			return row_ids;
		}();
		if (!path_units.empty() && path_units.front().on_refused)
		{
			path_units.front().on_refused();
		}
		const bool locked_until_settle = player.starter_grants_pending == 1;
		sim.settle_starter_grant(player_character); // the settle queued behind the refused unit
		sim.settle_starter_grant(player_character); // a stray settle never takes the count below 0
		check(player.archetype_id == 0 && player.inventory.size() == rows_before && locked_until_settle &&
		          player.starter_grants_pending == 0 &&
		          std::ranges::none_of(mage->spell_ids, [&](std::uint16_t id) { return sim.knows_spell(player, id); }) &&
		          held_before_revert.size() == rows_after,
		      "paths: a refused unit gives back the path, the items and the spells, and lifts the item lock");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
