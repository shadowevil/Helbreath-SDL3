#include "world_runtime.h"

#include "persistence_character.h"

#include "shared/game/chat_item_link.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0844: chat item links - the send-time ownership check, the per-recipient delivery record and the hover lookup.
// Members declared in world_runtime.h; the wire contract is the shared token plus chat_item_lookup_*.

namespace hb::server
{

	std::optional<std::string> world_runtime::keep_owned_chat_links(const client_session& sender, std::string_view text,
	                                                                std::vector<std::uint32_t>& links) const
	{
		namespace game = hb::shared::game;
		links.clear();
		const std::vector<game::chat_item_link> tokens = game::find_chat_item_links(text);
		if (tokens.empty())
		{
			return std::string(text); // the common line pays one scan
		}
		std::string kept;
		kept.reserve(text.size());
		std::size_t copied_to = 0;
		std::size_t stripped = 0;
		for (const game::chat_item_link& token : tokens)
		{
			const bool repeat = std::find(links.begin(), links.end(), token.uiid) != links.end();
			const bool vouched = repeat || (links.size() < game::max_chat_item_links &&
			                                held_linkable_copy(sender, token.uiid) != nullptr &&
			                                !item_frozen(static_cast<item_uiid>(token.uiid)));
			if (vouched)
			{
				if (!repeat)
				{
					links.push_back(token.uiid);
				}
				continue;
			}
			kept.append(text.substr(copied_to, token.begin - copied_to));
			copied_to = token.end;
			++stripped;
		}
		if (stripped == 0)
		{
			return std::string(text);
		}
		kept.append(text.substr(copied_to));
		const std::string_view trimmed = trim_chat_text(kept);
		if (trimmed.empty())
		{
			return std::nullopt;
		}
		return std::string(trimmed);
	}

	void world_runtime::record_chat_links(client_session& recipient, std::int64_t owner,
	                                      std::span<const std::uint32_t> links)
	{
		std::vector<chat_link_seen>& seen = recipient.chat_links_seen;
		for (const std::uint32_t uiid : links)
		{
			std::erase_if(seen, [uiid](const chat_link_seen& entry) { return entry.uiid == uiid; });
			seen.push_back(chat_link_seen{uiid, owner});
		}
		if (seen.size() > chat_links_seen_limit)
		{
			seen.erase(seen.begin(), seen.begin() + static_cast<std::ptrdiff_t>(seen.size() - chat_links_seen_limit));
		}
	}

	void world_runtime::handle_chat_item_lookup(client_session& session,
	                                            const hb::shared::net::chat_item_lookup_request& request, double now)
	{
		namespace net = hb::shared::net;
		if (!take_item_lookup_token(session, now))
		{
			net::chat_item_lookup_result refused;
			refused.uiid = request.uiid;
			refused.status = net::chat_item_lookup_status::rate_limited;
			session.conn.queue_message(refused.serialize());
			return;
		}
		if (const std::optional<net::chat_item_lookup_result> reply = chat_item_lookup_answer(session, request.uiid, now))
		{
			session.conn.queue_message(reply->serialize());
			extend_linked_copy(session, request.uiid, now); // someone looked: a precached copy is kept the full time
			return;
		}
		// the scope passed (an answer would have come otherwise), so the record names the owner
		begin_linked_copy_read(*linked_owner_of(session, request.uiid), request.uiid, session.character_id);
	}

	std::optional<std::int64_t> world_runtime::linked_owner_of(const client_session& session, std::uint32_t uiid)
	{
		const auto seen = std::find_if(session.chat_links_seen.begin(), session.chat_links_seen.end(),
		                               [uiid](const chat_link_seen& entry) { return entry.uiid == uiid; });
		if (seen == session.chat_links_seen.end())
		{
			return std::nullopt;
		}
		return seen->owner_character_id;
	}

	std::optional<hb::shared::net::chat_item_lookup_result>
	world_runtime::chat_item_lookup_answer(const client_session& session, std::uint32_t uiid, double now) const
	{
		namespace net = hb::shared::net;
		net::chat_item_lookup_result reply;
		reply.uiid = uiid;
		const std::optional<std::int64_t> owner_id = linked_owner_of(session, uiid);
		if (!owner_id.has_value())
		{
			reply.status = net::chat_item_lookup_status::not_seen;
			return reply;
		}
		if (item_frozen(static_cast<item_uiid>(uiid)))
		{
			reply.status = net::chat_item_lookup_status::unavailable;
			return reply;
		}
		if (const client_session* owner = find_session_by_character(*owner_id); owner != nullptr)
		{
			// the live copy always wins over any read
			const net::inventory_item* held = held_linkable_copy(*owner, uiid);
			if (held == nullptr)
			{
				reply.status = net::chat_item_lookup_status::gone;
				return reply;
			}
			return lookup_result_of(uiid, *held);
		}
		const auto cached = m_linked_copy_cache.find(linked_copy_key{*owner_id, uiid});
		if (cached != m_linked_copy_cache.end() && now < cached->second.expires_at_seconds)
		{
			return cached->second.answer;
		}
		return std::nullopt;
	}

