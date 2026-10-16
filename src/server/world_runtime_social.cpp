#include "world_runtime.h"

#include "persistence_character.h"
#include "persistence_player.h"
#include "persistence_social.h"

#include "shared/game/character_creation.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's friends and ignores (HB-0563): the lists, their requests, the visibility settings and the
// per-tick friend presence push. Members declared in world_runtime.h.

namespace hb::server
{

	void world_runtime::load_social(client_session& session, const stored_character& preloaded)
	{
		namespace net = hb::shared::net;
		session.friends.clear();
		session.ignores.clear();
		const bool traveler = session.entity.get_faction() == hb::shared::game::faction::traveler;
		if (!traveler)
		{
			session.friends.reserve(preloaded.friends.size());
			for (const stored_social_entry& entry : preloaded.friends)
			{
				social_friend listed;
				listed.character_id = entry.character_id;
				listed.shown.name = entry.name;
				session.friends.push_back(std::move(listed));
			}
		}
		session.ignores.reserve(preloaded.ignores.size());
		for (const stored_social_entry& entry : preloaded.ignores)
		{
			session.ignores.push_back(social_ignore{entry.character_id, entry.name});
		}
		const auto settle_visibility = [&session](std::int64_t stored, std::string_view column)
		{
			if (stored < 0 || stored > static_cast<std::int64_t>(net::social_visibility::anyone))
			{
				log::warning("social: character {} holds {} {}, outside 0..2 - acting as the default",
				             session.character_id, column, stored);
				return net::social_visibility_default;
			}
			return static_cast<net::social_visibility>(stored);
		};
		session.social_visibility[static_cast<std::size_t>(net::social_visibility_field::level)] =
			settle_visibility(preloaded.row.level_visibility, level_visibility_column);
		session.social_visibility[static_cast<std::size_t>(net::social_visibility_field::map)] =
			settle_visibility(preloaded.row.map_visibility, map_visibility_column);
	}

	void world_runtime::announce_social_enter(client_session& session)
	{
		session.social_seen_level = session.stats.level;
		session.social_seen_map_id = session.map_id;
		send_social_list(session);
		mark_social_dirty(session.character_id);
	}

	void world_runtime::announce_social_leave(const client_session& session)
	{
		mark_social_dirty(session.character_id);
	}

	void world_runtime::send_social_list(client_session& session)
	{
		hb::shared::net::social_list list;
		list.visibility = session.social_visibility;
		list.friends.reserve(session.friends.size());
		for (social_friend& listed : session.friends)
		{
			listed.shown = presence_seen_by(session, find_session_by_character(listed.character_id), listed.shown.name);
			list.friends.push_back(listed.shown);
		}
		list.ignores.reserve(session.ignores.size());
		for (const social_ignore& ignored : session.ignores)
		{
			list.ignores.push_back(ignored.name);
		}
		session.conn.queue_message(list.serialize());
	}

	void world_runtime::handle_social_add(client_session& session, const hb::shared::net::social_add_request& request,
	                                      double now)
	{
		namespace net = hb::shared::net;
		if (!take_social_request_token(session, now))
		{
			return; // a burst past the bucket; the client may ask again
		}
		const auto refuse = [&session, &request](net::social_reason reason)
		{
			send_social_result(session, request.kind, net::social_operation::add, reason, request.name);
		};
		if (request.kind == net::social_kind::friends &&
		    session.entity.get_faction() == hb::shared::game::faction::traveler)
		{
			refuse(net::social_reason::traveler);
			return;
		}
		if (hb::shared::ascii::iequals(request.name, session.name))
		{
			refuse(net::social_reason::self);
			return;
		}
		if (!hb::shared::game::is_valid_name(request.name))
		{
			refuse(net::social_reason::no_such_character); // no character can carry it, so no read is needed
			return;
		}
		const client_session* target = find_session_by_name(request.name);
		if (target == nullptr || is_ignoring(*target, session))
		{
			// an ignorer answers by the same read and timing as an offline name, so ignoring never shows
			lookup_social_target(session, request.kind, request.name);
			return;
		}
		if (const std::optional<net::social_reason> refused = social_add_refusal(
				session, request.kind, target->character_id, static_cast<std::uint8_t>(target->entity.get_faction())))
		{
			refuse(*refused);
			return;
		}
		add_social_entry(session, request.kind, target->character_id, target->name);
	}

