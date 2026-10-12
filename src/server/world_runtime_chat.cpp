#include "world_runtime.h"

#include "shared/game/chat_command_parse.h"
#include "shared/game/rich_text_parse.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// The world runtime's chat: speaking gates, jumbling, broadcast and the chat log.
// Members declared in world_runtime.h.

namespace hb::server
{

	// --- chat (.claude/design/plans/completed/chat_system.md) ---

	void world_runtime::handle_chat(client_session& session, const hb::shared::net::chat_send_request& request,
	                                double now)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		// Every rejection is logged, recorded raw in the moderation log, and noticed to the speaker. The client
		// mirrors these rules, so a notice that arrives proves a client gate is missing.
		const auto channel_byte = static_cast<std::uint8_t>(request.channel);
		if (request.channel != net::chat_channel::say && request.channel != net::chat_channel::faction)
		{
			// a raw wire byte, so an unknown value must never reach the routing
			log::debug("chat dropped from '{}': unknown channel {}", session.name,
			           static_cast<std::uint8_t>(request.channel));
			reject_chat(session, channel_byte, request.text, chat_reject_reason::bad_channel);
			return;
		}
		// HB-0481: the wire allows markers on top of the visible cap; the cap itself counts visible characters
		const std::size_t visible_chars =
			hb::shared::game::rich_text::visible_length(request.text, hb::shared::game::rich_text::typed_syntax);
		if (request.text.size() > net::chat_wire_text_size || visible_chars > net::chat_text_size)
		{
			log::debug("chat dropped from '{}': {} bytes / {} visible over the {} / {} caps", session.name,
			           request.text.size(), visible_chars, net::chat_wire_text_size, net::chat_text_size);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::too_long);
			return;
		}
		const std::string_view trimmed = trim_chat_text(request.text);
		if (trimmed.empty())
		{
			log::debug("chat dropped from '{}': nothing left after trimming", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::empty);
			return;
		}
		if (trimmed.front() == hb::shared::game::chat_command_prefix)
		{
			// A command line is never broadcast, whatever follows the '/' (HB-0478).
			log::debug("chat dropped from '{}': a '/' line is a command, not chat", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::command_as_chat);
			return;
		}
		for (const char raw : trimmed)
		{
			const auto byte = static_cast<std::uint8_t>(raw);
			if (byte < hb::shared::ascii::printable_first || byte > hb::shared::ascii::printable_last)
			{
				log::debug("chat dropped from '{}': byte 0x{:02x} is outside printable ASCII", session.name,
				           static_cast<std::uint8_t>(byte));
				reject_chat(session, channel_byte, request.text, chat_reject_reason::not_printable);
				return;
			}
		}
		// --- who may speak (strongest gate first) ---
		if (session.dead)
		{
			// A dead player says nothing on any channel (user, 2026-09-04); the client mirrors it with a DEAD chip.
			log::debug("chat dropped from '{}': a dead player may not speak on any channel", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::dead);
			return;
		}
		const game::faction side = session.entity.get_faction();
		// HB-0479: a speaker in GM mode may use the faction channel whatever their side, and everyone hears it
		if (request.channel == net::chat_channel::faction && side == game::faction::traveler && !session.gm_mode)
		{
			// a traveler reads both faction channels and speaks on neither; the client already says so
			log::debug("chat dropped from '{}': a traveler may not speak on the faction channel", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::traveler_faction);
			return;
		}
		if (!take_chat_token(session, now))
		{
			log::debug("chat dropped from '{}': rate limited (1 line per {}s, burst {})", session.name,
			           m_chat_tuning.rate_period_seconds, m_chat_tuning.rate_burst);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::rate_limited);
			return;
		}
		net::chat_message line;
		line.speaker_id = session.entity.id(); // always the real entity id - a receiver that does not know
		                                       // it simply draws no bubble
		line.speaker_name = session.name;      // RAW: server-authored content is never localized on the wire
		line.channel = request.channel;
		line.speaker_side = static_cast<std::uint8_t>(side);
		line.speaker_gm = session.gm_mode ? 1 : 0;
		line.text = std::string(trimmed); // shortcodes stay unresolved - substitution is a client render step
		const int recipients = broadcast_chat(session, line);
		// Logged after the broadcast for the real reach; the text is the trimmed line that went out.
		log_chat_line(session, channel_byte, line.text, chat_reject_reason::accepted, recipients);
	}

	void world_runtime::reject_chat(client_session& session, std::uint8_t channel, std::string_view raw_text,
	                                chat_reject_reason reason)
	{
		namespace net = hb::shared::net;
		if (reason == chat_reject_reason::accepted)
		{
			return; // not a refusal - an accepted line is logged by handle_chat with its real reach
		}
		log_chat_line(session, channel, raw_text, reason, 0);
		// Log and wire reasons are separate vocabularies (a human later, the client now); this switch is the only
		// bridge, written out in full so a new reason shows up in review.
		net::chat_rejected notice;
		switch (reason)
		{
		case chat_reject_reason::rate_limited:
			notice.reason = net::chat_reject::rate_limited;
			break;
		case chat_reject_reason::too_long:
			notice.reason = net::chat_reject::too_long;
			break;
		case chat_reject_reason::not_printable:
			notice.reason = net::chat_reject::not_printable;
			break;
		case chat_reject_reason::empty:
			notice.reason = net::chat_reject::empty;
			break;
		case chat_reject_reason::traveler_faction:
			// the log names the rule, the wire names what the speaker lacks
			notice.reason = net::chat_reject::no_faction;
			break;
		case chat_reject_reason::bad_channel:
			notice.reason = net::chat_reject::bad_channel;
			break;
		case chat_reject_reason::dead:
			notice.reason = net::chat_reject::dead;
			break;
		case chat_reject_reason::command_as_chat:
			notice.reason = net::chat_reject::command_as_chat;
			break;
		case chat_reject_reason::accepted:
		default:
			return; // unreachable (guarded above), and an unmapped reason tells the speaker nothing false
		}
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

	int world_runtime::broadcast_chat(const client_session& speaker, const hb::shared::net::chat_message& line)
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
		int recipients = 0;
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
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
				++recipients;
			}
		}
		return recipients;
	}

	void world_runtime::log_chat_line(const client_session& session, std::uint8_t channel,
	                                  std::string_view text, chat_reject_reason reason, int recipients)
	{
		chat_log_entry entry;
		// The account id matters most: bans are per account, and a name is the first thing changed.
		entry.account_id = session.account_id;
		entry.character_id = session.character_id;
		entry.character = session.name;
		entry.side = session.entity.get_faction();
		entry.channel = channel;
		entry.map = std::string(m_maps.label_of(session.map_id));
		entry.x = session.entity.tile_x();
		entry.y = session.entity.tile_y();
		entry.text = std::string(text);
		entry.reason = reason;
		entry.recipients = recipients;
		m_chat_log.write(entry);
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
} // namespace hb::server
