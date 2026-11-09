#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_character.h"
#include "persistence_player.h"
#include "persistence_social.h"

#include "shared/db/connection.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// HB-0563: friends and ignores - the six wire messages, the add refusals, remove, visibility per field, the presence
// push and ignore filtering. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_social(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::size_t sessions = 4;
		constexpr std::uint32_t alice_object = 9201;
		constexpr std::uint32_t bob_object = 9202;
		constexpr std::uint32_t carl_object = 9203;
		constexpr std::uint32_t tom_object = 9204;
		constexpr std::int64_t alice_character = 9201;
		constexpr std::int64_t bob_character = 9202;
		constexpr std::int64_t carl_character = 9203;
		constexpr std::int64_t tom_character = 9204;
		constexpr std::int64_t filler_character_base = self_test_ids::social_filler_character_base; // ids no session holds, to fill a list to its cap
		constexpr std::uint16_t bob_level = 37;
		constexpr std::uint16_t bob_next_level = 38;
		constexpr std::int64_t stored_out_of_range = 7;
		constexpr std::uint8_t unknown_field = 2;
		constexpr std::uint8_t unknown_value = 3;
		constexpr std::uint8_t unknown_kind = 2;
		constexpr double later_seconds = 100.0;

		// --- the wire ---
		check(static_cast<int>(net::message_id::social_list) == 0x020F &&
		          static_cast<int>(net::message_id::social_add_request) == 0x0210 &&
		          static_cast<int>(net::message_id::social_remove_request) == 0x0211 &&
		          static_cast<int>(net::message_id::social_result) == 0x0212 &&
		          static_cast<int>(net::message_id::friend_presence) == 0x0213 &&
		          static_cast<int>(net::message_id::social_visibility_set) == 0x0214,
		      "social wire: ids 0x020F..0x0214 follow the whisper block");
		net::social_list list;
		list.visibility = {net::social_visibility::hidden, net::social_visibility::anyone};
		list.friends = {{"Bob", 1, bob_level, "aresdencity"}, {"Dan", 0, net::social_hidden_level, ""}};
		list.ignores = {"Carl"};
		const net::message list_wire = list.serialize();
		const std::optional<net::social_list> list_back = net::social_list::deserialize(list_wire);
		constexpr std::size_t count_bytes = 3; // field count, friend count, ignore count
		check(list_back.has_value() && list_back->visibility == list.visibility && list_back->friends == list.friends &&
		          list_back->ignores == list.ignores &&
		          list_wire.payload.size() == net::message_id_size + count_bytes + net::social_visibility_field_count +
		                                          2 * net::friend_presence_entry_wire_size + net::character_name_size,
		      "social wire: social_list round-trips the visibility, the friends (45 bytes each) and the ignores");
		net::message list_trailing = list_wire;
		list_trailing.payload.push_back(0);
		net::message list_bad_fields = list_wire;
		list_bad_fields.payload[net::message_id_size] = static_cast<std::uint8_t>(net::social_visibility_field_count + 1);
		net::message list_bad_value = list_wire;
		list_bad_value.payload[net::message_id_size + 1] = unknown_value;
		net::message list_over_cap = list_wire;
		list_over_cap.payload[net::message_id_size + 1 + net::social_visibility_field_count] =
			static_cast<std::uint8_t>(net::max_social_friends + 1);
		check(!net::social_list::deserialize(list_trailing).has_value() &&
		          !net::social_list::deserialize(list_bad_fields).has_value() &&
		          !net::social_list::deserialize(list_bad_value).has_value() &&
		          !net::social_list::deserialize(list_over_cap).has_value(),
		      "social wire: social_list refuses trailing bytes, a wrong field count, a bad visibility or 51 friends");
		net::social_add_request add_wire;
		add_wire.kind = net::social_kind::ignores;
		add_wire.name = "Carl";
		const std::optional<net::social_add_request> add_back = net::social_add_request::deserialize(add_wire.serialize());
		net::message add_bad_kind = add_wire.serialize();
		add_bad_kind.payload[net::message_id_size] = unknown_kind;
		net::social_remove_request remove_wire;
		remove_wire.kind = net::social_kind::friends;
		remove_wire.name = "Bob";
		const std::optional<net::social_remove_request> remove_back =
			net::social_remove_request::deserialize(remove_wire.serialize());
		check(add_back.has_value() && add_back->kind == net::social_kind::ignores && add_back->name == "Carl" &&
		          add_wire.serialize().payload.size() == net::message_id_size + 1 + net::character_name_size &&
		          !net::social_add_request::deserialize(add_bad_kind).has_value() && remove_back.has_value() &&
		          remove_back->kind == net::social_kind::friends && remove_back->name == "Bob",
		      "social wire: add and remove carry a kind and a fixed name, and refuse an unknown kind");
		net::social_result result_wire;
		result_wire.kind = net::social_kind::ignores;
		result_wire.operation = net::social_operation::remove;
		result_wire.reason = net::social_reason::not_listed;
		result_wire.name = "Ghost";
		const std::optional<net::social_result> result_back = net::social_result::deserialize(result_wire.serialize());
		check(result_back.has_value() && result_back->kind == net::social_kind::ignores &&
		          result_back->operation == net::social_operation::remove &&
		          result_back->reason == net::social_reason::not_listed && result_back->name == "Ghost",
		      "social wire: social_result round-trips kind, operation, reason and name");
		net::friend_presence presence_wire;
		presence_wire.entries = {{"Bob", 1, bob_level, "elvinecity"}};
		const std::optional<net::friend_presence> presence_back =
			net::friend_presence::deserialize(presence_wire.serialize());
		net::message presence_over_cap = presence_wire.serialize();
		presence_over_cap.payload[net::message_id_size] = static_cast<std::uint8_t>(net::max_social_friends + 1);
		net::social_visibility_set set_wire;
		set_wire.field = static_cast<std::uint8_t>(net::social_visibility_field::map);
		set_wire.value = static_cast<std::uint8_t>(net::social_visibility::hidden);
		const std::optional<net::social_visibility_set> set_back =
			net::social_visibility_set::deserialize(set_wire.serialize());
		check(presence_back.has_value() && presence_back->entries == presence_wire.entries &&
		          !net::friend_presence::deserialize(presence_over_cap).has_value() && set_back.has_value() &&
		          set_back->field == set_wire.field && set_back->value == set_wire.value,
		      "social wire: friend_presence round-trips and refuses 51 entries; social_visibility_set is field + value");

		// --- the rig ---
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "social: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(sessions);
		client_session& alice = sim.self_test_enter_player(alice_object, alice_character, field->identity,
		                                                   field->centre.x, field->centre.y);
		client_session& bob = sim.self_test_enter_player(bob_object, bob_character, field->identity, field->centre.x + 1,
		                                                 field->centre.y);
		client_session& carl = sim.self_test_enter_player(carl_object, carl_character, field->identity,
		                                                  field->centre.x, field->centre.y + 1);
		client_session& tom = sim.self_test_enter_player(tom_object, tom_character, field->identity, field->centre.x + 1,
		                                                 field->centre.y + 1);
		alice.name = "Alice";
		bob.name = "Bob";
		carl.name = "Carl";
		tom.name = "Tom";
		alice.entity.set_faction(game::faction::aresden);
		bob.entity.set_faction(game::faction::aresden);
		carl.entity.set_faction(game::faction::elvine);
		tom.entity.set_faction(game::faction::traveler);
		bob.stats.level = bob_level;
		const auto mark_of = [](const client_session& session) { return session.conn.queued_bytes().size(); };
		const auto received = [](const client_session& session, std::size_t mark, net::message_id id)
		{
			std::vector<net::message> found;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (net::peek_message_id(sent) == id)
				{
					found.push_back(sent);
				}
			}
			return found;
		};
		const auto last_result = [&received](const client_session& session, std::size_t mark)
		{
			const std::vector<net::message> found = received(session, mark, net::message_id::social_result);
			return found.empty() ? std::nullopt : net::social_result::deserialize(found.back());
		};
		const auto last_list = [&received](const client_session& session, std::size_t mark)
		{
			const std::vector<net::message> found = received(session, mark, net::message_id::social_list);
			return found.empty() ? std::nullopt : net::social_list::deserialize(found.back());
		};
		const auto social_units = [&rig](std::string_view label)
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		double now = 1.0;
		// Every request below waits long enough for the social bucket to refill.
		const auto ask_add = [&](client_session& who, net::social_kind kind, const std::string& name)
		{
			now += later_seconds;
			const std::size_t mark = mark_of(who);
			net::social_add_request request;
			request.kind = kind;
			request.name = name;
			sim.handle_social_add(who, request, now);
			const std::optional<net::social_result> answer = last_result(who, mark);
			return answer.has_value() ? std::optional<net::social_reason>(answer->reason) : std::nullopt;
		};
		const auto ask_remove = [&](client_session& who, net::social_kind kind, const std::string& name)
		{
			now += later_seconds;
			const std::size_t mark = mark_of(who);
			net::social_remove_request request;
			request.kind = kind;
			request.name = name;
			sim.handle_social_remove(who, request, now);
			const std::optional<net::social_result> answer = last_result(who, mark);
			return answer.has_value() ? std::optional<net::social_reason>(answer->reason) : std::nullopt;
		};

		// --- adding ---
		std::size_t alice_mark = mark_of(alice);
		const std::size_t adds_before = social_units(unit_social_add).size();
		check(ask_add(alice, net::social_kind::friends, "bOB") == net::social_reason::ok && alice.friends.size() == 1 &&
		          alice.friends.front().character_id == bob_character && alice.friends.front().shown.name == "Bob",
		      "social add: an online same-faction name in any case is listed with its own spelling");
		const std::vector<write_unit> adds = social_units(unit_social_add);
		const bool one_add = adds.size() == adds_before + 1 && adds.back().ops.size() == 1;
		const write_op* add_op = one_add ? &adds.back().ops.front() : nullptr;
		check(add_op != nullptr && add_op->kind == write_kind::insert && add_op->table == character_friends_table &&
		          add_op->values.contains("added_at") && add_op->values.at("other_character_id") == hb::shared::db::value{bob_character},
		      "social add: one insert of (character_id, other_character_id, added_at) into character_friends");
		const std::optional<net::social_list> after_add = last_list(alice, alice_mark);
		check(after_add.has_value() && after_add->friends.size() == 1 && after_add->friends.front().name == "Bob" &&
		          after_add->friends.front().online == 1,
		      "social add: an ok add is followed by the full list, the friend online");
		check(ask_add(alice, net::social_kind::friends, "Bob") == net::social_reason::already_listed &&
		          ask_add(alice, net::social_kind::friends, "ALICE") == net::social_reason::self &&
		          ask_add(alice, net::social_kind::friends, "Carl") == net::social_reason::other_faction &&
		          ask_add(alice, net::social_kind::friends, "no one!") == net::social_reason::no_such_character &&
		          alice.friends.size() == 1,
		      "social add: already listed, self, another faction and an impossible name are refused, nothing listed");
		check(ask_add(tom, net::social_kind::friends, "Alice") == net::social_reason::traveler && tom.friends.empty() &&
		          ask_add(tom, net::social_kind::ignores, "Carl") == net::social_reason::ok && tom.ignores.size() == 1 &&
		          ask_add(alice, net::social_kind::ignores, "Carl") == net::social_reason::ok,
		      "social add: a traveler has no friends but may ignore, and anyone may ignore another faction");
		check(ask_add(alice, net::social_kind::ignores, "carl") == net::social_reason::already_listed &&
		          ask_add(alice, net::social_kind::ignores, "Alice") == net::social_reason::self,
		      "social add: ignoring twice or ignoring yourself is refused");

		// --- the caps ---
		while (alice.friends.size() < net::max_social_friends)
		{
			social_friend filler;
			filler.character_id = filler_character_base + static_cast<std::int64_t>(alice.friends.size());
			filler.shown.name = "Filler";
			alice.friends.push_back(filler);
		}
		while (alice.ignores.size() < net::max_social_ignores)
		{
			alice.ignores.push_back(
				social_ignore{filler_character_base + static_cast<std::int64_t>(alice.ignores.size()), "Filler"});
		}
		check(ask_remove(alice, net::social_kind::friends, "Bob") == net::social_reason::ok &&
		          alice.friends.size() == net::max_social_friends - 1,
		      "social remove: a listed friend is removed by name");
		alice.friends.push_back(social_friend{filler_character_base - 1, {"Filler"}});
		check(ask_add(alice, net::social_kind::friends, "Bob") == net::social_reason::list_full &&
		          ask_add(alice, net::social_kind::ignores, "Bob") == net::social_reason::list_full &&
		          alice.friends.size() == net::max_social_friends && alice.ignores.size() == net::max_social_ignores,
		      "social caps: a 51st friend or a 51st ignore is list_full");
		alice.friends.clear();
		alice.ignores.clear();
		tom.ignores.clear();

		// --- removing ---
		const std::size_t removes_before = social_units(unit_social_remove).size();
		check(ask_add(alice, net::social_kind::ignores, "Bob") == net::social_reason::ok &&
		          ask_remove(alice, net::social_kind::ignores, "Ghost") == net::social_reason::not_listed &&
		          ask_remove(alice, net::social_kind::friends, "Bob") == net::social_reason::not_listed &&
		          ask_remove(alice, net::social_kind::ignores, "BOB") == net::social_reason::ok && alice.ignores.empty(),
		      "social remove: a name not on that list is not_listed; a listed one goes, matched in any case");
		const std::vector<write_unit> removes = social_units(unit_social_remove);
		check(removes.size() == removes_before + 1 && removes.back().ops.size() == 1 &&
		          removes.back().ops.front().kind == write_kind::remove &&
		          removes.back().ops.front().table == character_ignores_table,
		      "social remove: one delete by key from character_ignores");

		// --- the preload ---
		stored_character preloaded;
		preloaded.friends = {{alice_character, "Alice"}};
		preloaded.ignores = {{carl_character, "Carl"}};
		preloaded.row.level_visibility = stored_out_of_range;
		preloaded.row.map_visibility = static_cast<std::int64_t>(net::social_visibility::anyone);
		sim.load_social(tom, preloaded);
		check(tom.friends.empty() && tom.ignores.size() == 1 && tom.ignores.front().name == "Carl" &&
		          tom.social_visibility[0] == net::social_visibility_default &&
		          tom.social_visibility[1] == net::social_visibility::anyone,
		      "social load: a traveler holds no friends but keeps its ignores; a stored value outside 0..2 is the default");
		tom.ignores.clear();

		// --- visibility, per field ---
		ask_add(alice, net::social_kind::friends, "Bob");
		const auto seen = [&]() { return sim.presence_seen_by(alice, &bob, "Bob"); };
		const auto set_visibility = [&](client_session& who, std::uint8_t field_value, std::uint8_t value)
		{
			now += later_seconds;
			const std::size_t mark = mark_of(who);
			net::social_visibility_set request;
			request.field = field_value;
			request.value = value;
			sim.handle_social_visibility_set(who, request, now);
			const std::optional<net::social_result> answer = last_result(who, mark);
			return answer.has_value() ? std::optional<net::social_reason>(answer->reason) : std::nullopt;
		};
		constexpr auto level_field = static_cast<std::uint8_t>(net::social_visibility_field::level);
		constexpr auto map_field = static_cast<std::uint8_t>(net::social_visibility_field::map);
		constexpr auto hidden = static_cast<std::uint8_t>(net::social_visibility::hidden);
		constexpr auto added = static_cast<std::uint8_t>(net::social_visibility::added);
		constexpr auto anyone = static_cast<std::uint8_t>(net::social_visibility::anyone);
		const std::string bob_map(sim.m_maps.label_of(bob.map_id));
		check(set_visibility(bob, level_field, added) == net::social_reason::ok &&
		          set_visibility(bob, map_field, added) == net::social_reason::ok && seen().online == 1 &&
		          seen().level == net::social_hidden_level && seen().map_name.empty(),
		      "social visibility: added-only fields stay withheld from a viewer the subject has not added");
		ask_add(bob, net::social_kind::friends, "Alice");
		check(seen().level == bob_level && seen().map_name == bob_map,
		      "social visibility: once the subject adds the viewer back, added-only fields show");
		check(set_visibility(bob, level_field, hidden) == net::social_reason::ok && seen().level == net::social_hidden_level &&
		          seen().map_name == bob_map,
		      "social visibility: level hidden withholds the level alone; the map follows its own setting");
		ask_remove(bob, net::social_kind::friends, "Alice");
		check(set_visibility(bob, level_field, anyone) == net::social_reason::ok && seen().level == bob_level &&
		          seen().map_name.empty(),
		      "social visibility: anyone shows the level to a same-faction lister; the added-only map stays withheld");
		const std::size_t visibility_units = social_units(unit_social_visibility).size();
		check(set_visibility(bob, unknown_field, hidden) == net::social_reason::bad_value &&
		          set_visibility(bob, map_field, unknown_value) == net::social_reason::bad_value &&
		          social_units(unit_social_visibility).size() == visibility_units,
		      "social visibility: an unknown field or value is bad_value and writes nothing");
		const std::vector<write_unit> visibility_writes = social_units(unit_social_visibility);
		const write_op* visibility_op = visibility_writes.empty() || visibility_writes.back().ops.empty()
		                                    ? nullptr
		                                    : &visibility_writes.back().ops.front();
		check(visibility_op != nullptr && visibility_op->table == characters_table &&
		          visibility_op->values.contains(std::string(level_visibility_column)),
		      "social visibility: a change updates its characters column");
		const std::size_t bob_mark = mark_of(bob);
		sim.send_social_list(bob);
		const std::optional<net::social_list> bob_list = last_list(bob, bob_mark);
		check(bob_list.has_value() && bob_list->visibility[level_field] == net::social_visibility::anyone &&
		          bob_list->visibility[map_field] == net::social_visibility::added,
		      "social visibility: the owner's list carries its value per field");

		// --- the presence push ---
		sim.update_friend_presence(); // settle every earlier mark
		alice_mark = mark_of(alice);
		sim.update_friend_presence();
		check(received(alice, alice_mark, net::message_id::friend_presence).empty(),
		      "social presence: nothing changed, nothing is pushed");
		bob.stats.level = bob_next_level;
		sim.update_friend_presence();
		const std::vector<net::message> levelled = received(alice, alice_mark, net::message_id::friend_presence);
		const std::optional<net::friend_presence> level_push =
			levelled.size() == 1 ? net::friend_presence::deserialize(levelled[0]) : std::nullopt;
		check(level_push.has_value() && level_push->entries.size() == 1 && level_push->entries[0].name == "Bob" &&
		          level_push->entries[0].level == bob_next_level,
		      "social presence: a friend's level-up is pushed once, bundled");
		alice_mark = mark_of(alice);
		bob.entered = false;
		sim.announce_social_leave(bob);
		sim.update_friend_presence();
		bob.entered = true;
		const std::vector<net::message> left = received(alice, alice_mark, net::message_id::friend_presence);
		const std::optional<net::friend_presence> leave_push =
			left.size() == 1 ? net::friend_presence::deserialize(left[0]) : std::nullopt;
		check(leave_push.has_value() && leave_push->entries.size() == 1 && leave_push->entries[0].online == 0 &&
		          leave_push->entries[0].level == net::social_hidden_level && leave_push->entries[0].map_name.empty(),
		      "social presence: a friend leaving is pushed as the offline form");
		sim.mark_social_dirty(bob_character);
		sim.update_friend_presence();

		// --- ignore filtering ---
		// control first: Bob hears Alice say and faction while nobody ignores anybody
		bob.known_ids.push_back(alice.entity.id());
		const auto hears = [&](net::chat_channel channel)
		{
			now += later_seconds;
			const std::size_t mark = mark_of(bob);
			net::chat_send_request spoken;
			spoken.channel = channel;
			spoken.text = "hello";
			sim.handle_chat(alice, spoken, now);
			return !received(bob, mark, net::message_id::chat_message).empty();
		};
		const auto whispered = [&]()
		{
			now += later_seconds;
			const std::size_t mark = mark_of(bob);
			net::whisper_send_request whisper;
			whisper.target_name = "Bob";
			whisper.text = "psst";
			sim.handle_whisper(alice, whisper, now);
			return !received(bob, mark, net::message_id::whisper_message).empty();
		};
		const auto presence_online = [&]()
		{
			now += later_seconds;
			const std::size_t mark = mark_of(alice);
			net::whisper_presence_query query;
			query.names = {"Bob"};
			sim.handle_whisper_presence_query(alice, query, now);
			const std::vector<net::message> found = received(alice, mark, net::message_id::whisper_presence);
			const std::optional<net::whisper_presence> answer =
				found.size() == 1 ? net::whisper_presence::deserialize(found[0]) : std::nullopt;
			return answer.has_value() && answer->entries.size() == 1 && answer->entries[0].online == 1;
		};
		check(hears(net::chat_channel::say) && hears(net::chat_channel::faction) && whispered() && presence_online() &&
		          sim.presence_seen_by(alice, &bob, "Bob").online == 1,
		      "social ignore: control - with no ignore, say, faction, whisper and presence all reach");
		ask_add(bob, net::social_kind::ignores, "Alice");
		alice_mark = mark_of(alice);
		sim.update_friend_presence();
		const std::vector<net::message> hidden_push = received(alice, alice_mark, net::message_id::friend_presence);
		const std::optional<net::friend_presence> ignore_push =
			hidden_push.size() == 1 ? net::friend_presence::deserialize(hidden_push[0]) : std::nullopt;
		check(ignore_push.has_value() && ignore_push->entries.size() == 1 && ignore_push->entries[0].online == 0,
		      "social ignore: the ignored lister is pushed the ignorer as offline");
		const std::size_t alice_echo_mark = mark_of(alice);
		check(!hears(net::chat_channel::say) && !hears(net::chat_channel::faction) && !whispered() &&
		          received(alice, alice_echo_mark, net::message_id::whisper_message).empty() && !presence_online() &&
		          sim.presence_seen_by(alice, &bob, "Bob") == net::friend_presence_entry{"Bob"},
		      "social ignore: say, faction and whisper never reach the ignorer, and presence reads offline");
		alice.gm_mode = true;
		check(hears(net::chat_channel::say) && hears(net::chat_channel::faction) && whispered() && !presence_online() &&
		          sim.presence_seen_by(alice, &bob, "Bob").online == 0,
		      "social ignore: a sender in GM mode reaches the ignorer on say, faction and whisper; presence stays offline");
		alice.gm_mode = false;
		check(!hears(net::chat_channel::say) && !hears(net::chat_channel::faction) && !whispered(),
		      "social ignore: with GM mode off the same sender is filtered again");

		// --- an online ignorer answers like an offline name (the lookup, never the same tick) ---
		ask_remove(alice, net::social_kind::friends, "Bob");
		now += later_seconds;
		alice_mark = mark_of(alice);
		net::social_add_request add_ignorer;
		add_ignorer.kind = net::social_kind::friends;
		add_ignorer.name = "Bob";
		sim.handle_social_add(alice, add_ignorer, now);
		check(received(alice, alice_mark, net::message_id::social_result).empty() && alice.friends.empty(),
		      "social add: an online target who ignores the adder is not answered at once but looked up like an offline "
		      "name");

		// --- the lookup's completion ---
		const auto finish = [&](const social_lookup_result& found, net::social_kind kind)
		{
			const std::size_t mark = mark_of(alice);
			sim.finish_social_lookup(alice_character, kind, "Someone", found);
			const std::optional<net::social_result> answer = last_result(alice, mark);
			return answer.has_value() ? std::optional<net::social_reason>(answer->reason) : std::nullopt;
		};
		constexpr std::int64_t offline_character = filler_character_base - 2;
		const auto aresden_side = static_cast<std::uint8_t>(game::faction::aresden);
		const auto elvine_side = static_cast<std::uint8_t>(game::faction::elvine);
		check(finish(social_lookup_result{true, std::nullopt, "", 0}, net::social_kind::friends) ==
		              net::social_reason::try_again &&
		          finish(social_lookup_result{false, std::nullopt, "", 0}, net::social_kind::friends) ==
		              net::social_reason::no_such_character &&
		          finish(social_lookup_result{false, offline_character, "Elvy", elvine_side}, net::social_kind::friends) ==
		              net::social_reason::other_faction &&
		          alice.friends.empty(),
		      "social lookup: a failed read is try_again, no row is no_such_character, an offline elvine is other_faction");
		const social_lookup_result offline_ally{false, offline_character, "Ally", aresden_side};
		check(finish(offline_ally, net::social_kind::friends) == net::social_reason::ok && alice.friends.size() == 1 &&
		          alice.friends.front().shown.name == "Ally" && alice.friends.front().shown.online == 0 &&
		          finish(offline_ally, net::social_kind::friends) == net::social_reason::already_listed &&
		          alice.friends.size() == 1,
		      "social lookup: an offline same-faction name is added offline; a duplicated completion is already_listed");
		while (alice.ignores.size() < net::max_social_ignores)
		{
			alice.ignores.push_back(
				social_ignore{filler_character_base + static_cast<std::int64_t>(alice.ignores.size()), "Filler"});
		}
		check(finish(social_lookup_result{false, carl_character, "Carl", elvine_side}, net::social_kind::ignores) ==
		          net::social_reason::list_full,
		      "social lookup: a completion landing on a full list is list_full");
		alice.ignores.clear();
		const std::size_t gone_mark = mark_of(alice);
		alice.entered = false;
		sim.finish_social_lookup(alice_character, net::social_kind::friends, "Someone", offline_ally);
		alice.entered = true;
		check(mark_of(alice) == gone_mark, "social lookup: an adder who left is answered nothing");

		// --- a refused insert reverts the entry ---
		alice_mark = mark_of(alice);
		sim.revert_social_entry(alice_character, net::social_kind::friends, offline_character);
		const std::optional<net::social_list> reverted = last_list(alice, alice_mark);
		check(alice.friends.empty() && reverted.has_value() && reverted->friends.empty(),
		      "social add: an insert the database refused takes the entry out again and re-sends the list");
		const std::vector<write_unit> atomic_adds = social_units(unit_social_add);
		check(!atomic_adds.empty() && atomic_adds.back().atomic && static_cast<bool>(atomic_adds.back().on_refused),
		      "social add: the insert unit is atomic with a refusal completion");

		// --- visibility changes dropped by the bucket snap the client back once, at the next tick ---
		constexpr int dropped_requests = 10;
		now += later_seconds;
		sim.update_friend_presence(); // settle every earlier mark
		for (int ask = 0; ask < social_request_burst; ++ask)
		{
			net::social_visibility_set request;
			request.field = level_field;
			request.value = hidden;
			sim.handle_social_visibility_set(alice, request, now);
		}
		const std::size_t dropped_mark = mark_of(alice);
		for (int ask = 0; ask < dropped_requests; ++ask)
		{
			net::social_visibility_set request;
			request.field = level_field;
			request.value = anyone;
			sim.handle_social_visibility_set(alice, request, now);
		}
		const bool silent_while_dropped = mark_of(alice) == dropped_mark;
		sim.update_friend_presence();
		const std::vector<net::message> snapped = received(alice, dropped_mark, net::message_id::social_list);
		const std::optional<net::social_list> truth =
			snapped.size() == 1 ? net::social_list::deserialize(snapped[0]) : std::nullopt;
		check(silent_while_dropped && received(alice, dropped_mark, net::message_id::social_result).empty() &&
		          truth.has_value() && truth->visibility[level_field] == net::social_visibility::hidden &&
		          !alice.social_list_owed,
		      "social visibility: ten changes past the bucket in one tick earn one list at the tick, the stored value");

		// --- stricter wire ---
		net::message add_trailing = add_wire.serialize();
		add_trailing.payload.push_back(0);
		net::message result_trailing = result_wire.serialize();
		result_trailing.payload.push_back(0);
		net::message result_new_reason = result_wire.serialize();
		constexpr std::size_t result_reason_offset = net::message_id_size + 2;
		constexpr std::uint8_t past_last_reason = static_cast<std::uint8_t>(net::social_reason::try_again) + 1;
		result_new_reason.payload[result_reason_offset] = past_last_reason;
		net::message result_bad_operation = result_wire.serialize();
		constexpr std::size_t result_operation_offset = net::message_id_size + 1;
		constexpr std::uint8_t past_last_operation = static_cast<std::uint8_t>(net::social_operation::set_visibility) + 1;
		result_bad_operation.payload[result_operation_offset] = past_last_operation;
		const std::optional<net::social_result> newer_reason = net::social_result::deserialize(result_new_reason);
		net::message presence_empty = presence_wire.serialize();
		presence_empty.payload.resize(net::message_id_size);
		presence_empty.payload.push_back(0);
		net::message set_trailing = set_wire.serialize();
		set_trailing.payload.push_back(0);
		check(!net::social_add_request::deserialize(add_trailing).has_value() &&
		          !net::social_result::deserialize(result_trailing).has_value() &&
		          !net::social_result::deserialize(result_bad_operation).has_value() && newer_reason.has_value() &&
		          static_cast<std::uint8_t>(newer_reason->reason) == past_last_reason &&
		          !net::friend_presence::deserialize(presence_empty).has_value() &&
		          !net::social_visibility_set::deserialize(set_trailing).has_value(),
		      "social wire: trailing bytes, an unknown operation and an empty presence push are refused; a newer reason "
		      "passes for the client's fallback");
		return check.ok() && self_test_social_load();
	}

	bool world_runtime::self_test_social_load()
	{
		using hb::shared::db::schema_kind;
		hb::shared::util::self_test_checks check;
		constexpr std::int64_t holder_character = 9301;
		constexpr std::int64_t holder_account = 9301;
		constexpr std::int64_t ann_character = 9302;
		constexpr std::int64_t ben_character = 9303;
		constexpr std::int64_t cid_character = 9304;
		constexpr std::int64_t gone_character = 9399; // listed, but its characters row is gone
		const auto character_row = [](std::int64_t character_id, std::int64_t account_id, const std::string& name)
		{
			hb::shared::db::fields values;
			for (const char* column :
			     {"sex", "skin", "hair_style", "hair_color", "underwear_color", "strength", "vitality", "dexterity",
			      "intelligence", "magic", "spirit", "agility", "unspent_stat_points", "level", "hunger", "faction",
			      "engagement", "criminal_count", "critical_strikes", "experience", "level_visibility", "map_visibility"})
			{
				values[column] = std::int64_t{0};
			}
			values["id"] = character_id;
			values["account_id"] = account_id;
			values["starter_items_granted"] = std::int64_t{1}; // HB-0629: an existing character
			values["name"] = name;
			return write_op{write_kind::insert, schema_kind::player, std::string(characters_table), std::move(values),
			                {{"id", character_id}}};
		};
		const auto listed_row = [](std::string_view table, std::int64_t other)
		{
			return write_op{write_kind::insert,
			                schema_kind::player,
			                std::string(table),
			                {{"character_id", holder_character}, {"other_character_id", other}},
			                {{"character_id", holder_character}, {"other_character_id", other}}};
		};
		memory_row_store store;
		store.apply(character_row(holder_character, holder_account, "Holder"));
		store.apply(character_row(ann_character, holder_account, "Ann"));
		store.apply(character_row(ben_character, holder_account, "Ben"));
		store.apply(character_row(cid_character, holder_account, "Cid"));

		probing_row_source bare(store, "");
		const stored_character unlisted = load_stored_character(bare, holder_character, holder_account);
		const std::size_t bare_reads = bare.reads();

		// stored order Cid, Ann, gone, Ben - not the id order the name read returns
		store.apply(listed_row(character_friends_table, cid_character));
		store.apply(listed_row(character_friends_table, ann_character));
		store.apply(listed_row(character_friends_table, gone_character));
		store.apply(listed_row(character_friends_table, ben_character));
		store.apply(listed_row(character_ignores_table, ben_character));
		probing_row_source listed(store, "");
		const stored_character loaded = load_stored_character(listed, holder_character, holder_account);
		const std::vector<stored_social_entry> want_friends{
			{cid_character, "Cid"}, {ann_character, "Ann"}, {ben_character, "Ben"}};
		const auto same = [](const std::vector<stored_social_entry>& got, const std::vector<stored_social_entry>& want)
		{
			return std::ranges::equal(got, want, [](const stored_social_entry& a, const stored_social_entry& b)
			                          { return a.character_id == b.character_id && a.name == b.name; });
		};
		check(unlisted.status == stored_character_status::loaded && unlisted.friends.empty() && unlisted.ignores.empty(),
		      "social load: a character with no lists loads them empty");
		check(loaded.status == stored_character_status::loaded && same(loaded.friends, want_friends) &&
		          same(loaded.ignores, {{ben_character, "Ben"}}),
		      "social load: the lists keep their stored order, named by id, a listed character with no row skipped");
		// HB-0635: every list is one read - its rows joined to their names - empty or not
		check(listed.reads() == bare_reads, "social load: each list costs one read, its rows joined to their names");

		// a stored list longer than a full one (written out of band) is still one read, every row named
		constexpr std::int64_t filler_base = 9400;
		constexpr std::int64_t fillers = static_cast<std::int64_t>(hb::shared::net::max_social_ignores) + 5;
		for (std::int64_t filler = 0; filler < fillers; ++filler)
		{
			store.apply(character_row(filler_base + filler, holder_account, "Filler" + std::to_string(filler)));
			store.apply(listed_row(character_ignores_table, filler_base + filler));
		}
		probing_row_source long_list(store, "");
		const stored_character crowded = load_stored_character(long_list, holder_character, holder_account);
		check(crowded.status == stored_character_status::loaded &&
		          crowded.ignores.size() == static_cast<std::size_t>(fillers) + 1 &&
		          crowded.ignores.front().name == "Ben" && crowded.ignores.back().name == "Filler" + std::to_string(fillers - 1) &&
		          long_list.reads() == listed.reads(),
		      "social load: a list past the cap is one read, naming each row once");

		probing_row_source failing(store, characters_table);
		probing_row_source failing_list(store, character_friends_table);
		check(load_stored_character(failing, holder_character, holder_account).status ==
		              stored_character_status::read_failed &&
		          load_stored_character(failing_list, holder_character, holder_account).status ==
		              stored_character_status::read_failed,
		      "social load: a failed read is read_failed, never a partial list");
		return check.ok();
	}

	bool self_test_social_join(hb::shared::db::connection& shared)
	{
		using hb::shared::db::schema_kind;
		if (!shared.attached(schema_kind::player) || !shared.attached(schema_kind::gamedata))
		{
			log::error("self-test: social list join needs the player and gamedata views attached");
			return false;
		}
		hb::shared::util::self_test_checks check;
		hb::shared::db::database& player = shared.view(schema_kind::player);
		// Never committed: every probe row goes when the guard does.
		hb::shared::db::database::transaction guard(player);
		static constexpr std::int64_t probe_unix_seconds = 0;
		static constexpr std::int64_t probe_appearance = 1; // appearance_colors ids start at 1
		static constexpr std::int64_t probe_zero = 0;
		static constexpr std::int64_t insert_failed = -1; // database::insert's failure value
		static constexpr std::string_view probe_account = "hb0635prb";
		static constexpr std::string_view probe_holder = "hb0635hold";
		static constexpr std::string_view probe_first = "hb0635one";
		static constexpr std::string_view probe_second = "hb0635two";
		static constexpr std::string_view probe_email = "hb0635@probe.invalid";
		static constexpr std::string_view probe_secret = "probe";
		static constexpr std::array<std::string_view, 8> zero_columns{"sex",          "hair_style", "strength", "vitality",
		                                                       "dexterity",    "intelligence", "magic",  "charisma"};
		static constexpr std::array<std::string_view, 3> colour_columns{"skin", "hair_color", "underwear_color"};
		static_assert(probe_account.size() <= hb::shared::net::account_name_size &&
		                  probe_holder.size() <= hb::shared::net::character_name_size &&
		                  probe_first.size() <= hb::shared::net::character_name_size &&
		                  probe_second.size() <= hb::shared::net::character_name_size &&
		                  probe_email.size() <= hb::shared::net::account_email_size,
		              "the social join probe names must fit their columns");
		const auto inserted = [](std::int64_t result, std::string_view what)
		{
			if (result == insert_failed)
			{
				log::error("self-test: social list join: inserting the probe {} failed", what);
				return false;
			}
			return true;
		};
		const std::int64_t account_id = player.insert(std::string(accounts_table),
		                                              {{"name", std::string(probe_account)},
		                                               {"email", std::string(probe_email)},
		                                               {"password_hash", std::string(probe_secret)},
		                                               {"password_salt", std::string(probe_secret)},
		                                               {"created_at", probe_unix_seconds}});
		if (!inserted(account_id, "account"))
		{
			return false;
		}
		const auto character = [&player, account_id](std::string_view name)
		{
			hb::shared::db::fields values;
			for (const std::string_view column : zero_columns)
			{
				values[std::string(column)] = probe_zero;
			}
			for (const std::string_view column : colour_columns)
			{
				values[std::string(column)] = probe_appearance;
			}
			values["account_id"] = account_id;
			values["created_at"] = probe_unix_seconds;
			values["name"] = std::string(name);
			return player.insert(std::string(characters_table), values);
		};
		const std::int64_t holder = character(probe_holder);
		const std::int64_t first = character(probe_first);
		const std::int64_t second = character(probe_second);
		if (!inserted(holder, "holder character") || !inserted(first, "first character") ||
		    !inserted(second, "second character"))
		{
			return false;
		}
		const auto list_row = [&player, holder](std::string_view table, std::int64_t other)
		{
			return player.insert(std::string(table),
			                     {{"character_id", holder}, {"other_character_id", other}, {"added_at", probe_unix_seconds}});
		};
		// written newest first: the list reads back in key order regardless
		if (!inserted(list_row(character_friends_table, second), "second friend row") ||
		    !inserted(list_row(character_friends_table, first), "first friend row") ||
		    !inserted(list_row(character_ignores_table, second), "ignore row"))
		{
			return false;
		}
		connection_row_source source(shared);
		const stored_character loaded = load_stored_character(source, holder, account_id);
		const bool friends_named = loaded.friends.size() == 2 && loaded.friends[0].character_id == first &&
		                           loaded.friends[0].name == probe_first && loaded.friends[1].character_id == second &&
		                           loaded.friends[1].name == probe_second;
		check(loaded.status == stored_character_status::loaded && friends_named && loaded.ignores.size() == 1 &&
		          loaded.ignores[0].character_id == second && loaded.ignores[0].name == probe_second,
		      "social join: the player schema's lists read in key order, each row named, one join a list");
		const stored_character lonely = load_stored_character(source, first, account_id);
		check(lonely.status == stored_character_status::loaded && lonely.friends.empty() && lonely.ignores.empty(),
		      "social join: a character with no lists reads them empty");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