	std::optional<hb::shared::net::social_reason> world_runtime::social_add_refusal(const client_session& adder,
	                                                                               hb::shared::net::social_kind kind,
	                                                                               std::int64_t target_id,
	                                                                               std::uint8_t target_side)
	{
		namespace net = hb::shared::net;
		if (target_id == adder.character_id)
		{
			return net::social_reason::self;
		}
		if (kind == net::social_kind::friends)
		{
			if (adder.entity.get_faction() == hb::shared::game::faction::traveler)
			{
				return net::social_reason::traveler; // re-asked here: a lookup completes after the faction may move
			}
			if (lists_friend(adder, target_id))
			{
				return net::social_reason::already_listed;
			}
			if (adder.friends.size() >= net::max_social_friends)
			{
				return net::social_reason::list_full;
			}
			if (target_side != static_cast<std::uint8_t>(adder.entity.get_faction()))
			{
				return net::social_reason::other_faction;
			}
			return std::nullopt;
		}
		const bool ignored = std::ranges::any_of(adder.ignores, [target_id](const social_ignore& entry)
		                                         { return entry.character_id == target_id; });
		if (ignored)
		{
			return net::social_reason::already_listed;
		}
		if (adder.ignores.size() >= net::max_social_ignores)
		{
			return net::social_reason::list_full;
		}
		return std::nullopt;
	}

