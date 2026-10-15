#include "world_runtime.h"

#include "shared/net/protocol.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0399: the entity motion bundle's self-tests - the wire, the connection's batch rules, and the world's ordering.
// Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_motion_bundle_wire()
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t stepper_id = 0x01020304;
		constexpr std::uint32_t stopper_id = 7;
		constexpr std::uint32_t turner_id = 8;
		constexpr std::int16_t step_x = -3;
		constexpr std::int16_t step_y = 300;
		constexpr std::uint8_t step_direction = 5;
		constexpr std::uint8_t turn_direction = 7;
		// op = kind | running << 2 | direction << 3: the step 0 | 4 | 5 << 3, the stop 1, the turn 2 | 7 << 3
		constexpr std::uint8_t expected_step_op = 0x2C;
		constexpr std::uint8_t expected_stop_op = 0x01;
		constexpr std::uint8_t expected_turn_op = 0x3A;
		// the whole bundle written out byte by byte: id, count, then each entry little-endian (-3 is 0xFFFD, 300 0x012C)
		constexpr std::array<std::uint8_t, 22> expected_bytes = {
			0x00, 0x02, 3,
			expected_step_op, 0x04, 0x03, 0x02, 0x01, 0xFD, 0xFF, 0x2C, 0x01,
			expected_stop_op, 7, 0, 0, 0,
			expected_turn_op, 8, 0, 0, 0};
		constexpr std::uint8_t reserved_kind_op = 0x03;
		constexpr std::uint8_t high_bit_op = 0x41; // a stop with bit 6 set
		constexpr std::uint8_t bundle_id_low = 0x00;
		constexpr std::uint8_t bundle_id_high = 0x02;

		net::entity_motion_bundle sample;
		sample.entries.push_back({net::motion_kind::step, stepper_id, step_x, step_y, step_direction, true});
		sample.entries.push_back({net::motion_kind::stop, stopper_id, 0, 0, 0, false});
		sample.entries.push_back({net::motion_kind::turn, turner_id, 0, 0, turn_direction, false});
		const net::message packed = sample.serialize();
		const std::vector<std::uint8_t>& bytes = packed.payload;
		const bool layout = std::equal(bytes.begin(), bytes.end(), expected_bytes.begin(), expected_bytes.end());
		check(layout, "motion bundle: id 0x0200, u8 count, then op + u32 id (+ i16 x, i16 y for a step), 22 bytes");
		const std::optional<net::entity_motion_bundle> read_back = net::entity_motion_bundle::deserialize(packed);
		check(read_back.has_value() && read_back->entries == sample.entries,
		      "motion bundle: a step, a stop and a turn round-trip field for field");

		const auto refused = [](std::vector<std::uint8_t> payload)
		{
			net::message raw;
			raw.payload = std::move(payload);
			return !net::entity_motion_bundle::deserialize(raw).has_value();
		};
		const auto stops = [&](std::size_t count, std::uint8_t op)
		{
			std::vector<std::uint8_t> payload = {bundle_id_low, bundle_id_high, static_cast<std::uint8_t>(count)};
			for (std::size_t i = 0; i < count; ++i)
			{
				payload.insert(payload.end(), {op, 1, 0, 0, 0});
			}
			return payload;
		};
		check(!refused(stops(net::max_motion_bundle_entries, expected_stop_op)),
		      "motion bundle: a full bundle of 128 entries reads");
		check(refused(stops(0, expected_stop_op)), "motion bundle: count 0 is refused");
		check(refused(stops(net::max_motion_bundle_entries + 1, expected_stop_op)), "motion bundle: count 129 is refused");
		check(refused(stops(1, reserved_kind_op)), "motion bundle: the reserved kind 3 is refused");
		check(refused(stops(1, high_bit_op)), "motion bundle: an op with bit 6 or 7 set is refused");
		std::vector<std::uint8_t> truncated = bytes;
		truncated.pop_back();
		check(refused(truncated), "motion bundle: a short last entry is refused");
		std::vector<std::uint8_t> trailing = bytes;
		trailing.push_back(0);
		check(refused(trailing), "motion bundle: a trailing byte is refused");
		std::vector<std::uint8_t> other_id = bytes;
		other_id[1] = 0;
		check(refused(other_id), "motion bundle: another message id is refused");

		net::entity_motion_bundle oversized;
		oversized.entries.assign(net::max_motion_bundle_entries + 1, {net::motion_kind::stop, 1, 0, 0, 0, false});
		const std::optional<net::entity_motion_bundle> capped =
			net::entity_motion_bundle::deserialize(oversized.serialize());
		check(capped.has_value() && capped->entries.size() == net::max_motion_bundle_entries,
		      "motion bundle: serialize never writes more than 128 entries");
		return check.ok();
	}

	bool world_runtime::self_test_motion_batch_rules()
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::size_t past_cap = 2;
		constexpr std::uint32_t first_id = 1;
		constexpr std::uint32_t vanished_id = 900;
		constexpr std::uint16_t confirm_sequence = 41;

		const auto fresh_session = []()
		{
			return client_session{net::connection(net::tcp_socket{}), false, 0, 0, std::string{},
			                      hb::shared::game::player{}, 0.0};
		};
		const auto step_of = [](std::uint32_t id)
		{
			return net::motion_entry{net::motion_kind::step, id, static_cast<std::int16_t>(id), 0, 0, false};
		};
		const auto bundle_at = [](const std::vector<net::message>& messages, std::size_t at)
		{
			return at < messages.size() ? net::entity_motion_bundle::deserialize(messages[at])
			                            : std::optional<net::entity_motion_bundle>{};
		};

		// 1. The cap: 130 entries become a full bundle and a second one, both in the stream before the one send.
		{
			client_session session = fresh_session();
			std::uint32_t id = first_id;
			for (; id < first_id + net::max_motion_bundle_entries; ++id)
			{
				queue_motion(session.conn, step_of(id));
			}
			check(session.conn.queued_bytes().empty(), "motion batch: 128 entries wait in the open bundle, not the stream");
			for (; id < first_id + net::max_motion_bundle_entries + past_cap; ++id)
			{
				queue_motion(session.conn, step_of(id));
			}
			check(self_test_queued_messages(session, 0).size() == 1,
			      "motion batch: the 129th entry closes the full bundle into the stream and opens the next");
			static_cast<void>(session.conn.flush()); // no socket: it closes the batch, then has nowhere to send
			const std::vector<net::message> sent = self_test_queued_messages(session, 0);
			const std::optional<net::entity_motion_bundle> full = bundle_at(sent, 0);
			const std::optional<net::entity_motion_bundle> rest = bundle_at(sent, 1);
			const bool in_order = full.has_value() && rest.has_value() &&
			                      full->entries.front().object_id == first_id &&
			                      rest->entries.front().object_id == first_id + net::max_motion_bundle_entries;
			check(sent.size() == 2 && full.has_value() && full->entries.size() == net::max_motion_bundle_entries &&
			          rest.has_value() && rest->entries.size() == past_cap && in_order,
			      "motion batch: 130 entries go as 128 + 2, in order, both queued for the same send");
		}

		// 2. Any other message closes the open bundle first.
		{
			client_session session = fresh_session();
			queue_motion(session.conn, step_of(first_id));
			net::entity_vanished gone;
			gone.object_id = vanished_id;
			session.conn.queue_message(gone.serialize());
			queue_motion(session.conn, step_of(first_id + 1));
			session.conn.close_batch();
			const std::vector<net::message> sent = self_test_queued_messages(session, 0);
			const std::optional<net::entity_motion_bundle> before = bundle_at(sent, 0);
			const std::optional<net::entity_motion_bundle> after = bundle_at(sent, 2);
			check(sent.size() == 3 && before.has_value() && before->entries.front().object_id == first_id &&
			          net::peek_message_id(sent[1]) == net::message_id::entity_vanished && after.has_value() &&
			          after->entries.front().object_id == first_id + 1,
			      "motion batch: an ordinary message closes the open bundle before itself");
		}

		// 3. The player's own move answer overtakes the open bundle and leaves it open.
		{
			client_session session = fresh_session();
			queue_motion(session.conn, step_of(first_id));
			net::move_confirm confirm;
			confirm.sequence = confirm_sequence;
			session.conn.queue_overtaking(confirm.serialize());
			const std::size_t after_confirm = self_test_queued_messages(session, 0).size();
			queue_motion(session.conn, step_of(first_id + 1));
			session.conn.close_batch();
			const std::vector<net::message> sent = self_test_queued_messages(session, 0);
			const std::optional<net::entity_motion_bundle> bundle = bundle_at(sent, 1);
			check(after_confirm == 1 && sent.size() == 2 &&
			          net::peek_message_id(sent[0]) == net::message_id::move_confirm && bundle.has_value() &&
			          bundle->entries.size() == 2,
			      "motion batch: move_confirm goes ahead of the open bundle, which keeps gathering");
		}
		return check.ok();
	}

	bool world_runtime::self_test_motion_ordering(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		// the position of the first message with this id, or the list's size when there is none
		const auto index_of = [](const std::vector<net::message>& messages, net::message_id id)
		{
			for (std::size_t i = 0; i < messages.size(); ++i)
			{
				if (net::peek_message_id(messages[i]) == id)
				{
					return i;
				}
			}
			return messages.size();
		};

		constexpr int field_half = 4;
		constexpr int creature_offset = 2;
		constexpr int mover_offset = 3;
		constexpr std::uint32_t observer_id = 71;
		constexpr std::uint32_t mover_id = 72;
		constexpr std::uint32_t creature_guid = creature_guid_base + 71;
		constexpr std::int64_t observer_character = 171;
		constexpr std::int64_t mover_character = 172;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "motion order: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(2); // the sessions are held by reference below
		client_session& observer =
			sim.self_test_enter_player(observer_id, observer_character, found_field->identity, centre.x, centre.y);
		npc& creature = sim.add_npc(
			self_test_creature(creature_guid, found_field->identity.id, centre.x + creature_offset, centre.y), 0.0);

		// 1. Appear, then a step, then a swing: the step's bundle closes before the attack, and after the appear.
		std::size_t mark = observer.conn.queued_bytes().size();
		sim.broadcast_npc_move(creature); // unknown -> it appears (its position rides the appearance)
		sim.self_test_place(creature, centre.x + creature_offset, centre.y + 1);
		sim.broadcast_npc_move(creature); // known -> a step entry, held in the open bundle
		net::attack_event swing;
		swing.attacker_id = creature_guid;
		swing.target_id = observer_id;
		sim.broadcast_attack(swing);
		std::vector<net::message> sent = self_test_queued_messages(observer, mark);
		const std::size_t appeared_at = index_of(sent, net::message_id::entity_appeared);
		const std::size_t bundle_at = index_of(sent, net::message_id::entity_motion_bundle);
		const std::size_t attack_at = index_of(sent, net::message_id::attack_event);
		std::optional<net::entity_motion_bundle> bundle =
			bundle_at < sent.size() ? net::entity_motion_bundle::deserialize(sent[bundle_at]) : std::nullopt;
		check(appeared_at < bundle_at && bundle_at < attack_at && attack_at < sent.size() && bundle.has_value() &&
		          bundle->entries.size() == 1 && bundle->entries[0].object_id == creature_guid &&
		          bundle->entries[0].y == centre.y + 1,
		      "motion order: appear, then the creature's step bundle, then its swing - never the swing first");

		// 2. A player's step and then its vanish: the bundle closes before the vanish.
		client_session& mover =
			sim.self_test_enter_player(mover_id, mover_character, found_field->identity, centre.x - mover_offset, centre.y);
		sim.announce_enter(mover); // the two players see each other
		mark = observer.conn.queued_bytes().size();
		sim.self_test_place(mover, centre.x - mover_offset + 1, centre.y);
		sim.broadcast_move(mover);
		const bool held_until_send = self_test_queued_messages(observer, mark).empty();
		sim.announce_leave(mover, hb::shared::game::entity_vanish_reason::left_view);
		sent = self_test_queued_messages(observer, mark);
		check(held_until_send && sent.size() == 2 &&
		          net::peek_message_id(sent[0]) == net::message_id::entity_motion_bundle &&
		          net::peek_message_id(sent[1]) == net::message_id::entity_vanished,
		      "motion order: a player's step bundle closes before that player's vanish");

		// 3. A player's step leaves on the very next send: no sim tick runs in between.
		sim.announce_enter(mover);
		mark = observer.conn.queued_bytes().size();
		sim.self_test_place(mover, centre.x - mover_offset, centre.y);
		sim.broadcast_move(mover);
		static_cast<void>(observer.conn.flush()); // the service pass's send (no socket: the bytes stay to read)
		sent = self_test_queued_messages(observer, mark);
		bundle = sent.size() == 1 ? net::entity_motion_bundle::deserialize(sent[0]) : std::nullopt;
		check(bundle.has_value() && bundle->entries.size() == 1 && bundle->entries[0].object_id == mover_id &&
		          bundle->entries[0].kind == net::motion_kind::step && bundle->entries[0].x == centre.x - mover_offset,
		      "motion order: a player's step is closed into the stream by the next send, with no tick waited for");
		return check.ok();
	}

	bool world_runtime::self_test_stance_change_at_will()
	{
		hb::shared::util::self_test_checks check;
		constexpr double floor_seconds = stance_change_min_interval_seconds;
		constexpr double start = 100.0;
		constexpr double inside_floor = floor_seconds / 4.0;
		// Request times inside one floor, in quarter-floor steps, so every one lands before the floor passes.
		constexpr double second_step = inside_floor * 2.0;
		constexpr double third_step = inside_floor * 3.0;
		constexpr double between_third_and_floor = inside_floor * 3.5;
		constexpr double after_next_floor = floor_seconds * 2.0;
		// A stale attack arriving just after a Tab, well inside the window an explicit request outranks it.
		constexpr double stale_attack_delay = stance_request_outranks_latch_seconds / 4.0;
		// Applies an accepted request as handle_stance_change would, minus the broadcast.
		const auto request = [](client_session& session, bool combat, double now)
		{
			if (accept_stance_request(session, combat, now))
			{
				session.entity.set_combat_stance(combat);
			}
		};
		const auto flush = [](client_session& session, double now)
		{
			const std::optional<bool> due = take_due_stance(session, now);
			if (due.has_value())
			{
				session.entity.set_combat_stance(*due);
			}
		};

		// 1. STAGGERED AND MID-SWING: neither refuses a stance change any more.
		{
			client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			session.flinch_until = start + 1.0;
			session.last_attack_seconds = start;
			request(session, true, start);
			check(session.entity.is_combat_stance(), "stance: drawn while staggered and mid-swing");
			request(session, false, start + floor_seconds);
			check(!session.entity.is_combat_stance(), "stance: sheathed while still staggered");
		}
		// 2. FLOOD: two requests inside the floor end at the last one, applied once the floor passes.
		{
			client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			request(session, true, start);
			request(session, false, start + inside_floor);
			request(session, true, start + second_step);
			check(session.entity.is_combat_stance() && !session.stance_pending,
			      "stance: a request back to the current pose cancels the held one");
			request(session, false, start + third_step);
			check(session.entity.is_combat_stance() && session.stance_pending, "stance: inside the floor it is held, not dropped");
			flush(session, start + between_third_and_floor);
			check(session.entity.is_combat_stance(), "stance: the held request waits out the floor");
			flush(session, start + floor_seconds);
			check(!session.entity.is_combat_stance() && !session.stance_pending, "stance: the held request lands at the floor");
		}
		// 3. DEAD: a corpse refuses, and a held request does not raise it into a new pose.
		{
			client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			request(session, true, start);
			request(session, false, start + inside_floor);
			session.dead = true;
			flush(session, start + floor_seconds);
			request(session, false, start + after_next_floor);
			check(session.entity.is_combat_stance(), "stance: a corpse keeps its pose");
		}
		// 4. STALE ATTACK: Tab to peace, then an attack sent in combat arrives - the explicit request wins.
		{
			client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			session.entity.set_combat_stance(true);
			request(session, false, start);
			check(!attack_may_latch_stance(session, true, start + stale_attack_delay),
			      "stance: a stale combat attack after a Tab to peace does not redraw the weapon");
			request(session, true, start + inside_floor);
			check(session.stance_pending && !attack_may_latch_stance(session, false, start + after_next_floor),
			      "stance: the latch never overrides or clears a held request");
			client_session idle{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			check(attack_may_latch_stance(idle, true, start),
			      "stance: an attack from peace with no request in play still draws the weapon");
		}
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
