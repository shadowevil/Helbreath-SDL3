#include "world_runtime.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// HB-0562: whispers - the five wire messages, delivery and its echo, the refusals, presence and the chat log queue.
// Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_whispers(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::uint32_t sender_object = 9101;
		constexpr std::uint32_t recipient_object = 9102;
		constexpr std::int64_t sender_character = 9101;
		constexpr std::int64_t recipient_character = 9102;
		constexpr std::uint32_t third_object = 9103;
		constexpr std::int64_t third_character = 9103;
		constexpr std::int64_t gone_character = 9199;
		constexpr std::size_t sessions = 3;
		constexpr std::size_t presence_over_cap = net::max_whisper_presence_names + 1;
		constexpr double later_seconds = 100.0;
		constexpr std::uint8_t elvine_side = static_cast<std::uint8_t>(hb::shared::game::faction::elvine);
		constexpr std::uint8_t in_gm_mode = 1;
		constexpr std::int64_t read_failed = -1; // the facade's failed count
		constexpr std::int64_t no_character = 0;
		constexpr std::int64_t one_character = 1;

		// --- the wire ---
		check(static_cast<int>(net::message_id::whisper_send_request) == 0x020A &&
		          static_cast<int>(net::message_id::whisper_message) == 0x020B &&
		          static_cast<int>(net::message_id::whisper_undelivered) == 0x020C &&
		          static_cast<int>(net::message_id::whisper_presence_query) == 0x020D &&
		          static_cast<int>(net::message_id::whisper_presence) == 0x020E &&
		          static_cast<int>(net::chat_channel::whisper) == 2,
		      "whisper wire: ids 0x020A..0x020E follow 0x0209, and the whisper channel is 2");
		net::whisper_send_request send;
		send.target_name = "Bob";
		send.text = "hello there";
		const std::optional<net::whisper_send_request> send_back = net::whisper_send_request::deserialize(send.serialize());
		check(send_back.has_value() && send_back->target_name == "Bob" && send_back->text == "hello there" &&
		          send.serialize().payload.size() == net::message_id_size + net::character_name_size + sizeof(std::uint16_t) +
		                                                 send.text.size(),
		      "whisper wire: whisper_send_request is a fixed name then a u16-length text");
		net::whisper_message line;
		line.direction = net::whisper_direction::sent;
		line.correspondent_name = "Bob";
		line.correspondent_side = elvine_side;
		line.correspondent_gm = in_gm_mode;
		line.text = "hi";
		const std::optional<net::whisper_message> line_back = net::whisper_message::deserialize(line.serialize());
		check(line_back.has_value() && line_back->direction == net::whisper_direction::sent &&
		          line_back->correspondent_name == "Bob" && line_back->correspondent_side == elvine_side &&
		          line_back->correspondent_gm == in_gm_mode && line_back->text == "hi",
		      "whisper wire: whisper_message round-trips direction, name, side, gm and text");
		net::whisper_undelivered undelivered;
		undelivered.target_name = "Nobody";
		undelivered.reason = net::whisper_undelivered_reason::no_such_character;
		const std::optional<net::whisper_undelivered> undelivered_back =
			net::whisper_undelivered::deserialize(undelivered.serialize());
		check(undelivered_back.has_value() && undelivered_back->target_name == "Nobody" &&
		          undelivered_back->reason == net::whisper_undelivered_reason::no_such_character,
		      "whisper wire: whisper_undelivered round-trips the name and the reason");
		net::whisper_presence_query query;
		query.names = {"Bob", "Carol"};
		const std::optional<net::whisper_presence_query> query_back =
			net::whisper_presence_query::deserialize(query.serialize());
		net::message trailing = query.serialize();
		trailing.payload.push_back(0);
		net::message over_cap = query.serialize();
		over_cap.payload[net::message_id_size] = static_cast<std::uint8_t>(presence_over_cap);
		check(query_back.has_value() && query_back->names == query.names &&
		          !net::whisper_presence_query::deserialize(trailing).has_value() &&
		          !net::whisper_presence_query::deserialize(over_cap).has_value(),
		      "whisper wire: whisper_presence_query round-trips, and refuses trailing bytes or more than 32 names");
		net::whisper_presence presence;
		presence.entries = {{"Bob", 1}, {"Carol", 0}};
		const std::optional<net::whisper_presence> presence_back = net::whisper_presence::deserialize(presence.serialize());
		check(presence_back.has_value() && presence_back->entries == presence.entries,
		      "whisper wire: whisper_presence round-trips every name with its flag");

		// --- delivery ---
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "whisper: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(sessions);
		client_session& sender = sim.self_test_enter_player(sender_object, sender_character, field->identity,
		                                                    field->centre.x, field->centre.y);
		client_session& recipient = sim.self_test_enter_player(recipient_object, recipient_character, field->identity,
		                                                       field->centre.x + 1, field->centre.y);
		sender.name = "Alice";
		sender.account_name = "alice_acct";
		recipient.name = "Bob";
		recipient.account_name = "bob_acct";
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
		const auto undelivered_reason = [&received](const client_session& session, std::size_t mark)
		{
			const std::vector<net::message> found = received(session, mark, net::message_id::whisper_undelivered);
			const std::optional<net::whisper_undelivered> notice =
				found.size() == 1 ? net::whisper_undelivered::deserialize(found[0]) : std::nullopt;
			return notice.has_value() ? std::optional<net::whisper_undelivered_reason>(notice->reason) : std::nullopt;
		};
		double now = 1.0;

		std::size_t sender_mark = mark_of(sender);
		std::size_t recipient_mark = mark_of(recipient);
		sim.m_chat_log_rows.clear();
		sender.dead = true; // the dead may whisper
		net::whisper_send_request to_bob;
		to_bob.target_name = "bOB";
		to_bob.text = "  psst  ";
		sim.handle_whisper(sender, to_bob, now);
		sender.dead = false;
		const std::vector<net::message> got = received(recipient, recipient_mark, net::message_id::whisper_message);
		const std::vector<net::message> echoed = received(sender, sender_mark, net::message_id::whisper_message);
		const std::optional<net::whisper_message> got_line =
			got.size() == 1 ? net::whisper_message::deserialize(got[0]) : std::nullopt;
		const std::optional<net::whisper_message> echo_line =
			echoed.size() == 1 ? net::whisper_message::deserialize(echoed[0]) : std::nullopt;
		check(got_line.has_value() && got_line->direction == net::whisper_direction::received &&
		          got_line->correspondent_name == "Alice" && got_line->text == "psst" && echo_line.has_value() &&
		          echo_line->direction == net::whisper_direction::sent && echo_line->correspondent_name == "Bob" &&
		          echo_line->text == "psst",
		      "whisper: a dead sender reaches the recipient (any case) and gets the echo with the recipient's spelling");
		const bool logged_one = sim.m_chat_log_rows.size() == 1;
		const hb::shared::db::value_row logged = logged_one ? sim.m_chat_log_rows.front() : hb::shared::db::value_row{};
		const auto text_at = [&logged](std::size_t column)
		{
			const std::string* held = column < logged.size() ? std::get_if<std::string>(&logged[column]) : nullptr;
			return held != nullptr ? *held : std::string{};
		};
		constexpr std::size_t from_account_column = 1;
		constexpr std::size_t to_character_column = 4;
		constexpr std::size_t channel_column = 5;
		constexpr std::size_t message_column = 6;
		const std::int64_t* channel_cell =
			logged_one ? std::get_if<std::int64_t>(&logged[channel_column]) : nullptr;
		check(logged_one && logged.size() == chat_messages_shape().columns.size() &&
		          text_at(from_account_column) == "alice_acct" && text_at(to_character_column) == "Bob" &&
		          channel_cell != nullptr && *channel_cell == static_cast<std::int64_t>(net::chat_channel::whisper) &&
		          text_at(message_column) == "psst",
		      "whisper: the delivered line queues one chat_messages row naming both accounts and characters");
		// the writer is never started in the rig, so what the flush enqueued is still in its outgoing queue
		const auto chat_units = [&rig]()
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == job_chat_log)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		const std::size_t units_before = chat_units().size();
		sim.flush_chat_log(now, true);
		const std::vector<write_unit> flushed = chat_units();
		const bool one_more = flushed.size() == units_before + 1;
		const write_unit* landed = one_more ? &flushed.back() : nullptr;
		check(sim.m_chat_log_rows.empty() && landed != nullptr && landed->ops.size() == 1 &&
		          landed->ops.front().kind == write_kind::insert && landed->ops.front().shape == &chat_messages_shape() &&
		          chat_messages_shape().schema == hb::shared::db::schema_kind::logistics,
		      "chat log: a flush hands the queue to the writer as one unit of chat_messages inserts");

		// say and faction rows carry no recipient
		constexpr std::size_t to_account_column = 3;
		sender.entity.set_faction(hb::shared::game::faction::aresden);
		const auto spoke_without_recipient = [&](net::chat_channel channel)
		{
			now += later_seconds;
			sim.m_chat_log_rows.clear();
			net::chat_send_request spoken;
			spoken.channel = channel;
			spoken.text = "hello";
			sim.handle_chat(sender, spoken, now);
			if (sim.m_chat_log_rows.size() != 1)
			{
				return false;
			}
			const hb::shared::db::value_row& row = sim.m_chat_log_rows.front();
			const std::int64_t* stored = std::get_if<std::int64_t>(&row[channel_column]);
			return std::holds_alternative<std::nullptr_t>(row[to_account_column]) &&
			       std::holds_alternative<std::nullptr_t>(row[to_character_column]) && stored != nullptr &&
			       *stored == static_cast<std::int64_t>(channel);
		};
		check(spoke_without_recipient(net::chat_channel::say) && spoke_without_recipient(net::chat_channel::faction),
		      "chat log: say and faction rows queue with NULL to_account and to_character");

		// a full queue goes at once, without waiting for the timer
		sim.m_chat_log_rows.clear();
		sim.m_chat_log_flushed_seconds = now; // the timer has just run
		const std::size_t units_before_burst = chat_units().size();
		for (std::size_t line_index = 0; line_index < chat_log_flush_rows; ++line_index)
		{
			sim.log_chat_line(sender, net::chat_channel::say, "burst", nullptr);
		}
		const std::vector<write_unit> burst = chat_units();
		check(sim.m_chat_log_rows.empty() && burst.size() == units_before_burst + 1 &&
		          burst.back().ops.size() == chat_log_flush_rows,
		      "chat log: the 256th queued line flushes the whole queue at once as one unit");

		// The offline read needs hb_player, which a world-only self-test boot never creates, so the rig cannot answer
		// it; only its verdict is checked here, the round trip is not covered by this test.
		check(whisper_lookup_reason(no_character) == net::whisper_undelivered_reason::no_such_character &&
		          whisper_lookup_reason(one_character) == net::whisper_undelivered_reason::not_online &&
		          whisper_lookup_reason(read_failed) == net::whisper_undelivered_reason::not_online,
		      "whisper: the lookup's verdict - no row is no_such_character; a row, or a failed read, is not_online");

		now += later_seconds;
		sender_mark = mark_of(sender);
		net::whisper_send_request to_self;
		to_self.target_name = "ALICE";
		to_self.text = "me";
		sim.handle_whisper(sender, to_self, now);
		check(undelivered_reason(sender, sender_mark) == net::whisper_undelivered_reason::to_self,
		      "whisper: a whisper to yourself is to_self");

		now += later_seconds;
		sender_mark = mark_of(sender);
		net::whisper_send_request bad_name;
		bad_name.target_name = "no one!";
		bad_name.text = "hi";
		sim.handle_whisper(sender, bad_name, now);
		check(undelivered_reason(sender, sender_mark) == net::whisper_undelivered_reason::no_such_character,
		      "whisper: a name outside the name rule is no_such_character without a read");

		now += later_seconds;
		sender_mark = mark_of(sender);
		recipient_mark = mark_of(recipient);
		net::whisper_send_request command_line;
		command_line.target_name = "Bob";
		command_line.text = "/gm on";
		sim.handle_whisper(sender, command_line, now);
		const std::vector<net::message> refused = received(sender, sender_mark, net::message_id::chat_rejected);
		const std::optional<net::chat_rejected> refusal =
			refused.size() == 1 ? net::chat_rejected::deserialize(refused[0]) : std::nullopt;
		check(refusal.has_value() && refusal->reason == net::chat_reject::command_as_chat &&
		          received(recipient, recipient_mark, net::message_id::whisper_message).empty(),
		      "whisper: the chat text gates apply (a '/' line is refused and reaches nobody)");

		now += later_seconds;
		sender_mark = mark_of(sender);
		net::chat_send_request whisper_as_chat;
		whisper_as_chat.channel = net::chat_channel::whisper;
		whisper_as_chat.text = "hi";
		sim.handle_chat(sender, whisper_as_chat, now);
		const std::vector<net::message> chat_refused = received(sender, sender_mark, net::message_id::chat_rejected);
		const std::optional<net::chat_rejected> chat_refusal =
			chat_refused.size() == 1 ? net::chat_rejected::deserialize(chat_refused[0]) : std::nullopt;
		check(chat_refusal.has_value() && chat_refusal->reason == net::chat_reject::bad_channel,
		      "whisper: chat_send_request still refuses channel 2 as bad_channel");

		// --- /r and /reply (HB-0634) ---
		client_session& third = sim.self_test_enter_player(third_object, third_character, field->identity,
		                                                   field->centre.x - 1, field->centre.y);
		third.name = "Carol";
		third.account_name = "carol_acct";
		const auto replied_to = [&](client_session& replier, client_session& target)
		{
			now += later_seconds;
			sim.m_now_seconds = now;
			const std::size_t target_mark = mark_of(target);
			const chat_commands::chat_command_result result = sim.reply_whisper(replier.character_id, "back");
			const std::vector<net::message> got_reply = received(target, target_mark, net::message_id::whisper_message);
			const std::optional<net::whisper_message> reply_line =
				got_reply.size() == 1 ? net::whisper_message::deserialize(got_reply[0]) : std::nullopt;
			const std::vector<std::string> want{std::string(reply_ok_key), target.name};
			return result.code == net::chat_command_notice::ok && result.args == want && reply_line.has_value() &&
			       reply_line->correspondent_name == replier.name && reply_line->text == "back";
		};
		now += later_seconds;
		sim.m_now_seconds = now;
		const chat_commands::chat_command_result nobody = sim.reply_whisper(sender.character_id, "hi");
		check(nobody.code == net::chat_command_notice::command_failed &&
		          nobody.args == std::vector<std::string>{std::string(reply_fail_none_key)},
		      "reply: with no whisper received, /r fails with chatcmd.reply.fail.none and sends nothing");
		check(replied_to(recipient, sender), "reply: /r reaches the last whisperer, who gets the line from the replier");
		now += later_seconds;
		sim.handle_whisper(third, to_bob, now);
		const std::size_t alice_mark = mark_of(sender);
		check(replied_to(recipient, third) && received(sender, alice_mark, net::message_id::whisper_message).empty(),
		      "reply: a newer whisper replaces the reply target");
		third.character_id = gone_character; // Carol logs off: no session carries her character any more
		now += later_seconds;
		sim.m_now_seconds = now;
		const chat_commands::chat_command_result offline = sim.reply_whisper(recipient.character_id, "hi");
		third.character_id = third_character;
		check(offline.code == net::chat_command_notice::command_failed &&
		          offline.args == std::vector<std::string>{std::string(reply_fail_offline_key), "Carol"},
		      "reply: a reply target gone offline fails with chatcmd.reply.fail.offline naming them");
		now += later_seconds;
		sim.m_now_seconds = now;
		const chat_commands::chat_command_result gated = sim.reply_whisper(recipient.character_id, "/gm on");
		check(gated.code == net::chat_command_notice::bad_value &&
		          gated.args == std::vector<std::string>{std::string(reply_message_name_key), "/gm on"},
		      "reply: the whisper text gates refuse the message as a bad value");

		// --- presence ---
		sender_mark = mark_of(sender);
		net::whisper_presence_query asked;
		asked.names = {"bob", "Ghost"};
		sim.handle_whisper_presence_query(sender, asked, now);
		const std::vector<net::message> answered = received(sender, sender_mark, net::message_id::whisper_presence);
		const std::optional<net::whisper_presence> answer =
			answered.size() == 1 ? net::whisper_presence::deserialize(answered[0]) : std::nullopt;
		const std::vector<net::whisper_presence_entry> expected = {{"bob", 1}, {"Ghost", 0}};
		check(answer.has_value() && answer->entries == expected,
		      "whisper presence: each asked name comes back as asked, online or not");
		sender_mark = mark_of(sender);
		for (int ask = 0; ask < presence_query_burst; ++ask)
		{
			sim.handle_whisper_presence_query(sender, asked, now);
		}
		check(received(sender, sender_mark, net::message_id::whisper_presence).size() ==
		          static_cast<std::size_t>(presence_query_burst - 1),
		      "whisper presence: its own bucket drops the excess silently");

		// --- the chat log purge (R47) ---
		constexpr std::int64_t purge_cutoff = 1'700'000'000;
		constexpr std::int64_t small_backlog = 2'500;
		const auto purging = [](std::int64_t backlog, std::int64_t fail_on_batch, int& batches, bool& shaped)
		{
			return [backlog, fail_on_batch, &batches, &shaped](const hb::shared::db::less_than& range,
			                                                   const hb::shared::db::delete_batch& batch) mutable
			{
				const std::vector<std::string> want_order{"sent_at", "id"};
				shaped = shaped && range.column == "sent_at" && range.bound == purge_cutoff &&
				         batch.limit == chat_log_purge_batch_rows && batch.order == want_order;
				if (++batches == fail_on_batch)
				{
					return std::int64_t{-1};
				}
				const std::int64_t taken = std::min<std::int64_t>(backlog, static_cast<std::int64_t>(batch.limit));
				backlog -= taken;
				return taken;
			};
		};
		int batches = 0;
		bool shaped = true;
		const chat_purge_pass small = run_chat_purge_pass(purge_cutoff, purging(small_backlog, 0, batches, shaped));
		constexpr int small_batches = 4; // 1000 + 1000 + 500 + the 0 that ends it
		check(shaped && !small.failed && !small.more && small.rows == small_backlog && batches == small_batches,
		      "chat purge: sent_at < cutoff in batches of 1000 ordered sent_at, id, looping until a batch deletes 0");
		batches = 0;
		constexpr std::int64_t huge_backlog = 1'000'000;
		const chat_purge_pass capped = run_chat_purge_pass(purge_cutoff, purging(huge_backlog, 0, batches, shaped));
		check(!capped.failed && capped.more && batches == chat_log_purge_batches_per_pass &&
		          capped.rows == static_cast<std::int64_t>(chat_log_purge_batch_rows) * chat_log_purge_batches_per_pass,
		      "chat purge: a pass stops at its batch cap and says a backlog is left");
		batches = 0;
		constexpr std::int64_t failing_batch = 2;
		const chat_purge_pass broken =
			run_chat_purge_pass(purge_cutoff, purging(huge_backlog, failing_batch, batches, shaped));
		check(broken.failed && !broken.more && batches == failing_batch &&
		          broken.rows == static_cast<std::int64_t>(chat_log_purge_batch_rows),
		      "chat purge: a failed batch ends the pass as failed");

		// the tick side: one pass in flight at a time, a backlog brings the next one forward. The rig's writer never
		// starts and is scripted, so these queued passes never run against a database and never complete on their own.
		sim.m_chat_log_purge_started = false;
		sim.m_chat_log_purge_in_flight = false;
		sim.purge_old_chat_messages(now);
		check(sim.m_chat_log_purge_in_flight && sim.m_chat_log_purge_started,
		      "chat purge: the first poll queues a pass on the writer");
		const double queued_at = sim.m_chat_log_purged_seconds;
		sim.purge_old_chat_messages(now + chat_log_purge_stale_seconds - 1.0); // still inside the stale timeout
		check(sim.m_chat_log_purged_seconds == queued_at, "chat purge: no second pass while one is in flight");
		sim.finish_chat_purge(sim.m_chat_log_purge_pass_id, capped, 0.0);
		sim.purge_old_chat_messages(now + chat_log_purge_backlog_seconds + 1.0);
		check(sim.m_chat_log_purge_in_flight && sim.m_chat_log_purged_seconds > queued_at,
		      "chat purge: a backlog's next pass runs seconds later, not an hour");
		const double backlog_at = sim.m_chat_log_purged_seconds;
		sim.finish_chat_purge(sim.m_chat_log_purge_pass_id, small, 0.0);
		sim.purge_old_chat_messages(backlog_at + chat_log_purge_backlog_seconds + 1.0);
		check(!sim.m_chat_log_purge_in_flight && sim.m_chat_log_purged_seconds == backlog_at,
		      "chat purge: once clear, the next pass waits the hour");

		// a pass whose completion never comes is presumed lost after the stale timeout and replaced
		const double lost_at = backlog_at + chat_log_purge_seconds + 1.0;
		sim.purge_old_chat_messages(lost_at);
		const std::uint64_t lost_id = sim.m_chat_log_purge_pass_id;
		sim.purge_old_chat_messages(lost_at + chat_log_purge_stale_seconds - 1.0);
		check(sim.m_chat_log_purge_in_flight && sim.m_chat_log_purge_pass_id == lost_id,
		      "chat purge: a pass still inside the stale timeout keeps its flag");
		sim.purge_old_chat_messages(lost_at + chat_log_purge_stale_seconds);
		const std::uint64_t replacement_id = sim.m_chat_log_purge_pass_id;
		check(sim.m_chat_log_purge_in_flight && replacement_id == lost_id + 1 &&
		          sim.m_chat_log_purged_seconds == lost_at + chat_log_purge_stale_seconds,
		      "chat purge: past the stale timeout a lost pass is replaced at once");
		sim.finish_chat_purge(lost_id, capped, 0.0);
		check(sim.m_chat_log_purge_in_flight && !sim.m_chat_log_purge_more,
		      "chat purge: the lost pass's late completion leaves the replacement's flags alone");
		chat_purge_pass threw;
		threw.failed = true;
		sim.finish_chat_purge(replacement_id, threw, 0.0);
		check(!sim.m_chat_log_purge_in_flight, "chat purge: a failed completion clears the in-flight flag");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