	void world_runtime::lookup_social_target(client_session& adder, hb::shared::net::social_kind kind,
	                                         const std::string& name)
	{
		namespace net = hb::shared::net;
		// One indexed read (characters.name is unique) on the writer, in queue order; the social bucket bounds how often
		// a player can ask. Values only cross; the completion runs on the tick and finishes for an adder still here.
		const std::int64_t adder_id = adder.character_id;
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_social_lookup),
			[runtime, adder_id, kind, name](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				const std::optional<hb::shared::db::row_set> rows = source.select(
					hb::shared::db::schema_kind::player, std::string(characters_table), {"id", "name", "faction"},
					{{"name", name}});
				social_lookup_result found;
				found.read_failed = !rows.has_value();
				if (rows.has_value() && !rows->empty())
				{
					const strict_row row(*rows, (*rows)[0]);
					found.target_id = row.integer("id");
					found.target_name = row.text("name");
					found.target_side = static_cast<std::uint8_t>(row.integer("faction"));
				}
				return [runtime, adder_id, kind, name, found]()
				{
					runtime->finish_social_lookup(adder_id, kind, name, found);
				};
			}});
	}

	void world_runtime::finish_social_lookup(std::int64_t adder_id, hb::shared::net::social_kind kind,
	                                         const std::string& name, const social_lookup_result& found)
	{
		namespace net = hb::shared::net;
		client_session* waiting = find_session_by_character(adder_id);
		if (waiting == nullptr)
		{
			return;
		}
		if (found.read_failed || !found.target_id.has_value())
		{
			send_social_result(*waiting, kind, net::social_operation::add,
			                   found.read_failed ? net::social_reason::try_again : net::social_reason::no_such_character,
			                   name);
			return;
		}
		// re-checked here: the lists may have changed while the read waited (a duplicated add lands already_listed)
		if (const std::optional<net::social_reason> refused =
				social_add_refusal(*waiting, kind, *found.target_id, found.target_side))
		{
			send_social_result(*waiting, kind, net::social_operation::add, *refused, name);
			return;
		}
		add_social_entry(*waiting, kind, *found.target_id, found.target_name);
	}

	void world_runtime::add_social_entry(client_session& adder, hb::shared::net::social_kind kind,
	                                     std::int64_t target_id, const std::string& target_name)
	{
		namespace net = hb::shared::net;
		const std::int64_t added_at = hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
		std::string_view table = character_ignores_table;
		if (kind == net::social_kind::friends)
		{
			table = character_friends_table;
			social_friend listed;
			listed.character_id = target_id;
			listed.shown.name = target_name;
			adder.friends.push_back(std::move(listed));
		}
		else
		{
			adder.ignores.push_back(social_ignore{target_id, target_name});
		}
		// atomic, so a refused insert (a foreign key: the target deleted meanwhile) comes back to revert the entry
		write_unit unit = single_statement_unit(unit_social_add,
		                                        social_row_insert(table, adder.character_id, target_id, added_at));
		unit.atomic = true;
		world_runtime* const runtime = this;
		const std::int64_t adder_id = adder.character_id;
		unit.on_refused = [runtime, adder_id, kind, target_id]()
		{
			runtime->revert_social_entry(adder_id, kind, target_id);
		};
		enqueue_player_unit(adder.character_id, std::move(unit));
		send_social_result(adder, kind, net::social_operation::add, net::social_reason::ok, target_name);
		send_social_list(adder);
		// a new friend may now see this player's added-only fields; a new ignore hides this player from them
		mark_social_dirty(adder.character_id);
	}

	void world_runtime::revert_social_entry(std::int64_t adder_id, hb::shared::net::social_kind kind,
	                                        std::int64_t target_id)
	{
		const bool friends = kind == hb::shared::net::social_kind::friends;
		log::warning("social: the database refused character {} listing character {} as {} - removed again", adder_id,
		             target_id, friends ? "a friend" : "ignored");
		client_session* adder = find_session_by_character(adder_id);
		if (adder == nullptr)
		{
			return;
		}
		std::size_t removed = 0;
		if (friends)
		{
			removed = std::erase_if(adder->friends, [target_id](const social_friend& entry)
			                        { return entry.character_id == target_id; });
		}
		else
		{
			removed = std::erase_if(adder->ignores, [target_id](const social_ignore& entry)
			                        { return entry.character_id == target_id; });
		}
		if (removed != 0)
		{
			send_social_list(*adder);
			mark_social_dirty(adder_id);
		}
	}

	void world_runtime::handle_social_remove(client_session& session,
	                                         const hb::shared::net::social_remove_request& request, double now)
	{
		namespace net = hb::shared::net;
		if (!take_social_request_token(session, now))
		{
			return;
		}
		std::int64_t removed_id = 0;
		std::string removed_name;
		const auto named = [&request](const std::string& name) { return hb::shared::ascii::iequals(name, request.name); };
		std::string_view table = character_ignores_table;
		if (request.kind == net::social_kind::friends)
		{
			table = character_friends_table;
			const auto found = std::ranges::find_if(session.friends, [&named](const social_friend& entry)
			                                        { return named(entry.shown.name); });
			if (found != session.friends.end())
			{
				removed_id = found->character_id;
				removed_name = found->shown.name;
				session.friends.erase(found);
			}
		}
		else
		{
			const auto found = std::ranges::find_if(session.ignores, [&named](const social_ignore& entry)
			                                        { return named(entry.name); });
			if (found != session.ignores.end())
			{
				removed_id = found->character_id;
				removed_name = found->name;
				session.ignores.erase(found);
			}
		}
		if (removed_id == 0)
		{
			send_social_result(session, request.kind, net::social_operation::remove, net::social_reason::not_listed,
			                   request.name);
			return;
		}
		enqueue_player_unit(session.character_id,
		                    single_statement_unit(unit_social_remove,
		                                          social_row_remove(table, session.character_id, removed_id)));
		send_social_result(session, request.kind, net::social_operation::remove, net::social_reason::ok, removed_name);
		send_social_list(session);
		mark_social_dirty(session.character_id);
	}

	void world_runtime::handle_social_visibility_set(client_session& session,
	                                                 const hb::shared::net::social_visibility_set& request, double now)
	{
		namespace net = hb::shared::net;
		if (!take_social_request_token(session, now))
		{
			session.social_list_owed = true; // the client already shows the new choice; the next tick snaps it back
			return;
		}
		if (request.field >= net::social_visibility_field_count ||
		    request.value > static_cast<std::uint8_t>(net::social_visibility::anyone))
		{
			send_social_result(session, net::social_kind::friends, net::social_operation::set_visibility,
			                   net::social_reason::bad_value, {});
			return;
		}
		const auto field = static_cast<net::social_visibility_field>(request.field);
		const auto value = static_cast<net::social_visibility>(request.value);
		session.social_visibility[request.field] = value;
		const std::string_view column =
			field == net::social_visibility_field::level ? level_visibility_column : map_visibility_column;
		enqueue_player_unit(session.character_id,
		                    single_statement_unit(unit_social_visibility,
		                                          character_row_update(session.character_id,
		                                                               {{std::string(column),
		                                                                 static_cast<std::int64_t>(request.value)}})));
		send_social_result(session, net::social_kind::friends, net::social_operation::set_visibility,
		                   net::social_reason::ok, {});
		send_social_list(session);
		mark_social_dirty(session.character_id);
	}

	bool world_runtime::take_social_request_token(client_session& session, double now)
	{
		if (!session.social_request_started)
		{
			session.social_request_started = true;
			session.social_request_tokens_seconds = now; // the first request of the session: the bucket starts full
			session.social_request_tokens = static_cast<double>(social_request_burst);
		}
		const double elapsed = std::max(0.0, now - session.social_request_tokens_seconds);
		session.social_request_tokens_seconds = now;
		session.social_request_tokens = std::min(static_cast<double>(social_request_burst),
		                                         session.social_request_tokens + elapsed / social_request_refill_seconds);
		if (session.social_request_tokens < 1.0)
		{
			return false;
		}
		session.social_request_tokens -= 1.0;
		return true;
	}

	void world_runtime::send_social_result(client_session& session, hb::shared::net::social_kind kind,
	                                       hb::shared::net::social_operation operation,
	                                       hb::shared::net::social_reason reason, std::string_view name)
	{
		hb::shared::net::social_result result;
		result.kind = kind;
		result.operation = operation;
		result.reason = reason;
		result.name = std::string(name);
		session.conn.queue_message(result.serialize());
	}

	bool world_runtime::lists_friend(const client_session& owner, std::int64_t character_id)
	{
		return std::ranges::any_of(owner.friends, [character_id](const social_friend& entry)
		                           { return entry.character_id == character_id; });
	}

	bool world_runtime::is_ignoring(const client_session& recipient, const client_session& sender)
	{
		const std::int64_t sender_id = sender.character_id;
		return std::ranges::any_of(recipient.ignores, [sender_id](const social_ignore& entry)
		                           { return entry.character_id == sender_id; });
	}

	bool world_runtime::ignore_blocks_chat(const client_session& recipient, const client_session& sender)
	{
		return !sender.gm_mode && is_ignoring(recipient, sender);
	}

	bool world_runtime::presence_field_visible(const client_session& subject, const client_session& viewer,
	                                           hb::shared::net::social_visibility_field field)
	{
		namespace net = hb::shared::net;
		switch (subject.social_visibility[static_cast<std::size_t>(field)])
		{
		case net::social_visibility::hidden:
			return false;
		case net::social_visibility::added:
			return lists_friend(subject, viewer.character_id);
		case net::social_visibility::anyone:
			return subject.entity.get_faction() == viewer.entity.get_faction();
		}
		return false;
	}

	hb::shared::net::friend_presence_entry world_runtime::presence_seen_by(const client_session& viewer,
	                                                                      const client_session* subject,
	                                                                      const std::string& name) const
	{
		namespace net = hb::shared::net;
		net::friend_presence_entry shown;
		shown.name = name;
		if (subject == nullptr || is_ignoring(*subject, viewer))
		{
			return shown; // offline, or ignoring the viewer: the same offline form, so ignoring never shows
		}
		shown.online = 1;
		if (presence_field_visible(*subject, viewer, net::social_visibility_field::level))
		{
			shown.level = static_cast<std::uint16_t>(subject->stats.level);
		}
		if (presence_field_visible(*subject, viewer, net::social_visibility_field::map))
		{
			shown.map_name = std::string(m_maps.label_of(subject->map_id));
		}
		return shown;
	}

	void world_runtime::mark_social_dirty(std::int64_t character_id)
	{
		m_social_dirty.push_back(character_id);
	}

	void world_runtime::update_friend_presence()
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			if (session.social_list_owed)
			{
				session.social_list_owed = false;
				send_social_list(session);
			}
			if (session.stats.level != session.social_seen_level || session.map_id != session.social_seen_map_id)
			{
				session.social_seen_level = session.stats.level;
				session.social_seen_map_id = session.map_id;
				mark_social_dirty(session.character_id);
			}
		}
		if (m_social_dirty.empty())
		{
			return;
		}
		const std::unordered_set<std::int64_t> dirty(m_social_dirty.begin(), m_social_dirty.end());
		m_social_dirty.clear();
		// One pass to index the online players, so each viewer's friends resolve without a scan apiece.
		std::unordered_map<std::int64_t, const client_session*> online;
		online.reserve(m_clients.size());
		for (const client_session& session : m_clients)
		{
			if (session.entered)
			{
				online.emplace(session.character_id, &session);
			}
		}
		for (client_session& viewer : m_clients)
		{
			if (!viewer.entered || viewer.friends.empty())
			{
				continue;
			}
			hb::shared::net::friend_presence bundle;
			for (social_friend& listed : viewer.friends)
			{
				if (!dirty.contains(listed.character_id))
				{
					continue;
				}
				const auto found = online.find(listed.character_id);
				const client_session* subject = found != online.end() ? found->second : nullptr;
				hb::shared::net::friend_presence_entry shown = presence_seen_by(viewer, subject, listed.shown.name);
				if (shown != listed.shown)
				{
					listed.shown = shown;
					bundle.entries.push_back(std::move(shown));
				}
			}
			if (!bundle.entries.empty())
			{
				viewer.conn.queue_message(bundle.serialize());
			}
		}
	}

} // namespace hb::server