	hb::shared::net::chat_item_lookup_result world_runtime::lookup_result_of(std::uint32_t uiid,
	                                                                        const hb::shared::net::inventory_item& copy)
	{
		hb::shared::net::chat_item_lookup_result reply;
		reply.uiid = uiid;
		reply.status = hb::shared::net::chat_item_lookup_status::ok;
		reply.item_id = copy.item_id;
		reply.affix_id = copy.affix.affix_id;
		reply.color_id = copy.color_id;
		reply.current_durability = copy.current_durability;
		reply.max_durability = copy.max_durability;
		reply.unit_value = copy.unit_value;
		reply.is_soulbound = copy.is_soulbound;
		return reply;
	}

	// --- the offline owner's copy ---

	void world_runtime::begin_linked_copy_read(std::int64_t owner, std::uint32_t uiid, std::int64_t asker)
	{
		const linked_copy_key key{owner, uiid};
		const auto [pending, started] = m_linked_copy_reads.try_emplace(key);
		if (std::find(pending->second.askers.begin(), pending->second.askers.end(), asker) ==
		    pending->second.askers.end())
		{
			pending->second.askers.push_back(asker);
		}
		if (!started)
		{
			return; // one read per copy in flight; its completion answers every asker
		}
		world_runtime* const runtime = this;
		const auto link = static_cast<item_uiid>(uiid);
		// On the writer in queue order, so it sees the owner's logout save queued before it.
		m_persistence.enqueue(read_job{
			std::string(job_chat_link_read),
			[runtime, owner, uiid, link](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				stored_linked_item loaded = load_linked_item(source, owner, link);
				// `runtime` is only copied into the completion, which runs on the tick.
				return [runtime, owner, uiid, loaded = std::move(loaded)]()
				{ runtime->finish_linked_copy_read(owner, uiid, loaded); };
			}});
	}

	void world_runtime::finish_linked_copy_read(std::int64_t owner, std::uint32_t uiid, const stored_linked_item& loaded)
	{
		namespace net = hb::shared::net;
		const linked_copy_key key{owner, uiid};
		linked_copy_read waiting;
		if (const auto pending = m_linked_copy_reads.find(key); pending != m_linked_copy_reads.end())
		{
			waiting = std::move(pending->second);
			m_linked_copy_reads.erase(pending);
		}
		net::chat_item_lookup_result answer;
		answer.uiid = uiid;
		answer.status = net::chat_item_lookup_status::unavailable; // a failed read: never cached, asked again later
		if (loaded.loaded)
		{
			answer = linked_copy_answer_of(loaded, uiid);
			if (!waiting.stale && find_session_by_character(owner) == nullptr)
			{
				m_linked_copy_cache[key] =
					linked_copy_cached{answer, m_now_seconds + m_chat_tuning.link_cache_seconds};
			}
		}
		for (const std::int64_t asker_id : waiting.askers)
		{
			client_session* asker = find_session_by_character(asker_id);
			if (asker == nullptr)
			{
				continue; // left the world while the read ran
			}
			// asked again now: the owner may have come online, the copy frozen or the link fallen out of the record
			const std::optional<net::chat_item_lookup_result> now_answer =
				chat_item_lookup_answer(*asker, uiid, m_now_seconds);
			if (now_answer.has_value())
			{
				asker->conn.queue_message(now_answer->serialize());
				continue;
			}
			// nullopt means the scope passed, so the record names an owner; a newer link of the copy may name another
			const std::int64_t recorded_owner = *linked_owner_of(*asker, uiid);
			if (recorded_owner != owner)
			{
				begin_linked_copy_read(recorded_owner, uiid, asker_id); // never answer with another owner's read
				continue;
			}
			asker->conn.queue_message(answer.serialize());
		}
	}

	hb::shared::net::chat_item_lookup_result world_runtime::linked_copy_answer_of(const stored_linked_item& loaded,
	                                                                             std::uint32_t uiid) const
	{
		hb::shared::net::chat_item_lookup_result gone;
		gone.uiid = uiid;
		gone.status = hb::shared::net::chat_item_lookup_status::gone;
		if (!loaded.item.has_value())
		{
			return gone;
		}
		const std::optional<warehouse_row> row = warehouse_row_of(stored_storage_row{*loaded.item, {}, {}});
		if (!row.has_value())
		{
			return gone; // an item type the catalog no longer serves
		}
		return lookup_result_of(uiid, warehouse_wire_of(*row));
	}

