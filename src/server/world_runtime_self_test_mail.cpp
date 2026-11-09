#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_mail.h"
#include "persistence_player.h"

#include "shared/game/item.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0605: mail - the nine wire messages, the gate, every send refusal, the atomic send and its revert, open, take,
// delete and its return, expiry and keep, GM and system mail, the 30 and the 100, the load and its arrivals, and the
// buckets. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_mail(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::size_t sessions = 6;
		constexpr std::int64_t alice_character = 9601;
		constexpr std::int64_t bob_character = 9602;
		constexpr std::int64_t carl_character = 9603;
		constexpr std::int64_t tom_character = 9604;
		constexpr std::int64_t alt_character = 9605;
		constexpr std::int64_t dan_character = 9606;
		constexpr std::int64_t offline_character = 9690;
		constexpr std::int64_t alice_account = 501;
		constexpr std::int64_t bob_account = 502;
		constexpr std::int64_t offline_account = 590;
		constexpr std::int64_t letter_id_floor = 70000;
		constexpr std::int64_t row_id_floor = 880000;
		constexpr int sword_id = self_test_ids::mail_sword_id;
		constexpr int arrow_id = self_test_ids::mail_arrow_id;
		constexpr int soulbound_id = self_test_ids::mail_soulbound_id;
		constexpr int account_bound_id = self_test_ids::mail_account_bound_id;
		constexpr int sword_durability = 120;
		constexpr int arrow_stack_cap = 1000;
		constexpr std::uint64_t sword_row_id = 880101;
		constexpr std::uint64_t arrow_row_id = 880102;
		constexpr std::uint64_t soulbound_row_id = 880103;
		constexpr std::uint64_t account_bound_row_id = 880104;
		constexpr std::uint64_t bound_instance_row_id = 880105;
		constexpr std::uint64_t worn_row_id = 880106;
		constexpr std::uint64_t alice_gold_row_id = 880107;
		constexpr std::uint64_t bob_arrow_row_id = 880108;
		constexpr std::uint64_t spare_row_id_base = 880200;
		constexpr std::uint32_t alice_gold = 10000;
		constexpr std::uint32_t arrows_sent = 40;
		constexpr std::uint32_t bob_arrows = 10;
		constexpr std::int64_t gold_sent = 500;
		constexpr std::size_t over_shown = 120;
		constexpr std::size_t system_grants = 6;
		constexpr double later_seconds = 100.0;
		constexpr std::int64_t sweep_cutoff = 100; // unix seconds past every hand-made expires_at below

		// --- the wire ---
		check(static_cast<int>(net::message_id::mail_inbox_request) == 0x0215 &&
		          static_cast<int>(net::message_id::mail_inbox) == 0x0216 &&
		          static_cast<int>(net::message_id::mail_open_request) == 0x0217 &&
		          static_cast<int>(net::message_id::mail_letter) == 0x0218 &&
		          static_cast<int>(net::message_id::mail_take_request) == 0x0219 &&
		          static_cast<int>(net::message_id::mail_delete_request) == 0x021A &&
		          static_cast<int>(net::message_id::mail_send_request) == 0x021B &&
		          static_cast<int>(net::message_id::mail_result) == 0x021C &&
		          static_cast<int>(net::message_id::mail_unread) == 0x021D,
		      "mail wire: ids 0x0215..0x021D follow the social block");
		check(static_cast<int>(net::mail_reason::not_at_mailbox) == 1 && static_cast<int>(net::mail_reason::inbox_full) == 7 &&
		          static_cast<int>(net::mail_reason::take_attachments_first) == 16 &&
		          static_cast<int>(net::mail_reason::try_again) == 18 &&
		          static_cast<int>(net::mail_sender_kind::system) == 2 &&
		          static_cast<int>(game::item_location::mail) == 3,
		      "mail wire: the contracted reason, sender kind and item_location values");
		net::mail_inbox_request inbox_request;
		net::message inbox_request_trailing = inbox_request.serialize();
		inbox_request_trailing.payload.push_back(0);
		check(net::mail_inbox_request::deserialize(inbox_request.serialize()).has_value() &&
		          inbox_request.serialize().payload.size() == net::message_id_size &&
		          !net::mail_inbox_request::deserialize(inbox_request_trailing).has_value(),
		      "mail wire: the inbox request is the id alone");
		net::mail_inbox inbox_wire;
		inbox_wire.total_count = 3;
		inbox_wire.letters = {{71, net::mail_sender_kind::player, "Alice", "**Hi** :smile:", 1000, 2000,
		                       net::mail_flag_read, 2, 50},
		                      {72, net::mail_sender_kind::system, "", "Overflow", 1001, 0, net::mail_flag_returned, 0, 0}};
		const net::message inbox_message = inbox_wire.serialize();
		const std::optional<net::mail_inbox> inbox_back = net::mail_inbox::deserialize(inbox_message);
		constexpr std::size_t inbox_header_bytes = 3; // u16 total + u8 shown
		constexpr std::size_t inbox_entry_fixed_bytes = 8 + 1 + net::character_name_size + 2 + 8 + 8 + 1 + 1 + 8;
		check(inbox_back.has_value() && inbox_back->total_count == 3 && inbox_back->letters == inbox_wire.letters &&
		          inbox_message.payload.size() == net::message_id_size + inbox_header_bytes + 2 * inbox_entry_fixed_bytes +
		                                              inbox_wire.letters[0].subject.size() +
		                                              inbox_wire.letters[1].subject.size(),
		      "mail wire: mail_inbox round-trips total, shown letters and every field");
		net::message inbox_bad_kind = inbox_message;
		inbox_bad_kind.payload[net::message_id_size + inbox_header_bytes + sizeof(std::uint64_t)] = 3;
		net::message inbox_over_cap = inbox_message;
		inbox_over_cap.payload[net::message_id_size + 2] = static_cast<std::uint8_t>(net::max_mail_shown + 1);
		net::message inbox_trailing = inbox_message;
		inbox_trailing.payload.push_back(0);
		check(!net::mail_inbox::deserialize(inbox_bad_kind).has_value() &&
		          !net::mail_inbox::deserialize(inbox_over_cap).has_value() &&
		          !net::mail_inbox::deserialize(inbox_trailing).has_value(),
		      "mail wire: mail_inbox refuses an unknown sender kind, 101 letters and trailing bytes");
		net::mail_letter letter_wire;
		letter_wire.letter_id = 71;
		letter_wire.body = "line one\nline two";
		letter_wire.gold = 50;
		net::inventory_item wire_item;
		wire_item.id = sword_row_id;
		wire_item.item_id = sword_id;
		wire_item.location = static_cast<std::uint8_t>(game::item_location::mail);
		wire_item.current_durability = 90;
		wire_item.max_durability = sword_durability;
		wire_item.color_id = 7;
		letter_wire.items = {wire_item};
		const net::message letter_message = letter_wire.serialize();
		const std::optional<net::mail_letter> letter_back = net::mail_letter::deserialize(letter_message);
		check(letter_back.has_value() && letter_back->body == letter_wire.body && letter_back->gold == 50 &&
		          letter_back->items.size() == 1 && letter_back->items[0].id == sword_row_id &&
		          letter_back->items[0].location == 3 && letter_back->items[0].color_id == 7 &&
		          letter_message.payload.size() == net::message_id_size + 8 + 2 + letter_wire.body.size() + 8 + 1 +
		                                               net::inventory_item_wire_size,
		      "mail wire: mail_letter carries the body, the gold and each item as the inventory row (31 bytes)");
		net::mail_send_request send_wire;
		send_wire.recipient_name = "Bob";
		send_wire.subject = "Hello";
		send_wire.body = "A body";
		send_wire.gold = 25;
		send_wire.item_row_ids = {sword_row_id, arrow_row_id};
		send_wire.as_gm = 1;
		const std::optional<net::mail_send_request> send_back = net::mail_send_request::deserialize(send_wire.serialize());
		net::message send_bad_gm = send_wire.serialize();
		send_bad_gm.payload.back() = 2;
		net::message send_over_cap = send_wire.serialize();
		constexpr std::size_t send_count_offset_from_end = 1 + 2 * sizeof(std::uint64_t) + 1;
		send_over_cap.payload[send_over_cap.payload.size() - send_count_offset_from_end] =
			static_cast<std::uint8_t>(net::max_mail_attachments + 1);
		check(send_back.has_value() && send_back->recipient_name == "Bob" && send_back->subject == "Hello" &&
		          send_back->body == "A body" && send_back->gold == 25 && send_back->item_row_ids == send_wire.item_row_ids &&
		          send_back->as_gm == 1 && !net::mail_send_request::deserialize(send_bad_gm).has_value() &&
		          !net::mail_send_request::deserialize(send_over_cap).has_value(),
		      "mail wire: mail_send_request round-trips and refuses as_gm 2 or six attachments");
		net::mail_result result_wire;
		result_wire.operation = net::mail_operation::delete_letter;
		result_wire.reason = net::mail_reason::take_attachments_first;
		result_wire.letter_id = 71;
		const std::optional<net::mail_result> result_back = net::mail_result::deserialize(result_wire.serialize());
		net::message result_new_reason = result_wire.serialize();
		result_new_reason.payload[net::message_id_size + 1] = static_cast<std::uint8_t>(net::mail_reason::try_again) + 1;
		net::message result_bad_operation = result_wire.serialize();
		result_bad_operation.payload[net::message_id_size] = static_cast<std::uint8_t>(net::mail_operation::open) + 1;
		const std::optional<net::mail_result> newer = net::mail_result::deserialize(result_new_reason);
		check(result_back.has_value() && result_back->operation == net::mail_operation::delete_letter &&
		          result_back->reason == net::mail_reason::take_attachments_first && result_back->letter_id == 71 &&
		          newer.has_value() && !net::mail_result::deserialize(result_bad_operation).has_value(),
		      "mail wire: mail_result round-trips, passes a newer reason and refuses an unknown operation");
		net::mail_take_request take_wire;
		take_wire.letter_id = 71;
		take_wire.item_row_id = sword_row_id;
		net::mail_open_request open_wire;
		open_wire.letter_id = 72;
		net::mail_delete_request delete_wire;
		delete_wire.letter_id = 73;
		net::mail_unread unread_wire;
		unread_wire.unread_count = 4;
		const auto take_back = net::mail_take_request::deserialize(take_wire.serialize());
		const auto open_back = net::mail_open_request::deserialize(open_wire.serialize());
		const auto delete_back = net::mail_delete_request::deserialize(delete_wire.serialize());
		const auto unread_back = net::mail_unread::deserialize(unread_wire.serialize());
		check(take_back.has_value() && take_back->letter_id == 71 && take_back->item_row_id == sword_row_id &&
		          open_back.has_value() && open_back->letter_id == 72 && delete_back.has_value() &&
		          delete_back->letter_id == 73 && unread_back.has_value() && unread_back->unread_count == 4,
		      "mail wire: take, open, delete and unread round-trip");

		// --- the text rules ---
		const std::string subject_cap(net::mail_subject_visible_size, 's');
		const std::string body_cap(net::mail_body_visible_size, 'b');
		std::string breaks_cap;
		for (std::size_t line = 0; line < net::mail_body_max_line_breaks; ++line)
		{
			breaks_cap += "x\n";
		}
		check(!mail_text_refusal(subject_cap, body_cap).has_value() && !mail_text_refusal("**" + subject_cap + "**", "").has_value() &&
		          !mail_text_refusal("", breaks_cap).has_value(),
		      "mail text: 64 visible subject characters (markers free), 512 body characters and 32 line breaks pass");
		check(mail_text_refusal(subject_cap + "s", "") == net::mail_reason::text_too_long &&
		          mail_text_refusal("", body_cap + "b") == net::mail_reason::text_too_long &&
		          mail_text_refusal(std::string(net::mail_subject_wire_size + 1, '*'), "") == net::mail_reason::text_too_long &&
		          mail_text_refusal("a\nb", "") == net::mail_reason::text_invalid &&
		          mail_text_refusal("", "a\r\nb") == net::mail_reason::text_invalid &&
		          mail_text_refusal("", breaks_cap + "\n") == net::mail_reason::text_invalid &&
		          mail_text_refusal("", "tab\there") == net::mail_reason::text_invalid,
		      "mail text: a visible or byte cap is text_too_long; a subject line break, a CR, a tab or a 33rd break is "
		      "text_invalid");

		// --- the rig ---
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		check(rig.loaded && field.has_value() && gold_def != nullptr, "mail: the catalogs load, a map is clear, gold exists");
		if (!rig.loaded || !field.has_value() || gold_def == nullptr)
		{
			return check.ok();
		}
		item_definition sword;
		sword.id = sword_id;
		sword.item_name = "mail_test_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon); // the class its weapon affix admits
		sword.max_durability = sword_durability;
		rig.items.self_test_define(sword);
		// HB-0840: the sword travels affixed, so the letter carries its affix_id there and back
		constexpr int mail_affix_id = 60844;
		constexpr int mail_effect_id = self_test_ids::mail_mail_effect_id;
		constexpr int mail_affix_value = 4;
		effect_definition mail_effect;
		mail_effect.id = mail_effect_id;
		mail_effect.kind = static_cast<int>(game::item_effect::weapon_damage_bonus);
		mail_effect.trigger = static_cast<int>(game::affix_trigger_of(game::item_effect::weapon_damage_bonus));
		mail_effect.value_min = mail_affix_value;
		mail_effect.value_max = mail_affix_value;
		rig.items.self_test_define_effect(mail_effect);
		affix_definition mail_affix;
		mail_affix.id = mail_affix_id;
		mail_affix.internal_name = "mail_test_sharp";
		mail_affix.affix_kind = static_cast<int>(game::affix_kind::prefix);
		mail_affix.item_classes = static_cast<int>(game::affix_item_class::weapon);
		mail_affix.effect_ids[0] = mail_effect_id;
		rig.items.self_test_define_affix(mail_affix);
		const game::item_affix_roll mail_roll{.affix_id = mail_affix_id};
		item_definition arrow;
		arrow.id = arrow_id;
		arrow.item_name = "mail_test_arrow";
		arrow.max_stack = arrow_stack_cap;
		rig.items.self_test_define(arrow);
		item_definition soulbound = sword;
		soulbound.id = soulbound_id;
		soulbound.item_name = "mail_test_soulbound";
		soulbound.bind_type = static_cast<int>(game::item_bind::soulbound_on_pickup);
		rig.items.self_test_define(soulbound);
		item_definition account_bound = sword;
		account_bound.id = account_bound_id;
		account_bound.item_name = "mail_test_account_bound";
		account_bound.bind_type = static_cast<int>(game::item_bind::account_bound);
		rig.items.self_test_define(account_bound);

		world_runtime& sim = *rig.sim;
		check(sim.m_mail_letter_ids.seed(letter_id_floor) && sim.m_item_ids.self_test_seed(row_id_floor), "mail: id sequences seeded");
		sim.m_clients.reserve(sessions);
		const auto enter = [&](std::int64_t character, std::int64_t account, std::string name, game::faction side, int dx)
			-> client_session&
		{
			client_session& session = sim.self_test_enter_player(static_cast<std::uint32_t>(character), character,
			                                                     field->identity, field->centre.x + dx, field->centre.y);
			session.account_id = account;
			session.name = std::move(name);
			session.entity.set_faction(side);
			session.mail_loaded = true;
			return session;
		};
		client_session& alice = enter(alice_character, alice_account, "Alice", game::faction::aresden, 0);
		client_session& bob = enter(bob_character, bob_account, "Bob", game::faction::aresden, 1);
		client_session& carl = enter(carl_character, 503, "Carl", game::faction::elvine, 2);
		client_session& tom = enter(tom_character, 504, "Tom", game::faction::traveler, 3);
		client_session& alt = enter(alt_character, alice_account, "Alt", game::faction::aresden, -1);
		client_session& dan = enter(dan_character, 506, "Dan", game::faction::aresden, -2);
		const auto hold = [](client_session& who, std::uint64_t row_id, const item_definition& def, std::uint32_t quantity,
		                     std::uint8_t location)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = quantity;
			row.location = location;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			who.inventory.push_back(row);
		};
		hold(alice, alice_gold_row_id, *gold_def, alice_gold, location_inventory);
		hold(alice, sword_row_id, sword, 1, location_inventory);
		hold(alice, arrow_row_id, arrow, arrows_sent, location_inventory);
		hold(alice, soulbound_row_id, soulbound, 1, location_inventory);
		hold(alice, account_bound_row_id, account_bound, 1, location_inventory);
		hold(alice, bound_instance_row_id, sword, 1, location_inventory);
		alice.inventory.back().is_soulbound = 1;
		hold(alice, worn_row_id, sword, 1, location_equipped);
		alice.item_usage_counts[arrow_row_id] = 3;
		hold(bob, bob_arrow_row_id, arrow, bob_arrows, location_inventory);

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
			const std::vector<net::message> found = received(session, mark, net::message_id::mail_result);
			return found.empty() ? std::nullopt : net::mail_result::deserialize(found.back());
		};
		const auto last_unread = [&received](const client_session& session, std::size_t mark) -> std::optional<int>
		{
			const std::vector<net::message> found = received(session, mark, net::message_id::mail_unread);
			if (found.empty())
			{
				return std::nullopt;
			}
			const std::optional<net::mail_unread> notice = net::mail_unread::deserialize(found.back());
			return notice.has_value() ? std::optional<int>(notice->unread_count) : std::nullopt;
		};
		const auto units_of = [&rig](std::string_view label)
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
		const auto gold_of = [&sim](const client_session& who) { return sim.player_gold(who); };
		const auto holds = [](const client_session& who, std::uint64_t row_id)
		{
			return std::ranges::any_of(who.inventory, [row_id](const net::inventory_item& row) { return row.id == row_id; });
		};
		const auto letter_to = [](std::string recipient, std::vector<std::uint64_t> row_ids, std::int64_t gold)
		{
			net::mail_send_request request;
			request.recipient_name = std::move(recipient);
			request.subject = "Supplies";
			request.body = "For the road.\nTake care.";
			request.gold = gold;
			request.item_row_ids = std::move(row_ids);
			return request;
		};
		// A send that reached its unit is answered only when the unit lands: "ok" here means "in flight".
		const auto send = [&](client_session& who, const net::mail_send_request& request)
		{
			const std::size_t mark = mark_of(who);
			const std::size_t in_flight = sim.m_mail_sends.size();
			sim.begin_mail_send(who, request);
			const std::optional<net::mail_result> answer = last_result(who, mark);
			if (!answer.has_value() && sim.m_mail_sends.size() == in_flight + 1)
			{
				return std::optional<net::mail_reason>(net::mail_reason::ok);
			}
			return answer.has_value() ? std::optional<net::mail_reason>(answer->reason) : std::nullopt;
		};
		const auto take = [&](client_session& who, std::int64_t letter, std::uint64_t row_id)
		{
			const std::size_t mark = mark_of(who);
			net::mail_take_request request;
			request.letter_id = static_cast<std::uint64_t>(letter);
			request.item_row_id = row_id;
			sim.take_mail_attachment(who, request);
			const std::optional<net::mail_result> answer = last_result(who, mark);
			return answer.has_value() ? std::optional<net::mail_reason>(answer->reason) : std::nullopt;
		};
		const auto land_takes = [&sim]()
		{
			std::vector<std::uint64_t> tokens;
			for (const auto& [token, undo] : sim.m_mail_takes)
			{
				tokens.push_back(token);
			}
			for (const std::uint64_t token : tokens)
			{
				sim.settle_mail_take(token);
			}
		};
		const auto erase = [&](client_session& who, std::int64_t letter)
		{
			const std::size_t mark = mark_of(who);
			sim.delete_mail_letter(who, static_cast<std::uint64_t>(letter));
			const std::optional<net::mail_result> answer = last_result(who, mark);
			return answer.has_value() ? std::optional<net::mail_reason>(answer->reason) : std::nullopt;
		};

		// --- the gate ---
		alice.dialog_object_id = 0;
		const bool no_dialog = !sim.mailbox_in_reach(alice);
		alice.dialog_object_id = 0x7FFFFFFF; // names no placed object
		const bool no_object = !sim.mailbox_in_reach(alice);
		alice.dialog_object_id = 0;
		std::size_t gate_mark = mark_of(alice);
		sim.handle_mail_send(alice, letter_to("Bob", {}, 0), later_seconds);
		const std::optional<net::mail_result> gate_answer = last_result(alice, gate_mark);
		check(no_dialog && no_object && gate_answer.has_value() &&
		          gate_answer->reason == net::mail_reason::not_at_mailbox && units_of(unit_mail_send).empty(),
		      "mail gate: no open dialog, or one naming no mailbox, is not_at_mailbox and sends nothing");

		// --- send refusals: nothing charged, nothing moved ---
		const std::size_t alice_rows = alice.inventory.size();
		const auto untouched = [&]()
		{
			return alice.inventory.size() == alice_rows && gold_of(alice) == alice_gold && bob.mail.empty() &&
			       units_of(unit_mail_send).empty();
		};
		net::mail_send_request as_gm = letter_to("Bob", {}, 0);
		as_gm.as_gm = 1;
		net::mail_send_request too_long = letter_to("Bob", {}, 0);
		too_long.subject = subject_cap + "s";
		net::mail_send_request invalid = letter_to("Bob", {}, 0);
		invalid.body = "bad\rbody";
		check(send(alice, as_gm) == net::mail_reason::not_gm && send(tom, letter_to("Alice", {}, 0)) == net::mail_reason::traveler &&
		          send(alice, letter_to("no one!", {}, 0)) == net::mail_reason::no_such_character &&
		          send(alice, letter_to("aLICE", {}, 0)) == net::mail_reason::self &&
		          send(alice, too_long) == net::mail_reason::text_too_long &&
		          send(alice, invalid) == net::mail_reason::text_invalid && untouched(),
		      "mail send: not_gm, traveler, an impossible name, self, text_too_long and text_invalid refuse, nothing moves");
		check(send(alice, letter_to("Bob", {sword_row_id, arrow_row_id, account_bound_row_id, spare_row_id_base, spare_row_id_base + 1},
		                            1)) == net::mail_reason::too_many_attachments &&
		          send(alice, letter_to("Bob", {spare_row_id_base}, 0)) == net::mail_reason::item_missing &&
		          send(alice, letter_to("Bob", {sword_row_id, sword_row_id}, 0)) == net::mail_reason::item_missing &&
		          send(alice, letter_to("Bob", {alice_gold_row_id}, 0)) == net::mail_reason::item_missing &&
		          send(alice, letter_to("Bob", {worn_row_id}, 0)) == net::mail_reason::item_missing &&
		          send(alice, letter_to("Bob", {soulbound_row_id}, 0)) == net::mail_reason::item_bound &&
		          send(alice, letter_to("Bob", {bound_instance_row_id}, 0)) == net::mail_reason::item_bound &&
		          send(alice, letter_to("Bob", {}, alice_gold)) == net::mail_reason::not_enough_gold &&
		          send(alice, letter_to("Bob", {}, -1)) == net::mail_reason::not_enough_gold && untouched(),
		      "mail send: five items plus gold, an unknown, doubled, gold or worn row, a soulbound type or instance, and "
		      "gold past the purse (postage counted) all refuse");
		check(send(alice, letter_to("Carl", {}, 0)) == net::mail_reason::other_faction &&
		          send(alice, letter_to("Tom", {}, 0)) == net::mail_reason::other_faction &&
		          send(alice, letter_to("Bob", {account_bound_row_id}, 0)) == net::mail_reason::item_bound && untouched(),
		      "mail send: another faction, a traveler, and an account-bound item to another account refuse");
		bob.ignores.push_back(social_ignore{alice_character, "Alice"});
		const bool ignored = send(alice, letter_to("Bob", {}, 0)) == net::mail_reason::cannot_receive && untouched();
		bob.ignores.clear();
		check(ignored, "mail send: a recipient ignoring the sender is cannot_receive, nothing charged");
		for (std::size_t count = 0; count < net::max_mail_player_letters; ++count)
		{
			mail_letter_record filler;
			filler.id = static_cast<std::int64_t>(count) + 1;
			filler.holder_character_id = bob_character;
			bob.mail.push_back(filler);
		}
		const bool full = send(alice, letter_to("Bob", {}, 0)) == net::mail_reason::inbox_full;
		bob.mail.back().is_returned = true; // a returned letter does not count
		bob.mail.front().sender_kind = net::mail_sender_kind::system;
		const std::size_t counted_with_exempt = counted_player_letters(bob);
		bob.mail.clear();
		check(full && counted_with_exempt == net::max_mail_player_letters - 2 && untouched(),
		      "mail send: 30 player letters held is inbox_full; system and returned letters do not count");

		// --- the atomic send ---
		const auto& treasuries = sim.m_town_treasuries;
		const auto treasury = treasuries.find(game::faction::aresden);
		const std::int64_t town_before = treasury != treasuries.end() ? treasury->second.gold : 0;
		std::size_t bob_mark = mark_of(bob);
		const std::size_t alice_mark = mark_of(alice);
		alice.item_affixes[sword_row_id] = mail_roll;
		check(send(alice, letter_to("bob", {sword_row_id, arrow_row_id}, gold_sent)) == net::mail_reason::ok &&
		          !holds(alice, sword_row_id) && !holds(alice, arrow_row_id) &&
		          gold_of(alice) == alice_gold - gold_sent - net::mail_postage_gold && !alice.item_usage_counts.contains(arrow_row_id),
		      "mail send: an ok send takes the items and the gold plus 100 postage from the sender");
		check(!last_result(alice, alice_mark).has_value() &&
		          !received(alice, alice_mark, net::message_id::inventory_update).empty(),
		      "mail send: the bag shows the debit at once, but no result goes out before the unit lands");
		const mail_letter_record* delivered = bob.mail.empty() ? nullptr : &bob.mail.back();
		check(delivered != nullptr && bob.mail.size() == 1 && delivered->sender_kind == net::mail_sender_kind::player &&
		          delivered->sender_name == "Alice" && delivered->gold == gold_sent && delivered->attachments.size() == 2 &&
		          delivered->pending && delivered->expires_at.has_value() &&
		          *delivered->expires_at == delivered->sent_at + net::mail_expiry_seconds &&
		          delivered->attachments[1].usage_count == 3 &&
		          delivered->attachments[0].item.location == static_cast<std::uint8_t>(game::item_location::mail) &&
		          last_unread(bob, bob_mark) == 1 && counted_player_letters(bob) == 1,
		      "mail send: an online recipient holds it at once (pending), expiring in 7 days, unread 1 pushed");
		const std::int64_t first_letter = delivered != nullptr ? delivered->id : 0;
		std::vector<write_unit> sends = units_of(unit_mail_send);
		const write_unit* send_unit = sends.size() == 1 ? &sends[0] : nullptr;
		const auto op_is = [](const write_op& op, write_kind kind, std::string_view table)
		{ return op.kind == kind && op.table == table; };
		bool items_moved = false;
		bool gold_debited = false;
		bool town_credited = false;
		if (send_unit != nullptr)
		{
			int moved = 0;
			for (const write_op& op : send_unit->ops)
			{
				if (op_is(op, write_kind::update, player_items_table) && op.values.contains(std::string(mail_letter_id_column)))
				{
					moved += op.values.at("character_id") == hb::shared::db::value{bob_character} &&
					         op.values.at("account_id") == hb::shared::db::value{bob_account} &&
					         op.values.at("location") == hb::shared::db::value{std::int64_t{3}} &&
					         op.values.at(std::string(mail_letter_id_column)) == hb::shared::db::value{first_letter};
				}
				gold_debited = gold_debited ||
				               (op_is(op, write_kind::update, player_items_table) &&
				                op.condition.at(std::string(player_items_key)) ==
				                    hb::shared::db::value{static_cast<std::int64_t>(alice_gold_row_id)} &&
				                op.values.at("quantity") ==
				                    hb::shared::db::value{std::int64_t{alice_gold - gold_sent - net::mail_postage_gold}});
				// the treasury row is a shaped overwrite: its table rides the shape
				town_credited = town_credited || (op.shape != nullptr && op.shape->table == town_treasuries_table);
			}
			items_moved = moved == 2;
		}
		const std::int64_t town_after = treasuries.contains(game::faction::aresden) ? treasuries.at(game::faction::aresden).gold : 0;
		check(send_unit != nullptr && send_unit->atomic && static_cast<bool>(send_unit->on_refused) &&
		          op_is(send_unit->ops.front(), write_kind::insert, mail_letters_table) && items_moved,
		      "mail send: ONE atomic unit - the letter insert first, both rows moved to the recipient at location 3");
		check(gold_debited, "mail send: the same unit debits the gold as what is left of the stack");
		check(sim.m_city_tax_percent <= 0 || (town_credited && town_after > town_before),
		      "mail send: the same unit credits the postage's tax to the sender's town");
		check(sim.m_character_last_write.contains(alice_character) && sim.m_character_last_write.contains(bob_character),
		      "mail send: the unit counts as written for both characters (a delete barrier waits for it)");
		const std::size_t settle_mark = mark_of(alice);
		sim.settle_mail_letter({bob_character}, first_letter);
		const std::optional<net::mail_result> sent_answer = last_result(alice, settle_mark);
		check(!bob.mail.empty() && !bob.mail.back().pending && sent_answer.has_value() &&
		          sent_answer->reason == net::mail_reason::ok && sent_answer->recipient_name == "Bob" &&
		          !received(alice, settle_mark, net::message_id::mail_inbox).empty() &&
		          !sim.m_mail_sends.contains(first_letter),
		      "mail send: the settle read clears pending, and only then answers ok (the recipient's own spelling) and "
		      "a fresh inbox");

		// --- a refused send is put back ---
		const std::int64_t gold_before_refused = gold_of(alice);
		const std::size_t rows_before_refused = alice.inventory.size();
		hold(alice, spare_row_id_base + 10, sword, 1, location_inventory);
		const std::size_t refused_mark = mark_of(alice);
		const bool refused_sent = send(alice, letter_to("Bob", {spare_row_id_base + 10}, gold_before_refused - 100)) ==
		                          net::mail_reason::ok;
		const bool emptied = gold_of(alice) == 0 && !holds(alice, spare_row_id_base + 10) && bob.mail.size() == 2;
		const std::int64_t refused_letter_id = bob.mail.size() == 2 ? bob.mail.back().id : 0;
		sends = units_of(unit_mail_send);
		if (sends.size() == 2 && sends.back().on_refused)
		{
			sends.back().on_refused();
		}
		const std::vector<write_unit> reverts = units_of(unit_mail_send_revert);
		const bool removes_spent = !reverts.empty() &&
		                           std::ranges::any_of(reverts.back().ops, [](const write_op& op)
		                                               { return op.kind == write_kind::remove; });
		const bool placed_free = !reverts.empty() &&
		                         std::ranges::any_of(reverts.back().ops, [](const write_op& op)
		                                             {
			                                             return op.kind == write_kind::update && op.values.contains("pos_x") &&
			                                                    op.condition.at(std::string(player_items_key)) ==
			                                                        hb::shared::db::value{
			                                                            static_cast<std::int64_t>(spare_row_id_base + 10)};
		                                             });
		const std::optional<net::mail_result> refused_answer = last_result(alice, refused_mark);
		check(refused_sent && emptied && holds(alice, spare_row_id_base + 10) && gold_of(alice) == gold_before_refused &&
		          alice.inventory.size() == rows_before_refused + 1 && bob.mail.size() == 1 && removes_spent &&
		          refused_answer.has_value() && refused_answer->reason == net::mail_reason::try_again,
		      "mail send: a refused unit gives the item and every coin back (the spent stack's row removed, the refund on "
		      "today's stack), takes the letter from the recipient, and answers try_again");
		check(placed_free && !sim.m_mail_sends.contains(refused_letter_id),
		      "mail send: the refused letter's item comes back into a free place of the bag (its position written)");
		const std::size_t late_mark = mark_of(alice);
		sim.settle_mail_letter({bob_character}, refused_letter_id);
		check(!last_result(alice, late_mark).has_value(), "mail send: the settle behind a refused unit answers nothing more");

		// --- a refused send of a sender who has left: refunded onto the gold its bag held at the leave ---
		const auto gold_stack = [&]() { return sim.bag_stack_of(alice, gold_def->id); };
		const auto writes_gold = [](const write_unit& unit, std::uint64_t row_id, std::int64_t quantity)
		{
			return std::ranges::any_of(unit.ops, [row_id, quantity](const write_op& op)
			                           {
				                           return op.kind == write_kind::update && op.values.contains("quantity") &&
				                                  op.condition.at(std::string(player_items_key)) ==
				                                      hb::shared::db::value{static_cast<std::int64_t>(row_id)} &&
				                                  op.values.at("quantity") == hb::shared::db::value{quantity};
			                           });
		};
		const auto refuse_last_send_gone = [&]()
		{
			sim.park_mail_bag(alice);
			alice.entered = false; // left before the refusal came back
			std::vector<write_unit> sent_units = units_of(unit_mail_send);
			if (!sent_units.empty() && sent_units.back().on_refused)
			{
				sent_units.back().on_refused();
			}
			alice.entered = true;
			const std::vector<write_unit> fixes = units_of(unit_mail_send_revert);
			return fixes.empty() ? write_unit{} : fixes.back();
		};
		constexpr std::int64_t gone_gold_sent = 100;
		const std::int64_t gone_before = gold_of(alice);
		const std::uint64_t gone_row_id = gold_stack() != nullptr ? gold_stack()->id : 0;
		const bool gone_sent = send(alice, letter_to("Bob", {}, gone_gold_sent)) == net::mail_reason::ok;
		const std::int64_t gone_after = gold_of(alice);
		const write_unit gone_refund = refuse_last_send_gone();
		const std::vector<write_unit> parks_now = units_of(unit_mail_park);
		check(gone_sent && gone_after == gone_before - gone_gold_sent - net::mail_postage_gold && !parks_now.empty() &&
		          writes_gold(parks_now.back(), gone_row_id, gone_after) && writes_gold(gone_refund, gone_row_id, gone_before) &&
		          !sim.m_mail_parked.contains(alice_character),
		      "mail send refused after the leave: the gold is rewritten as it stood at the leave and the refund lands on "
		      "that value");
		// The session is gone in truth; the test reuses it, so its purse is set to what the table now holds.
		const auto purse_row = sim.find_inventory_item(alice, gone_row_id);
		if (purse_row != alice.inventory.end())
		{
			purse_row->quantity = static_cast<std::uint32_t>(gone_before);
		}
		const bool spent_whole =
			send(alice, letter_to("Bob", {}, gone_before - net::mail_postage_gold)) == net::mail_reason::ok &&
			gold_stack() == nullptr;
		const bag_slot free_place = next_bag_slot(alice);
		const write_unit whole_refund = refuse_last_send_gone();
		const bool spent_removed = std::ranges::any_of(whole_refund.ops, [gone_row_id](const write_op& op)
		                                               {
			                                               return op.kind == write_kind::remove &&
			                                                      op.condition.at(std::string(player_items_key)) ==
			                                                          hb::shared::db::value{static_cast<std::int64_t>(gone_row_id)};
		                                               });
		const auto minted = std::ranges::find_if(whole_refund.ops, [](const write_op& op)
		                                         { return op.kind == write_kind::insert && op.table == player_items_table; });
		check(spent_whole && spent_removed && minted != whole_refund.ops.end() &&
		          minted->values.at("quantity") == hb::shared::db::value{gone_before} &&
		          minted->values.at("character_id") == hb::shared::db::value{alice_character} &&
		          minted->values.at("account_id") == hb::shared::db::value{alice_account} &&
		          minted->values.at("pos_x") == hb::shared::db::value{static_cast<std::int64_t>(free_place.x)} &&
		          minted->values.at("pos_y") == hb::shared::db::value{static_cast<std::int64_t>(free_place.y)},
		      "mail send refused after the leave, the stack spent whole: the spent row is removed and the refund is a new "
		      "stack in the bag's next free place");
		hold(alice, gone_row_id, *gold_def, static_cast<std::uint32_t>(gone_before), location_inventory);

		// --- open ---
		bob_mark = mark_of(bob);
		sim.open_mail_letter(bob, static_cast<std::uint64_t>(first_letter));
		const std::vector<net::message> opened = received(bob, bob_mark, net::message_id::mail_letter);
		const std::optional<net::mail_letter> shown =
			opened.size() == 1 ? net::mail_letter::deserialize(opened[0]) : std::nullopt;
		check(shown.has_value() && shown->letter_id == static_cast<std::uint64_t>(first_letter) && shown->items.size() == 2 &&
		          shown->gold == gold_sent && shown->body == "For the road.\nTake care." && bob.mail.back().is_read &&
		          last_unread(bob, bob_mark) == 0 && !units_of(unit_mail_open).empty(),
		      "mail open: the letter is sent whole, marked read (written), and the unread count drops to 0");
		bob_mark = mark_of(bob);
		sim.open_mail_letter(bob, 4242);
		const std::optional<net::mail_result> gone = last_result(bob, bob_mark);
		check(gone.has_value() && gone->operation == net::mail_operation::open && gone->reason == net::mail_reason::letter_gone,
		      "mail open: an unknown letter is letter_gone");

		// --- take ---
		const std::int64_t bob_gold_before = gold_of(bob);
		check(take(bob, first_letter, net::mail_take_gold) == net::mail_reason::ok &&
		          gold_of(bob) == bob_gold_before + gold_sent && bob.mail.back().gold == 0 &&
		          take(bob, first_letter, net::mail_take_gold) == net::mail_reason::item_missing,
		      "mail take: the gold lands in the purse once; a second take of it is item_missing");
		const int saved_bag_limit = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = sim.bag_slots_used(bob);
		const bool full_bag = take(bob, first_letter, sword_row_id) == net::mail_reason::bag_full &&
		                      bob.mail.back().attachments.size() == 2;
		sim.m_ground.inventory_max = saved_bag_limit;
		check(full_bag, "mail take: a bag with no free slot is bag_full and the letter keeps the item");
		const std::size_t takes_before = units_of(unit_mail_take).size();
		const bool letter_carries_affix =
			!bob.mail.empty() && std::ranges::any_of(bob.mail.back().attachments, [&](const mail_attachment& attached)
			{
				return attached.item.id == sword_row_id && attached.affix == mail_roll;
			});
		check(take(bob, first_letter, sword_row_id) == net::mail_reason::ok && holds(bob, sword_row_id) &&
		          bob.mail.back().attachments.size() == 1,
		      "mail take: a non-stacking item moves into the bag as the same row (its row)");
		const auto taken_sword =
			std::ranges::find_if(bob.inventory, [](const net::inventory_item& row) { return row.id == sword_row_id; });
		check(letter_carries_affix && !alice.item_affixes.contains(sword_row_id) && bob.item_affixes.contains(sword_row_id) &&
		          bob.item_affixes.at(sword_row_id) == mail_roll && taken_sword != bob.inventory.end() &&
		          taken_sword->affix.affix_id == mail_affix_id,
		      "mail affix: a sent copy keeps its affix in the letter and in the taker's bag");
		const std::vector<write_unit> takes = units_of(unit_mail_take);
		const bool row_moved = takes.size() == takes_before + 1 &&
		                       std::ranges::any_of(takes.back().ops, [&](const write_op& op)
		                                           {
			                                           return op.kind == write_kind::update && op.values.contains("location") &&
			                                                  op.values.at("location") == hb::shared::db::value{std::int64_t{0}} &&
			                                                  op.values.at(std::string(mail_letter_id_column)) ==
			                                                      hb::shared::db::value{nullptr};
		                                           });
		const auto in_letter = [](const write_op& op, std::uint64_t row_id, std::int64_t letter)
		{
			return op.must_match && op.condition.size() == 3 &&
			       op.condition.at(std::string(player_items_key)) == hb::shared::db::value{static_cast<std::int64_t>(row_id)} &&
			       op.condition.at(std::string(mail_letter_id_column)) == hb::shared::db::value{letter} &&
			       op.condition.at("location") == hb::shared::db::value{std::int64_t{3}};
		};
		const bool row_guarded = takes.size() == takes_before + 1 &&
		                         std::ranges::any_of(takes.back().ops, [&](const write_op& op)
		                                             { return op.kind == write_kind::update && in_letter(op, sword_row_id, first_letter); });
		check(row_moved && takes.back().atomic, "mail take: the row update clears mail_letter_id and sets location 0");
		check(row_guarded, "mail take: the row moves only while it is still in that letter (row, mail_letter_id, location 3)");
		const auto bob_arrows_held = [&bob]()
		{
			const auto found = std::ranges::find_if(bob.inventory, [](const net::inventory_item& row) { return row.id == bob_arrow_row_id; });
			return found != bob.inventory.end() ? found->quantity : 0;
		};
		check(take(bob, first_letter, arrow_row_id) == net::mail_reason::ok && bob_arrows_held() == bob_arrows + arrows_sent &&
		          !holds(bob, arrow_row_id) && bob.mail.back().attachments.empty() &&
		          std::ranges::any_of(units_of(unit_mail_take).back().ops,
		                              [&](const write_op& op)
		                              { return op.kind == write_kind::remove && in_letter(op, arrow_row_id, first_letter); }),
		      "mail take: a stacking item joins the held stack and the letter's row is removed, only while still in "
		      "that letter");
		check(take(bob, first_letter, spare_row_id_base) == net::mail_reason::item_missing &&
		          take(bob, 4242, sword_row_id) == net::mail_reason::letter_gone,
		      "mail take: an item the letter lacks is item_missing, an unknown letter letter_gone");
		bob.mail.back().pending = true;
		const bool pending_take = take(bob, first_letter, net::mail_take_gold) == net::mail_reason::try_again &&
		                          erase(bob, first_letter) == net::mail_reason::try_again;
		bob.mail.back().pending = false;
		check(pending_take, "mail take/delete: a letter whose unit has not landed answers try_again");
		const bool take_blocks_delete = erase(bob, first_letter) == net::mail_reason::try_again && !bob.mail.empty();
		land_takes();
		check(take_blocks_delete && sim.m_mail_takes.empty(),
		      "mail delete: a letter with a take still in flight answers try_again (a refused take could not go back into "
		      "a letter that left); landed takes drop their undo");

		// --- a refused take is taken back out of the bag exactly ---
		constexpr std::uint64_t dan_gold_row_id = 880301;
		constexpr std::uint64_t dan_arrow_row_id = 880302;
		constexpr std::uint64_t dan_sword_row_id = 880303;
		constexpr std::uint64_t letter_arrow_row_id = 880304;
		constexpr std::uint32_t dan_gold = 1000;
		constexpr std::uint32_t dan_arrows = 10;
		constexpr std::int64_t letter_gold = 300;
		constexpr std::uint32_t letter_arrows = 40;
		constexpr std::int64_t refused_letter = 4500;
		constexpr std::uint32_t spent_down_to = 100;
		hold(dan, dan_gold_row_id, *gold_def, dan_gold, location_inventory);
		hold(dan, dan_arrow_row_id, arrow, dan_arrows, location_inventory);
		const auto quantity_of = [](const client_session& who, std::uint64_t row_id) -> std::int64_t
		{
			const auto found = std::ranges::find_if(who.inventory, [row_id](const net::inventory_item& row) { return row.id == row_id; });
			return found != who.inventory.end() ? static_cast<std::int64_t>(found->quantity) : -1;
		};
		const auto give_dan_letter = [&]()
		{
			mail_letter_record held;
			held.id = refused_letter;
			held.holder_character_id = dan_character;
			held.gold = letter_gold;
			mail_attachment arrows_row;
			arrows_row.item.id = letter_arrow_row_id;
			arrows_row.item.item_id = arrow_id;
			arrows_row.item.quantity = letter_arrows;
			arrows_row.item.location = static_cast<std::uint8_t>(game::item_location::mail);
			mail_attachment sword_row;
			sword_row.item.id = dan_sword_row_id;
			sword_row.item.item_id = sword_id;
			sword_row.item.quantity = 1;
			sword_row.item.location = arrows_row.item.location;
			sword_row.item.max_durability = sword_durability;
			held.attachments = {arrows_row, sword_row};
			dan.mail = {held};
			dan.mail_loaded = true;
		};
		const auto refuse_last_take = [&]()
		{
			std::vector<write_unit> dan_takes = units_of(unit_mail_take);
			if (!dan_takes.empty() && dan_takes.back().on_refused)
			{
				dan_takes.back().on_refused();
			}
			const std::vector<write_unit> fixes = units_of(unit_mail_take_revert);
			return fixes.empty() ? write_unit{} : fixes.back();
		};
		const auto writes_quantity = [](const write_unit& unit, std::uint64_t row_id, std::int64_t quantity)
		{
			return std::ranges::any_of(unit.ops, [row_id, quantity](const write_op& op)
			                           {
				                           return op.kind == write_kind::update && op.values.contains("quantity") &&
				                                  op.condition.at(std::string(player_items_key)) ==
				                                      hb::shared::db::value{static_cast<std::int64_t>(row_id)} &&
				                                  op.values.at("quantity") == hb::shared::db::value{quantity};
			                           });
		};
		give_dan_letter();
		const bool gold_taken = take(dan, refused_letter, net::mail_take_gold) == net::mail_reason::ok &&
		                        quantity_of(dan, dan_gold_row_id) == dan_gold + letter_gold;
		const write_unit gold_fix = refuse_last_take();
		check(gold_taken && quantity_of(dan, dan_gold_row_id) == dan_gold && writes_quantity(gold_fix, dan_gold_row_id, dan_gold) &&
		          !dan.mail_loaded,
		      "mail take refused: the purse gives the letter's gold back (written absolute) and the inbox is read again");
		give_dan_letter();
		const bool arrows_taken = take(dan, refused_letter, letter_arrow_row_id) == net::mail_reason::ok &&
		                          quantity_of(dan, dan_arrow_row_id) == dan_arrows + letter_arrows;
		const write_unit arrow_fix = refuse_last_take();
		check(arrows_taken && quantity_of(dan, dan_arrow_row_id) == dan_arrows &&
		          writes_quantity(arrow_fix, dan_arrow_row_id, dan_arrows) && !holds(dan, letter_arrow_row_id),
		      "mail take refused: a merged stack gives the units back; the letter's row was never removed");
		give_dan_letter();
		const bool sword_taken = take(dan, refused_letter, dan_sword_row_id) == net::mail_reason::ok && holds(dan, dan_sword_row_id);
		static_cast<void>(refuse_last_take());
		check(sword_taken && !holds(dan, dan_sword_row_id),
		      "mail take refused: a moved row leaves the bag again (the table never let it out of the letter)");
		give_dan_letter();
		static_cast<void>(take(dan, refused_letter, net::mail_take_gold));
		const auto purse = std::ranges::find_if(dan.inventory, [](const net::inventory_item& row) { return row.id == dan_gold_row_id; });
		if (purse != dan.inventory.end())
		{
			purse->quantity = spent_down_to; // spent before the refusal came back
		}
		const write_unit spent_fix = refuse_last_take();
		const bool letter_short = std::ranges::any_of(spent_fix.ops, [](const write_op& op)
		                                              {
			                                              return op.table == mail_letters_table && op.values.contains("gold") &&
			                                                     op.values.at("gold") ==
			                                                         hb::shared::db::value{letter_gold - (letter_gold - spent_down_to)};
		                                              });
		check(!holds(dan, dan_gold_row_id) && letter_short &&
		          std::ranges::any_of(spent_fix.ops, [](const write_op& op) { return op.kind == write_kind::remove; }),
		      "mail take refused after spending: the purse gives what it has and the letter keeps that much less - "
		      "never more gold than before the take");
		hold(dan, dan_gold_row_id, *gold_def, dan_gold, location_inventory);
		give_dan_letter();
		static_cast<void>(take(dan, refused_letter, net::mail_take_gold));
		sim.park_mail_bag(dan);
		const std::vector<write_unit> parks = units_of(unit_mail_park);
		const bool parked = !parks.empty() && writes_quantity(parks.back(), dan_gold_row_id, dan_gold + letter_gold) &&
		                    sim.m_mail_parked.contains(dan_character);
		dan.entered = false; // left before the refusal came back
		const write_unit gone_fix = refuse_last_take();
		dan.entered = true;
		check(parked && writes_quantity(gone_fix, dan_gold_row_id, dan_gold) && !sim.m_mail_parked.contains(dan_character),
		      "mail take refused after the leave: the stack is rewritten at the leave and corrected from there");
		dan.inventory.clear();

		// --- a stacking attachment tops up the held stack; one bag stack per item id (HB-0376) ---
		hold(dan, dan_arrow_row_id, arrow, arrow_stack_cap, location_inventory);
		give_dan_letter();
		const bool full_stack = take(dan, refused_letter, letter_arrow_row_id) == net::mail_reason::stack_full &&
		                        dan.mail[0].attachments.size() == 2 && !holds(dan, letter_arrow_row_id);
		check(static_cast<int>(net::mail_reason::stack_full) == 19 && full_stack,
		      "mail take: beside a full stack of the item the take is stack_full (19) and the letter keeps it all");
		constexpr std::uint32_t stack_room = 10;
		const auto dan_stack = std::ranges::find_if(dan.inventory, [](const net::inventory_item& row) { return row.id == dan_arrow_row_id; });
		if (dan_stack != dan.inventory.end())
		{
			dan_stack->quantity = arrow_stack_cap - stack_room;
		}
		const std::size_t partial_mark = mark_of(dan);
		const bool partial = take(dan, refused_letter, letter_arrow_row_id) == net::mail_reason::ok &&
		                     quantity_of(dan, dan_arrow_row_id) == arrow_stack_cap && !holds(dan, letter_arrow_row_id) &&
		                     dan.mail[0].attachments.size() == 2 &&
		                     dan.mail[0].attachments[0].item.quantity == letter_arrows - stack_room;
		const std::vector<net::message> resent = received(dan, partial_mark, net::message_id::mail_letter);
		const std::optional<net::mail_letter> resent_letter =
			resent.empty() ? std::nullopt : net::mail_letter::deserialize(resent.back());
		const std::vector<write_unit> partial_takes = units_of(unit_mail_take);
		const bool remainder_guarded =
			!partial_takes.empty() && std::ranges::any_of(partial_takes.back().ops, [&](const write_op& op)
			                                              {
				                                              return op.kind == write_kind::update &&
				                                                     in_letter(op, letter_arrow_row_id, refused_letter) &&
				                                                     op.values.at("quantity") ==
				                                                         hb::shared::db::value{
				                                                             std::int64_t{letter_arrows - stack_room}};
			                                              });
		check(partial && remainder_guarded && resent_letter.has_value() && !resent_letter->items.empty() &&
		          resent_letter->items[0].quantity == letter_arrows - stack_room,
		      "mail take: a stack with room for part tops up to max_stack, the rest stays in the letter (a guarded "
		      "quantity update) and the letter is sent again with it");
		check(take(dan, refused_letter, letter_arrow_row_id) == net::mail_reason::try_again,
		      "mail take: the same row again while its part is in flight answers try_again");
		const write_unit partial_fix = refuse_last_take();
		check(quantity_of(dan, dan_arrow_row_id) == arrow_stack_cap - stack_room &&
		          writes_quantity(partial_fix, dan_arrow_row_id, arrow_stack_cap - stack_room) && !holds(dan, letter_arrow_row_id),
		      "mail take refused: the topped-up stack gives the part back exactly (the letter's row never changed)");
		dan.inventory.clear();
		dan.mail.clear();
		dan.mail_loaded = true;

		// --- delete ---
		check(erase(bob, first_letter) == net::mail_reason::ok && bob.mail.empty() && !units_of(unit_mail_delete).empty() &&
		          units_of(unit_mail_delete).back().ops.front().kind == write_kind::remove,
		      "mail delete: a letter with nothing left is deleted");
		hold(alice, spare_row_id_base + 20, sword, 1, location_inventory);
		send(alice, letter_to("Bob", {spare_row_id_base + 20}, 0));
		const std::int64_t return_letter = bob.mail.empty() ? 0 : bob.mail.back().id;
		sim.settle_mail_letter({bob_character}, return_letter);
		alice.mail.clear();
		const std::size_t alice_unread_mark = mark_of(alice);
		check(erase(bob, return_letter) == net::mail_reason::ok && bob.mail.empty() && alice.mail.size() == 1 &&
		          alice.mail.front().is_returned && !alice.mail.front().expires_at.has_value() && !alice.mail.front().is_read &&
		          alice.mail.front().holder_character_id == alice_character && alice.mail.front().attachments.size() == 1 &&
		          last_unread(alice, alice_unread_mark) == 1 && counted_player_letters(alice) == 0,
		      "mail delete: a letter with attachments goes back to its online sender, returned, unread, never expiring "
		      "and not counted against the 30");
		const std::vector<write_unit> returns = units_of(unit_mail_return);
		// the letter, its attachment rows, and (HB-0885) the whole sword's provenance touched by the returner
		constexpr std::size_t return_op_count = 3;
		const bool return_ops = !returns.empty() && returns.back().atomic && returns.back().ops.size() == return_op_count &&
		                        returns.back().ops[2].table == item_provenance_table &&
		                        returns.back().ops[0].values.at("recipient_character_id") ==
		                            hb::shared::db::value{alice_character} &&
		                        returns.back().ops[1].condition.contains(std::string(mail_letter_id_column)) &&
		                        returns.back().ops[1].values.at("account_id") == hb::shared::db::value{alice_account};
		check(return_ops, "mail return: one atomic unit - the letter to the sender, every attachment row with it");
		sim.settle_mail_letter({alice_character}, return_letter);
		check(erase(alice, return_letter) == net::mail_reason::take_attachments_first && alice.mail.size() == 1,
		      "mail delete: a returned letter with attachments must be emptied first");
		if (!returns.empty() && returns.back().on_refused)
		{
			returns.back().on_refused();
		}
		check(alice.mail.empty() && bob.mail.size() == 1 && bob.mail.front().return_refused &&
		          erase(bob, return_letter) == net::mail_reason::take_attachments_first,
		      "mail return: a refused return puts the letter back with its holder, never offered for return again");
		bob.mail.clear();

		// --- GM mail ---
		alice.gm_mode = true;
		bob.ignores.push_back(social_ignore{alice_character, "Alice"});
		const std::int64_t gm_gold_before = gold_of(alice);
		net::mail_send_request gm_letter = letter_to("Carl", {}, 10);
		gm_letter.as_gm = 1;
		net::mail_send_request gm_to_ignorer = letter_to("Bob", {}, 0);
		gm_to_ignorer.as_gm = 1;
		net::mail_send_request gm_soulbound = letter_to("Tom", {soulbound_row_id}, 0);
		gm_soulbound.as_gm = 1;
		check(send(alice, gm_letter) == net::mail_reason::ok && gold_of(alice) == gm_gold_before - 10 && carl.mail.size() == 1 &&
		          carl.mail.front().sender_kind == net::mail_sender_kind::gm && !carl.mail.front().expires_at.has_value() &&
		          counted_player_letters(carl) == 0,
		      "mail GM: GM mail reaches another faction, costs no postage, never expires and is not counted");
		check(send(alice, gm_to_ignorer) == net::mail_reason::ok && bob.mail.size() == 1 &&
		          send(alice, gm_soulbound) == net::mail_reason::item_bound && tom.mail.empty(),
		      "mail GM: ignore is not applied to GM mail, but a soulbound item still never travels");
		check(send(alice, letter_to("Carl", {}, 0)) == net::mail_reason::other_faction,
		      "mail GM: with as_gm unset a GM sends an ordinary player letter");
		alice.gm_mode = false;
		bob.ignores.clear();
		bob.mail.clear();
		carl.mail.clear();
		check(send(alice, letter_to("Alt", {account_bound_row_id}, 0)) == net::mail_reason::ok && alt.mail.size() == 1 &&
		          !holds(alice, account_bound_row_id),
		      "mail send: an account-bound item travels to another character on the same account");
		alt.mail.clear();

		// --- system mail ---
		for (std::size_t count = 0; count < net::max_mail_player_letters; ++count)
		{
			mail_letter_record filler;
			filler.id = static_cast<std::int64_t>(count) + 1;
			bob.mail.push_back(filler);
		}
		std::vector<mail_grant> grants;
		for (std::size_t grant = 0; grant < system_grants; ++grant)
		{
			grants.push_back(mail_grant{.item_id = sword_id});
		}
		const std::size_t system_units_before = units_of(unit_mail_system).size();
		std::optional<bool> system_landed;
		check(sim.send_system_mail(bob_character, "Overflow", "Your bag was full.", 50, grants,
		                           [&system_landed](bool landed) { system_landed = landed; }) &&
		          bob.mail.size() == net::max_mail_player_letters + 2 && !sim.send_system_mail(0, "x", "y", 0, {}) &&
		          !system_landed.has_value(),
		      "mail system: six items and gold to a full inbox go as two letters (gold counts as one of five); id 0 is "
		      "refused; the caller is not told before the units land");
		const std::vector<write_unit> systems = units_of(unit_mail_system);
		const mail_letter_record& system_first = bob.mail[net::max_mail_player_letters];
		const mail_letter_record& system_second = bob.mail[net::max_mail_player_letters + 1];
		check(systems.size() == system_units_before + 2 && system_first.sender_kind == net::mail_sender_kind::system &&
		          system_first.gold == 50 && system_first.attachments.size() == 4 && system_second.attachments.size() == 2 &&
		          !system_first.expires_at.has_value() && system_first.sender_name.empty() &&
		          system_first.attachments[0].item.current_durability == sword_durability &&
		          op_is(systems.back().ops.front(), write_kind::insert, mail_letters_table) &&
		          op_is(systems.back().ops.back(), write_kind::insert, player_items_table) &&
		          systems.back().ops.back().values.at("location") == hb::shared::db::value{std::int64_t{3}},
		      "mail system: each letter inserts itself, then its items minted straight into it at location 3, full "
		      "durability, never expiring, no sender");
		const std::int64_t system_first_id = system_first.id;
		const std::int64_t system_second_id = system_second.id;
		sim.settle_mail_letter({bob_character}, system_first_id);
		const bool told_late = !system_landed.has_value();
		sim.settle_mail_letter({bob_character}, system_second_id);
		check(told_late && system_landed == true && sim.m_mail_system_batches.empty(),
		      "mail system: the caller is told true once, when the last letter has landed");
		bob.mail.clear();
		std::optional<bool> rich_landed;
		constexpr std::int64_t past_purse = 5;
		check(sim.send_system_mail(bob_character, "Rich", "More than a purse.", unlimited_stack_cap + past_purse, {},
		                           [&rich_landed](bool landed) { rich_landed = landed; }) &&
		          bob.mail.size() == 2 && bob.mail[0].gold == unlimited_stack_cap && bob.mail[1].gold == past_purse,
		      "mail system: more gold than one purse holds goes as several letters, none past the purse cap");
		const std::vector<write_unit> rich = units_of(unit_mail_system);
		if (!rich.empty() && rich.back().on_refused)
		{
			rich.back().on_refused();
		}
		const std::int64_t rich_first = bob.mail.empty() ? 0 : bob.mail.front().id;
		sim.settle_mail_letter({bob_character}, rich_first);
		sim.settle_mail_letter({bob_character}, rich_first + 1); // the refused one: its settle read still runs
		check(rich_landed == false && bob.mail.size() == 1 && sim.m_mail_system_batches.empty(),
		      "mail system: one refused letter tells the caller false, once");
		bob.mail.clear();

		// --- the 100 shown, oldest first ---
		for (std::size_t count = 0; count < over_shown; ++count)
		{
			mail_letter_record filler;
			filler.id = static_cast<std::int64_t>(count) + 1;
			filler.sent_at = static_cast<std::int64_t>(count);
			bob.mail.push_back(filler);
		}
		bob_mark = mark_of(bob);
		sim.send_mail_inbox(bob);
		const std::vector<net::message> lists = received(bob, bob_mark, net::message_id::mail_inbox);
		const std::optional<net::mail_inbox> listed = lists.size() == 1 ? net::mail_inbox::deserialize(lists[0]) : std::nullopt;
		check(listed.has_value() && listed->total_count == over_shown && listed->letters.size() == net::max_mail_shown &&
		          listed->letters.front().letter_id == 1 && listed->letters.back().letter_id == net::max_mail_shown,
		      "mail inbox: 120 held show the oldest 100, the total says 120");
		bob.mail.clear();

		// --- the expiry sweep ---
		hold(alice, spare_row_id_base + 30, sword, 1, location_inventory);
		hold(alice, spare_row_id_base + 31, sword, 1, location_inventory);
		send(alice, letter_to("Bob", {spare_row_id_base + 30, spare_row_id_base + 31}, 0));
		mail_letter_record* expiring = bob.mail.empty() ? nullptr : &bob.mail.back();
		const std::int64_t expiring_id = expiring != nullptr ? expiring->id : 0;
		const std::int64_t cutoff = expiring != nullptr ? *expiring->expires_at + 1 : 0;
		stored_mail_expiry swept;
		if (expiring != nullptr)
		{
			swept.letters.push_back(*expiring);
			swept.letters.back().attachments.clear();
			for (const mail_attachment& attached : expiring->attachments)
			{
				stored_mail_attachment row;
				row.letter_id = expiring_id;
				row.item.row_id = static_cast<std::int64_t>(attached.item.id);
				row.item.uiid = static_cast<item_uiid>(attached.item.uiid);
				row.item.item_id = attached.item.item_id;
				row.item.quantity = 1;
				swept.attachments.push_back(row);
			}
		}
		sim.finish_mail_expiry(swept, cutoff, sim.m_write_serial);
		check(bob.mail.size() == 1, "mail expiry: a letter whose unit is still pending waits for the next sweep");
		sim.settle_mail_letter({bob_character}, expiring_id);
		check(take(bob, expiring_id, spare_row_id_base + 30) == net::mail_reason::ok,
		      "mail expiry: (a take racing the sweep lands first)");
		sim.finish_mail_expiry(swept, cutoff, sim.m_write_serial);
		check(bob.mail.size() == 1,
		      "mail expiry: an online holder's letter with a take in flight waits for the next sweep");
		land_takes();
		alice.mail.clear();
		sim.finish_mail_expiry(swept, cutoff, sim.m_write_serial);
		check(bob.mail.empty() && alice.mail.size() == 1 && alice.mail.front().id == expiring_id &&
		          alice.mail.front().is_returned && alice.mail.front().attachments.size() == 1 &&
		          alice.mail.front().attachments.front().item.id == spare_row_id_base + 31,
		      "mail expiry: an online holder's expired letter goes home with what the session still holds, not what the "
		      "read saw");
		sim.finish_mail_expiry(swept, cutoff, sim.m_write_serial);
		check(alice.mail.size() == 1, "mail expiry: a letter already returned is not returned twice");
		alice.mail.clear();
		// the sender gone: kept by the holder, expiring no more
		mail_letter_record orphan;
		orphan.id = 4343;
		orphan.holder_character_id = bob_character;
		orphan.expires_at = 10;
		orphan.attachments.push_back(mail_attachment{});
		bob.mail.push_back(orphan);
		stored_mail_expiry orphaned;
		orphaned.letters.push_back(orphan);
		orphaned.letters.back().attachments.clear();
		sim.finish_mail_expiry(orphaned, sweep_cutoff, sim.m_write_serial);
		const std::vector<write_unit> keeps = units_of(unit_mail_keep);
		check(bob.mail.size() == 1 && !bob.mail.front().expires_at.has_value() && !keeps.empty() &&
		          keeps.back().ops.front().values.at("expires_at") == hb::shared::db::value{nullptr} &&
		          erase(bob, orphan.id) == net::mail_reason::take_attachments_first,
		      "mail expiry: a letter whose sender is gone stays with its holder, stops expiring, and cannot be deleted "
		      "until emptied");
		bob.mail.clear();
		// an offline holder: the read is the truth, the online sender receives it
		mail_letter_record offline;
		offline.id = 4444;
		offline.holder_character_id = offline_character;
		offline.sender_character_id = alice_character;
		offline.sender_account_id = alice_account;
		offline.sender_name = "Alice";
		offline.expires_at = 10;
		stored_mail_expiry offline_swept;
		offline_swept.letters.push_back(offline);
		// The sweep read the letter, then the holder took its gold and left before the completion: that read is stale.
		constexpr std::int64_t stale_gold = 50000;
		mail_letter_record stale = offline;
		stale.id = 4446;
		stale.gold = stale_gold;
		stored_mail_expiry stale_swept;
		stale_swept.letters.push_back(stale);
		const std::uint64_t stale_sweep = sim.m_write_serial;
		static_cast<void>(sim.enqueue_mail_unit(
			single_statement_unit(unit_mail_open, mail_letter_update(stale.id, {{"gold", std::int64_t{0}}})),
			{offline_character}, {}, 0));
		const std::size_t returns_stale = units_of(unit_mail_return).size();
		sim.m_mail_expiry_more = false;
		sim.finish_mail_expiry(stale_swept, sweep_cutoff, stale_sweep);
		check(units_of(unit_mail_return).size() == returns_stale && alice.mail.empty() && !sim.m_mail_expiry_more &&
		          sim.m_mail_written.contains(offline_character),
		      "mail expiry: an offline holder written after the sweep's read is skipped (no stale 50000 gold reaches the "
		      "sender), and read again at the next interval, not the next poll");
		const std::size_t returns_before = units_of(unit_mail_return).size();
		sim.finish_mail_expiry(offline_swept, sweep_cutoff, sim.m_write_serial);
		check(alice.mail.size() == 1 && alice.mail.front().id == 4444 && alice.mail.front().is_returned &&
		          units_of(unit_mail_return).size() == returns_before + 1 &&
		          sim.m_character_last_write.contains(offline_character),
		      "mail expiry: an offline holder's letter is returned by the table alone and lands with the online sender");
		alice.mail.clear();
		// a holder whose load is in flight is left for the next sweep
		mail_letter_record unloaded = offline;
		unloaded.id = 4445;
		unloaded.holder_character_id = dan_character;
		dan.mail_loaded = false;
		stored_mail_expiry unloaded_swept;
		unloaded_swept.letters.push_back(unloaded);
		const std::size_t returns_unloaded = units_of(unit_mail_return).size();
		sim.finish_mail_expiry(unloaded_swept, sweep_cutoff, sim.m_write_serial);
		check(units_of(unit_mail_return).size() == returns_unloaded && alice.mail.empty(),
		      "mail expiry: a holder whose inbox load is in flight is skipped this sweep");
		stored_mail_expiry failed_sweep;
		failed_sweep.read_failed = true;
		sim.m_mail_expiry_in_flight = true;
		sim.finish_mail_expiry(failed_sweep, sweep_cutoff, sim.m_write_serial);
		check(!sim.m_mail_expiry_in_flight, "mail expiry: a failed read frees the sweep for the next interval");

		// --- the load and its arrivals ---
		hold(dan, spare_row_id_base + 40, sword, 1, location_inventory);
		const std::size_t dan_load_mark = mark_of(dan);
		sim.send_system_mail(dan_character, "Arrived", "While loading.", 5, {});
		check(dan.mail_arrivals.size() == 1 && dan.mail.empty() && last_unread(dan, dan_load_mark) == std::nullopt,
		      "mail load: a letter landing while the load is in flight waits in the arrivals, nothing sent yet");
		stored_mail_inbox stored;
		mail_letter_record stored_old;
		stored_old.id = 10;
		stored_old.holder_character_id = dan_character;
		stored_old.sent_at = 1;
		stored_old.is_read = true;
		mail_letter_record stored_new = stored_old;
		stored_new.id = 11;
		stored_new.sent_at = 2;
		stored_new.is_read = false;
		stored.letters = {stored_new, stored_old};
		stored_mail_attachment stored_row;
		stored_row.letter_id = 11;
		stored_row.item.row_id = static_cast<std::int64_t>(spare_row_id_base + 40); // also (wrongly) a bag row
		stored_row.item.item_id = sword_id;
		stored_row.item.quantity = 1;
		stored.attachments = {stored_row};
		sim.finish_mail_load(dan_character, stored);
		check(dan.mail_loaded && dan.mail.size() == 3 && dan.mail[0].id == 10 && dan.mail[1].id == 11 &&
		          dan.mail[1].attachments.size() == 1 && dan.mail[1].attachments[0].item.current_durability == sword_durability &&
		          dan.mail_arrivals.empty() && !holds(dan, spare_row_id_base + 40) && last_unread(dan, dan_load_mark) == 2,
		      "mail load: stored letters and arrivals merge oldest first, a row both in a letter and the bag stays with the "
		      "letter, and the unread count goes out");
		dan.mail_loaded = false;
		dan.mail_load_attempts = 0;
		stored_mail_inbox failed_load;
		failed_load.read_failed = true;
		sim.finish_mail_load(dan_character, failed_load);
		check(!dan.mail_loaded && dan.mail_load_attempts == 1, "mail load: a failed read is read again, not taken as empty");
		dan.mail_loaded = true;

		// --- the lookup's completion ---
		sim.m_self_test_mailbox_in_reach = true;
		const auto finish = [&](const mail_lookup_result& found, const net::mail_send_request& request)
		{
			const std::size_t mark = mark_of(alice);
			const std::size_t in_flight = sim.m_mail_sends.size();
			sim.finish_mail_lookup(alice_character, request, found);
			const std::optional<net::mail_result> answer = last_result(alice, mark);
			if (!answer.has_value() && sim.m_mail_sends.size() == in_flight + 1)
			{
				return std::optional<net::mail_reason>(net::mail_reason::ok);
			}
			return answer.has_value() ? std::optional<net::mail_reason>(answer->reason) : std::nullopt;
		};
		const auto aresden_side = static_cast<std::uint8_t>(game::faction::aresden);
		const auto elvine_side = static_cast<std::uint8_t>(game::faction::elvine);
		const net::mail_send_request offline_letter = letter_to("Olly", {}, 0);
		mail_lookup_result olly{false, offline_character, offline_account, "Olly", aresden_side, false, 0};
		mail_lookup_result olly_elvine = olly;
		olly_elvine.target_side = elvine_side;
		mail_lookup_result olly_ignoring = olly;
		olly_ignoring.ignores_sender = true;
		mail_lookup_result olly_full = olly;
		olly_full.player_letters = net::max_mail_player_letters;
		check(finish(mail_lookup_result{true}, offline_letter) == net::mail_reason::try_again &&
		          finish(mail_lookup_result{}, offline_letter) == net::mail_reason::no_such_character &&
		          finish(olly_elvine, offline_letter) == net::mail_reason::other_faction &&
		          finish(olly_ignoring, offline_letter) == net::mail_reason::cannot_receive &&
		          finish(olly_full, offline_letter) == net::mail_reason::inbox_full,
		      "mail lookup: a failed read is try_again, no row no_such_character, then faction, ignore and the 30 from "
		      "the read");
		const std::size_t offline_sends = units_of(unit_mail_send).size();
		const std::int64_t offline_gold = gold_of(alice);
		check(finish(olly, offline_letter) == net::mail_reason::ok && units_of(unit_mail_send).size() == offline_sends + 1 &&
		          gold_of(alice) == offline_gold - net::mail_postage_gold,
		      "mail lookup: an offline same-faction recipient gets the letter in the table only");
		mail_lookup_result olly_nearly = olly;
		olly_nearly.player_letters = net::max_mail_player_letters - 1;
		check(finish(olly_nearly, offline_letter) == net::mail_reason::inbox_full &&
		          sim.in_flight_player_letters(offline_character) >= 1,
		      "mail lookup: letters to an offline recipient still in flight count against its 30 with the read's");
		mail_lookup_result bob_read = olly;
		bob_read.target_id = bob_character;
		bob_read.target_account_id = bob_account;
		bob_read.target_name = "Bob";
		bob_read.target_side = elvine_side; // stale: the live session says aresden
		bob.mail.clear();
		check(finish(bob_read, letter_to("Bob", {}, 0)) == net::mail_reason::ok && bob.mail.size() == 1,
		      "mail lookup: a recipient who entered during the read is judged and served by its session");
		const std::size_t left_mark = mark_of(alice);
		alice.entered = false;
		sim.finish_mail_lookup(alice_character, offline_letter, olly);
		alice.entered = true;
		check(mark_of(alice) == left_mark, "mail lookup: a sender who left is answered nothing");
		sim.m_self_test_mailbox_in_reach = false;
		const std::size_t away_mark = mark_of(alice);
		sim.finish_mail_lookup(alice_character, offline_letter, olly);
		const std::optional<net::mail_result> away = last_result(alice, away_mark);
		check(away.has_value() && away->reason == net::mail_reason::not_at_mailbox,
		      "mail lookup: a sender who walked off the mailbox meanwhile is not_at_mailbox");

		// --- the buckets ---
		client_session& counter = carl;
		constexpr double bucket_start = 5000.0;
		int sends_allowed = 0;
		for (int ask = 0; ask < mail_send_burst + 2; ++ask)
		{
			sends_allowed += take_mail_send_token(counter, bucket_start) ? 1 : 0;
		}
		const bool send_refilled = !take_mail_send_token(counter, bucket_start + mail_send_refill_seconds / 2.0) &&
		                           take_mail_send_token(counter, bucket_start + mail_send_refill_seconds * 1.5);
		int requests_allowed = 0;
		for (int ask = 0; ask < mail_request_burst + 5; ++ask)
		{
			requests_allowed += take_mail_request_token(counter, bucket_start) ? 1 : 0;
		}
		check(sends_allowed == mail_send_burst && send_refilled && requests_allowed == mail_request_burst &&
		          take_mail_request_token(counter, bucket_start + mail_request_refill_seconds),
		      "mail buckets: three sends then one per 10 s; ten requests then two per second");
		const std::size_t dropped_mark = mark_of(counter);
		sim.handle_mail_send(counter, letter_to("Bob", {}, 0), bucket_start + mail_send_refill_seconds * 1.6);
		const std::optional<net::mail_result> dropped = last_result(counter, dropped_mark);
		const std::size_t silent_mark = mark_of(counter);
		net::mail_open_request silent_open;
		silent_open.letter_id = 1;
		constexpr double bucket_refilled = bucket_start + later_seconds; // long enough to fill the bucket again
		for (int ask = 0; ask < mail_request_burst + 1; ++ask)
		{
			sim.handle_mail_open(counter, silent_open, bucket_refilled); // each answered not_at_mailbox, past the bucket
		}
		const std::vector<net::message> opens = received(counter, silent_mark, net::message_id::mail_result);
		check(dropped.has_value() && dropped->reason == net::mail_reason::try_again &&
		          opens.size() == static_cast<std::size_t>(mail_request_burst),
		      "mail buckets: a dropped send answers try_again; an open past the bucket is dropped silently");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
