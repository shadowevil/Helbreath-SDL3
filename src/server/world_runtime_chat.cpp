#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/character_creation.h"
#include "shared/game/chat_command_parse.h"
#include "shared/game/rich_text_parse.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's chat: speaking gates, jumbling, broadcast, whispers and the chat log.
// Members declared in world_runtime.h.

namespace hb::server
{

	// --- chat (.claude/design/plans/completed/chat_system.md) ---

	void world_runtime::handle_chat(client_session& session, const hb::shared::net::chat_send_request& request,
	                                double now)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		// Every rejection is logged and noticed to the speaker. The client mirrors these rules, so a notice that
		// arrives proves a client gate is missing.
		if (request.channel != net::chat_channel::say && request.channel != net::chat_channel::faction)
		{
			// a raw wire byte, so an unknown value must never reach the routing; whisper has its own message
			log::debug("chat dropped from '{}': unknown channel {}", session.name,
			           static_cast<std::uint8_t>(request.channel));
			reject_chat(session, net::chat_reject::bad_channel);
			return;
		}
		std::string_view trimmed;
		if (const std::optional<net::chat_reject> refused = check_chat_text(request.text, trimmed))
		{
			log::debug("chat dropped from '{}': text gate {}", session.name, static_cast<int>(*refused));
			reject_chat(session, *refused);
			return;
		}
		std::vector<std::uint32_t> links;
		const std::optional<std::string> linked = keep_owned_chat_links(session, trimmed, links);
		if (!linked.has_value())
		{
			log::debug("chat dropped from '{}': nothing left once its unowned item links were stripped", session.name);
			reject_chat(session, net::chat_reject::empty);
			return;
		}
		// --- who may speak (strongest gate first) ---
		if (session.dead)
		{
			// A dead player says nothing on any channel (user, 2026-09-04); the client mirrors it with a DEAD chip.
			log::debug("chat dropped from '{}': a dead player may not speak on any channel", session.name);
			reject_chat(session, net::chat_reject::dead);
			return;
		}
		const game::faction side = session.entity.get_faction();
		// HB-0479: a speaker in GM mode may use the faction channel whatever their side, and everyone hears it
		if (request.channel == net::chat_channel::faction && side == game::faction::traveler && !session.gm_mode)
		{
			// a traveler reads both faction channels and speaks on neither; the client already says so
			log::debug("chat dropped from '{}': a traveler may not speak on the faction channel", session.name);
			reject_chat(session, net::chat_reject::no_faction);
			return;
		}
		if (!take_chat_token(session, now))
		{
			log::debug("chat dropped from '{}': rate limited (1 line per {}s, burst {})", session.name,
			           m_chat_tuning.rate_period_seconds, m_chat_tuning.rate_burst);
			reject_chat(session, net::chat_reject::rate_limited);
			return;
		}
		net::chat_message line;
		line.speaker_id = session.entity.id(); // always the real entity id - a receiver that does not know
		                                       // it simply draws no bubble
		line.speaker_name = session.name;      // RAW: server-authored content is never localized on the wire
		line.channel = request.channel;
		line.speaker_side = static_cast<std::uint8_t>(side);
		line.speaker_gm = announced_gm_mode(session);
		line.text = *linked; // shortcodes stay unresolved - substitution is a client render step
		broadcast_chat(session, line, links);
		log_chat_line(session, request.channel, line.text, nullptr);
	}

	std::optional<hb::shared::net::chat_reject> world_runtime::check_chat_text(std::string_view raw_text,
	                                                                          std::string_view& trimmed)
	{
		namespace net = hb::shared::net;
		// HB-0481: the wire allows markers on top of the visible cap; the cap itself counts visible characters
		const std::size_t visible_chars =
			hb::shared::game::rich_text::visible_length(raw_text, hb::shared::game::rich_text::typed_syntax);
		if (raw_text.size() > net::chat_wire_text_size || visible_chars > net::chat_text_size)
		{
			return net::chat_reject::too_long;
		}
		trimmed = trim_chat_text(raw_text);
		if (trimmed.empty())
		{
			return net::chat_reject::empty;
		}
		if (trimmed.front() == hb::shared::game::chat_command_prefix)
		{
			// A command line is never delivered, whatever follows the '/' (HB-0478).
			return net::chat_reject::command_as_chat;
		}
		for (const char raw : trimmed)
		{
			const auto byte = static_cast<std::uint8_t>(raw);
			if (byte < hb::shared::ascii::printable_first || byte > hb::shared::ascii::printable_last)
			{
				return net::chat_reject::not_printable;
			}
		}
		return std::nullopt;
	}

	void world_runtime::reject_chat(client_session& session, hb::shared::net::chat_reject reason)
	{
		hb::shared::net::chat_rejected notice;
		notice.reason = reason;
		// The speaker only: broadcasting a refusal would amplify a spammer. No text; the client has it.
		session.conn.queue_message(notice.serialize());
	}

	std::string world_runtime::jumble_chat_text(std::string_view text, std::uint32_t seed)
	{
		// Not a tunable (hard rule 10): the duration and the jumbles_chat flag are the data; the alphabet is ASCII.
		std::string out;
		out.reserve(text.size());
		std::uint32_t state = seed;
		for (const char c : text)
		{
			if (c == ' ')
			{
				out.push_back(c); // word boundaries survive - see the header note on why
				continue;
			}
			state = state * jumble_lcg_multiplier + jumble_lcg_increment;
			// the low bit alternates every step and would draw every other letter from half the alphabet
			out.push_back(jumble_alphabet[(state >> jumble_lcg_high_bits_shift) % jumble_alphabet.size()]);
		}
		return out;
	}

	void world_runtime::broadcast_chat(const client_session& speaker, const hb::shared::net::chat_message& line,
	                                   std::span<const std::uint32_t> links)
	{
		const hb::shared::net::message serialized = line.serialize();
		const std::uint32_t speaker_id = speaker.entity.id();
		const hb::shared::game::faction speaker_side = speaker.entity.get_faction();
		// Confuse Language (spells.md 4.50 item 22): jumbled per recipient at delivery - the speaker's status
		// scrambles outgoing, a listener's incoming. One lazy scramble per line; unafflicted pairs pay nothing.
		const bool speaker_jumbles = status_jumbles_chat(speaker.statuses);
		std::optional<hb::shared::net::message> scrambled;
		const auto scrambled_message = [&]() -> const hb::shared::net::message&
		{
			if (!scrambled.has_value())
			{
				hb::shared::net::chat_message copy = line;
				// Seeded from the roller per line, so the same sentence does not jumble the same way twice.
				copy.text = jumble_chat_text(line.text, static_cast<std::uint32_t>(
				                                            m_roll.range(0, chat_jumble_seed_max)));
				scrambled = copy.serialize();
			}
			return *scrambled;
		};
		for (client_session& observer : m_clients)
		{
			if (!observer.entered || ignore_blocks_chat(observer, speaker))
			{
				continue; // HB-0563: an ignored speaker reaches the ignorer on no channel, bubbles included
			}
			bool hears = false;
			if (line.channel == hb::shared::net::chat_channel::say)
			{
				// Say: heard by those who already KNOW the speaker (the interest radius stream_to keeps), as a
				// bubble needs the entity. Faction is irrelevant on say.
				hears = &observer == &speaker || known_contains(observer.known_ids, speaker_id);
			}
			else
			{
				// faction: server-wide; the speaker's side hears it, and a traveler reads both sides. A GM in GM mode
				// speaks to everyone (HB-0479).
				const hb::shared::game::faction side = observer.entity.get_faction();
				hears = speaker.gm_mode || side == speaker_side || side == hb::shared::game::faction::traveler;
			}
			if (hears)
			{
				// Either end: outgoing when the speaker carries it, incoming when this listener does.
				const bool jumbled = speaker_jumbles || status_jumbles_chat(observer.statuses);
				observer.conn.queue_message(jumbled ? scrambled_message() : serialized);
				if (!jumbled)
				{
					record_chat_links(observer, speaker.character_id, links); // a scrambled copy shows no link
				}
			}
		}
		precache_chat_links(speaker, links); // HB-0844: listeners' first lookups answer without a read
	}

	bool world_runtime::take_chat_token(client_session& session, double now)
	{
		if (session.chat_tokens_seconds <= 0.0)
		{
			session.chat_tokens_seconds = now; // first line of the session: the bucket starts full
			session.chat_tokens = static_cast<double>(m_chat_tuning.rate_burst);
		}
		const double elapsed = std::max(0.0, now - session.chat_tokens_seconds);
		session.chat_tokens_seconds = now;
		session.chat_tokens = std::min(static_cast<double>(m_chat_tuning.rate_burst),
		                               session.chat_tokens + elapsed / m_chat_tuning.rate_period_seconds);
		if (session.chat_tokens < 1.0)
		{
			return false;
		}
		session.chat_tokens -= 1.0;
		return true;
	}

	// --- whispers (HB-0562) ---

	void world_runtime::handle_whisper(client_session& session, const hb::shared::net::whisper_send_request& request,
	                                   double now)
	{
		namespace net = hb::shared::net;
		std::string_view trimmed;
		if (const std::optional<net::chat_reject> refused = check_chat_text(request.text, trimmed))
		{
			log::debug("whisper dropped from '{}': text gate {}", session.name, static_cast<int>(*refused));
			reject_chat(session, *refused);
			return;
		}
		std::vector<std::uint32_t> links;
		const std::optional<std::string> linked = keep_owned_chat_links(session, trimmed, links);
		if (!linked.has_value())
		{
			reject_chat(session, net::chat_reject::empty);
			return;
		}
		// The dead may whisper: a whisper touches nothing in the world (HB-0562).
		if (!take_chat_token(session, now))
		{
			reject_chat(session, net::chat_reject::rate_limited);
			return;
		}
		if (hb::shared::ascii::iequals(request.target_name, session.name))
		{
			send_whisper_undelivered(session, request.target_name, net::whisper_undelivered_reason::to_self);
			return;
		}
		client_session* recipient = find_session_by_name(request.target_name);
		if (recipient == nullptr)
		{
			answer_offline_whisper(session, request.target_name);
			return;
		}
		if (ignore_blocks_chat(*recipient, session))
		{
			// ignored reads as offline by the same read and timing as a truly offline name, so it never shows
			answer_offline_whisper(session, request.target_name);
			return;
		}
		deliver_whisper(session, *recipient, *linked, links);
	}

	void world_runtime::deliver_whisper(client_session& sender, client_session& recipient, const std::string& text,
	                                    std::span<const std::uint32_t> links)
	{
		namespace net = hb::shared::net;
		// Confuse Language as on chat: the sender's status scrambles both copies, the recipient's only its own.
		const bool sender_jumbles = status_jumbles_chat(sender.statuses);
		const bool recipient_jumbles = sender_jumbles || status_jumbles_chat(recipient.statuses);
		std::string scrambled;
		if (recipient_jumbles)
		{
			scrambled = jumble_chat_text(text, static_cast<std::uint32_t>(m_roll.range(0, chat_jumble_seed_max)));
		}

		net::whisper_message received;
		received.direction = net::whisper_direction::received;
		received.correspondent_name = sender.name;
		received.correspondent_side = static_cast<std::uint8_t>(sender.entity.get_faction());
		received.correspondent_gm = announced_gm_mode(sender);
		received.text = recipient_jumbles ? scrambled : text;
		recipient.conn.queue_message(received.serialize());

		net::whisper_message echo;
		echo.direction = net::whisper_direction::sent;
		echo.correspondent_name = recipient.name; // the recipient's own spelling, whatever case the sender typed
		echo.correspondent_side = static_cast<std::uint8_t>(recipient.entity.get_faction());
		echo.correspondent_gm = announced_gm_mode(recipient);
		echo.text = sender_jumbles ? scrambled : text;
		sender.conn.queue_message(echo.serialize());
		if (!recipient_jumbles)
		{
			record_chat_links(recipient, sender.character_id, links);
		}
		if (!sender_jumbles)
		{
			record_chat_links(sender, sender.character_id, links);
		}
		precache_chat_links(sender, links);

		log_chat_line(sender, net::chat_channel::whisper, text, &recipient);
		recipient.last_whisperer_id = sender.character_id; // HB-0634: the newest whisper is the one /r answers
		recipient.last_whisperer_name = sender.name;
	}

	chat_commands::chat_command_result world_runtime::reply_whisper(std::int64_t character_id, std::string_view text)
	{
		namespace net = hb::shared::net;
		chat_commands::chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return result;
		}
		// the token goes first, so every /r costs one whatever it answers
		if (!take_chat_token(*session, m_now_seconds))
		{
			result.code = net::chat_command_notice::rate_limited;
			return result;
		}
		if (session->last_whisperer_id == 0)
		{
			result.args = {std::string(reply_fail_none_key)};
			return result;
		}
		std::string_view trimmed;
		if (check_chat_text(text, trimmed).has_value())
		{
			// the whisper text gates (caps, a '/' line, non-printable) refuse the message argument as a bad value
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(reply_message_name_key), chat_commands::plain_arg(text)};
			return result;
		}
		std::vector<std::uint32_t> links;
		const std::optional<std::string> linked = keep_owned_chat_links(*session, trimmed, links);
		if (!linked.has_value())
		{
			// nothing but unowned links: the same bad value as any other refused message
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(reply_message_name_key), chat_commands::plain_arg(text)};
			return result;
		}
		client_session* recipient = find_session_by_character(session->last_whisperer_id);
		if (recipient == nullptr || ignore_blocks_chat(*recipient, *session))
		{
			// ignored reads exactly as offline, as on a typed whisper. The name is the one they whispered under: an
			// offline character's current name would cost a hb_player read on the writer for a notice line.
			result.args = {std::string(reply_fail_offline_key), chat_commands::plain_arg(session->last_whisperer_name)};
			return result;
		}
		deliver_whisper(*session, *recipient, *linked, links);
		result.code = net::chat_command_notice::ok;
		result.target_character_id = recipient->character_id;
		result.args = {std::string(reply_ok_key), chat_commands::plain_arg(recipient->name)};
		return result;
	}

	void world_runtime::answer_offline_whisper(client_session& sender, const std::string& target_name)
	{
		namespace net = hb::shared::net;
		if (!hb::shared::game::is_valid_name(target_name))
		{
			// no character can carry a name outside the name rule, so no read is needed
			send_whisper_undelivered(sender, target_name, net::whisper_undelivered_reason::no_such_character);
			return;
		}
		// One indexed read (characters.name is unique) on the writer, off the tick; the chat token above bounds how
		// often a player can ask. The read captures values only; the runtime pointer rides through untouched to the
		// completion, which runs on the tick and answers only a sender still in the world (R5).
		const std::int64_t sender_id = sender.character_id;
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_whisper_lookup),
			[runtime, sender_id, target_name](hb::shared::db::connection& connection) -> persistence_completion
			{
				hb::shared::db::database& player = connection.view(hb::shared::db::schema_kind::player);
				const net::whisper_undelivered_reason reason =
					whisper_lookup_reason(player.count(std::string(characters_table), {{"name", target_name}}));
				return [runtime, sender_id, target_name, reason]()
				{
					client_session* waiting = runtime->find_session_by_character(sender_id);
					if (waiting != nullptr)
					{
						send_whisper_undelivered(*waiting, target_name, reason);
					}
				};
			}});
	}

	hb::shared::net::whisper_undelivered_reason world_runtime::whisper_lookup_reason(std::int64_t found)
	{
		// A failed read (-1) answers not_online: a name that may exist is never called unknown.
		return found == 0 ? hb::shared::net::whisper_undelivered_reason::no_such_character
		                  : hb::shared::net::whisper_undelivered_reason::not_online;
	}

	void world_runtime::send_whisper_undelivered(client_session& sender, std::string_view target_name,
	                                             hb::shared::net::whisper_undelivered_reason reason)
	{
		hb::shared::net::whisper_undelivered notice;
		notice.target_name = std::string(target_name);
		notice.reason = reason;
		sender.conn.queue_message(notice.serialize());
	}

	void world_runtime::handle_whisper_presence_query(client_session& session,
	                                                  const hb::shared::net::whisper_presence_query& query, double now)
	{
		namespace net = hb::shared::net;
		if (!take_presence_query_token(session, now))
		{
			return; // the pane asks again on its timer; excess is dropped without a word
		}
		net::whisper_presence reply;
		reply.entries.reserve(query.names.size());
		for (const std::string& name : query.names)
		{
			const client_session* found = find_session_by_name(name);
			const bool online = found != nullptr && !is_ignoring(*found, session);
			reply.entries.push_back(net::whisper_presence_entry{name, static_cast<std::uint8_t>(online ? 1 : 0)});
		}
		session.conn.queue_message(reply.serialize());
	}

	bool world_runtime::take_presence_query_token(client_session& session, double now)
	{
		if (!session.presence_query_started)
		{
			session.presence_query_started = true;
			session.presence_query_tokens_seconds = now; // the first query of the session: the bucket starts full
			session.presence_query_tokens = static_cast<double>(presence_query_burst);
		}
		const double elapsed = std::max(0.0, now - session.presence_query_tokens_seconds);
		session.presence_query_tokens_seconds = now;
		session.presence_query_tokens = std::min(static_cast<double>(presence_query_burst),
		                                         session.presence_query_tokens + elapsed / presence_query_refill_seconds);
		if (session.presence_query_tokens < 1.0)
		{
			return false;
		}
		session.presence_query_tokens -= 1.0;
		return true;
	}

	// --- the chat log (HB-0562) ---

	void world_runtime::log_chat_line(const client_session& speaker, hb::shared::net::chat_channel channel,
	                                  std::string_view text, const client_session* recipient)
	{
		// HB-0794: every delivered line passes here once, whispers included; the statistics keeps the count, never the text.
		m_statistics.add(speaker.character_id, statistic::chat_lines);
		using hb::shared::db::value;
		hb::shared::db::value_row row;
		row.reserve(chat_messages_shape().columns.size());
		row.push_back(value{hb::shared::util::to_db(hb::shared::util::now_unix_seconds())}); // sent_at, Unix seconds
		row.push_back(value{speaker.account_name});
		row.push_back(value{speaker.name});
		row.push_back(recipient != nullptr ? value{recipient->account_name} : value{nullptr});
		row.push_back(recipient != nullptr ? value{recipient->name} : value{nullptr});
		row.push_back(value{static_cast<std::int64_t>(channel)});
		row.push_back(value{std::string(text)});
		m_chat_log_rows.push_back(std::move(row));
		if (m_chat_log_rows.size() >= chat_log_flush_rows)
		{
			flush_chat_log(m_now_seconds, true);
		}
	}

	const row_shape& world_runtime::chat_messages_shape()
	{
		// id is the table's own AUTO_INCREMENT, so a replayed batch (a COMMIT that went unanswered) may log a line twice
		static const row_shape shape{hb::shared::db::schema_kind::logistics,
		                             std::string(chat_messages_table),
		                             {"sent_at", "from_account", "from_character", "to_account", "to_character", "channel",
		                              "message"},
		                             {}};
		return shape;
	}

	void world_runtime::flush_chat_log(double now, bool force)
	{
		if (!force && now - m_chat_log_flushed_seconds < chat_log_flush_seconds)
		{
			return;
		}
		m_chat_log_flushed_seconds = now;
		if (m_chat_log_rows.empty())
		{
			return;
		}
		write_unit unit;
		unit.label = std::string(job_chat_log);
		unit.ops.reserve(m_chat_log_rows.size());
		for (hb::shared::db::value_row& row : m_chat_log_rows)
		{
			// one shape side by side: the writer lands the whole queue as one multi-row insert
			unit.ops.push_back(shaped_row(write_kind::insert, chat_messages_shape(), std::move(row)));
		}
		m_chat_log_rows.clear();
		m_persistence.enqueue(std::move(unit));
	}

	void world_runtime::purge_old_chat_messages(double now)
	{
		if (m_chat_log_purge_in_flight)
		{
			if (now - m_chat_log_purged_seconds < chat_log_purge_stale_seconds)
			{
				return;
			}
			log::warning("chat log: a purge pass queued {:.0f} s ago never completed - presumed lost, queueing another",
			             now - m_chat_log_purged_seconds);
			m_chat_log_purge_in_flight = false;
			m_chat_log_purge_started = false; // run the replacement now
		}
		const double interval = m_chat_log_purge_more ? chat_log_purge_backlog_seconds : chat_log_purge_seconds;
		if (m_chat_log_purge_started && now - m_chat_log_purged_seconds < interval)
		{
			return;
		}
		m_chat_log_purge_started = true;
		m_chat_log_purged_seconds = now;
		m_chat_log_purge_in_flight = true;
		const std::uint64_t pass_id = ++m_chat_log_purge_pass_id;
		const std::int64_t cutoff =
			hb::shared::util::to_db(hb::shared::util::now_unix_seconds()) - chat_log_retention_seconds;
		m_persistence.enqueue(read_job{
			std::string(job_chat_log_purge),
			[this, pass_id, cutoff](hb::shared::db::connection& connection) -> persistence_completion
			{
				const auto started = std::chrono::steady_clock::now();
				chat_purge_pass pass;
				try
				{
					hb::shared::db::database& logistics = connection.view(hb::shared::db::schema_kind::logistics);
					pass = run_chat_purge_pass(
						cutoff,
						[&logistics](const hb::shared::db::less_than& range, const hb::shared::db::delete_batch& batch)
						{ return logistics.remove(std::string(chat_messages_table), {}, range, batch); });
				}
				catch (const std::exception& failure)
				{
					// the completion still comes back, marked failed, so the tick's in-flight flag clears
					log::error("chat log: the purge pass threw: {}", failure.what());
					pass.failed = true;
				}
				const double elapsed_ms =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
				return [this, pass_id, pass, elapsed_ms]() { finish_chat_purge(pass_id, pass, elapsed_ms); };
			}});
	}

	world_runtime::chat_purge_pass world_runtime::run_chat_purge_pass(std::int64_t cutoff,
	                                                                  const chat_purge_batch& remove_batch)
	{
		const hb::shared::db::less_than range{"sent_at", cutoff};
		// oldest first, ending on the key so which rows a batch takes is decided
		const hb::shared::db::delete_batch batch{chat_log_purge_batch_rows, {"sent_at", "id"}};
		chat_purge_pass pass;
		for (int done = 0; done < chat_log_purge_batches_per_pass; ++done)
		{
			const std::int64_t deleted = remove_batch(range, batch);
			if (deleted < 0)
			{
				pass.failed = true;
				return pass;
			}
			pass.rows += deleted;
			if (deleted == 0)
			{
				return pass;
			}
		}
		pass.more = true;
		return pass;
	}

	void world_runtime::finish_chat_purge(std::uint64_t pass_id, const chat_purge_pass& pass, double elapsed_ms)
	{
		if (pass_id != m_chat_log_purge_pass_id)
		{
			return; // a pass presumed lost came back late; the newer one owns the flags
		}
		m_chat_log_purge_in_flight = false;
		m_chat_log_purge_more = pass.more;
		if (pass.failed)
		{
			log::warning("chat log: the purge of lines older than {} days failed after {} rows - the next pass tries again",
			             chat_log_retention_days, pass.rows);
			return;
		}
		if (elapsed_ms > chat_log_purge_costly_ms)
		{
			log::warning("chat log: a purge pass took {:.0f} ms for {} rows{}", elapsed_ms, pass.rows,
			             pass.more ? " (backlog left for the next pass)" : "");
		}
	}

} // namespace hb::server