	void world_runtime::evict_linked_copies(std::int64_t owner)
	{
		std::erase_if(m_linked_copy_cache, [owner](const auto& entry) { return entry.first.first == owner; });
		for (auto& [key, pending] : m_linked_copy_reads)
		{
			if (key.first == owner)
			{
				pending.stale = true;
			}
		}
	}

	void world_runtime::sweep_linked_copy_cache(double now)
	{
		if (now - m_linked_copy_swept_seconds < link_cache_sweep_seconds)
		{
			return;
		}
		m_linked_copy_swept_seconds = now;
		std::erase_if(m_linked_copy_cache, [now](const auto& entry) { return now >= entry.second.expires_at_seconds; });
	}

	void world_runtime::precache_chat_links(const client_session& speaker, std::span<const std::uint32_t> links)
	{
		const double expires = m_now_seconds + m_chat_tuning.link_precache_seconds;
		for (const std::uint32_t uiid : links)
		{
			const hb::shared::net::inventory_item* held = held_linkable_copy(speaker, uiid);
			if (held == nullptr)
			{
				continue; // vouched at send, so only a copy that left within the same line
			}
			linked_copy_cached& entry = m_linked_copy_cache[linked_copy_key{speaker.character_id, uiid}];
			entry.answer = lookup_result_of(uiid, *held);
			if (entry.expires_at_seconds < expires)
			{
				// a new entry, or one past its life; a longer-lived one keeps its life and stays hovered
				entry.expires_at_seconds = expires;
				entry.precached = true;
			}
		}
	}

	void world_runtime::extend_linked_copy(const client_session& asker, std::uint32_t uiid, double now)
	{
		const std::optional<std::int64_t> owner = linked_owner_of(asker, uiid);
		if (!owner.has_value())
		{
			return;
		}
		const auto entry = m_linked_copy_cache.find(linked_copy_key{*owner, uiid});
		if (entry == m_linked_copy_cache.end() || !entry->second.precached || now >= entry->second.expires_at_seconds)
		{
			return; // a read entry keeps the life it was read with
		}
		entry->second.precached = false;
		// never shortens: link_cache_seconds may be set below link_precache_seconds
		entry->second.expires_at_seconds =
			std::max(entry->second.expires_at_seconds, now + m_chat_tuning.link_cache_seconds);
	}

	void world_runtime::refresh_linked_copies(const client_session& owner)
	{
		// the key orders by owner first, so the owner's entries are one run of the map
		for (auto entry = m_linked_copy_cache.lower_bound(linked_copy_key{owner.character_id, 0});
		     entry != m_linked_copy_cache.end() && entry->first.first == owner.character_id; ++entry)
		{
			const std::uint32_t uiid = entry->first.second;
			const hb::shared::net::inventory_item* held = held_linkable_copy(owner, uiid);
			hb::shared::net::chat_item_lookup_result gone;
			gone.uiid = uiid;
			gone.status = hb::shared::net::chat_item_lookup_status::gone;
			entry->second.answer = held != nullptr ? lookup_result_of(uiid, *held) : gone;
		}
	}

	const hb::shared::net::inventory_item* world_runtime::held_linkable_copy(const client_session& holder,
	                                                                        std::uint32_t uiid)
	{
		namespace game = hb::shared::game;
		if (uiid == 0)
		{
			return nullptr; // a stack has no uiid and can never be linked
		}
		for (const hb::shared::net::inventory_item& item : holder.inventory)
		{
			const auto where = static_cast<game::item_location>(item.location);
			if (item.uiid == uiid && (where == game::item_location::inventory || where == game::item_location::equipped))
			{
				return &item;
			}
		}
		return nullptr;
	}

	bool world_runtime::take_item_lookup_token(client_session& session, double now)
	{
		if (!session.item_lookup_started)
		{
			session.item_lookup_started = true;
			session.item_lookup_tokens_seconds = now; // the first lookup of the session: the bucket starts full
			session.item_lookup_tokens = static_cast<double>(item_lookup_burst);
		}
		const double elapsed = std::max(0.0, now - session.item_lookup_tokens_seconds);
		session.item_lookup_tokens_seconds = now;
		session.item_lookup_tokens = std::min(static_cast<double>(item_lookup_burst),
		                                      session.item_lookup_tokens + elapsed / item_lookup_refill_seconds);
		if (session.item_lookup_tokens < 1.0)
		{
			return false;
		}
		session.item_lookup_tokens -= 1.0;
		return true;
	}

} // namespace hb::server
