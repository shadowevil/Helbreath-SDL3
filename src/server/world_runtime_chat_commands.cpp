#include "world_runtime.h"

#include "persistence_player.h"

#include "chat_commands/all_chat_commands.h"

#include "shared/game/chat_command_parse.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's chat commands (HB-0478): dispatch, the per-session command list and the audit.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace
	{
		// hb_player chat_command_log.arguments is VARCHAR(255)
		constexpr std::size_t audit_arguments_size = 255;
		constexpr char audit_argument_separator = ' ';
		// chat_command_log's result column (chat_command_audit_unit writes it as result_code too)
		constexpr std::string_view audit_result_column = "result_code";
	} // namespace

	void world_runtime::load_chat_commands(hb::shared::db::database& world)
	{
		chat_commands::register_all(m_chat_commands);
		if (m_chat_command_extension.register_commands)
		{
			m_chat_command_extension.register_commands(m_chat_commands);
		}
		std::optional<std::vector<std::uint16_t>> roles = chat_commands::chat_command_manager::load_role_levels(world);
		if (!roles.has_value())
		{
			log::warning("chat commands: hb_world roles could not be read - every character acts as a player");
		}
		m_chat_commands.set_role_levels(roles.value_or(std::vector<std::uint16_t>{}));
		std::optional<std::vector<hb::shared::game::chat_command_def>> rows =
			chat_commands::chat_command_manager::load_catalog(world);
		if (!rows.has_value())
		{
			log::warning("chat commands: hb_world chat_commands could not be read - no command is live");
		}
		std::vector<hb::shared::game::chat_command_def> catalog =
			rows.value_or(std::vector<hb::shared::game::chat_command_def>{});
		if (m_chat_command_extension.amend_catalog)
		{
			m_chat_command_extension.amend_catalog(catalog);
		}
		const std::size_t live = m_chat_commands.link(std::move(catalog));
		log::info("chat commands: {} live, {} role(s)", live, roles.has_value() ? roles->size() : 0);
	}

	std::uint16_t world_runtime::effective_role(const client_session& session)
	{
		if (!session.gm_available)
		{
			return hb::shared::game::player_role_level;
		}
		return session.role_level;
	}

	std::uint16_t world_runtime::command_role(const client_session& session, std::uint16_t command_id) const
	{
		const std::uint16_t role = effective_role(session);
#ifdef DEF_CLAUDE_TESTING
		const hb::shared::game::chat_command_def* command = m_chat_commands.find(command_id);
		if (command != nullptr && bot_granted(session, command_id))
		{
			return std::max(role, command->role_level);
		}
#else
		static_cast<void>(command_id);
#endif
		return role;
	}

#ifdef DEF_CLAUDE_TESTING
	bool world_runtime::bot_granted(const client_session& session, std::uint16_t command_id)
	{
		return session.bot && std::ranges::any_of(bot_granted_commands, [command_id](chat_commands::chat_command_id id)
		                                          { return static_cast<std::uint16_t>(id) == command_id; });
	}
#endif

	void world_runtime::handle_chat_command(client_session& session,
	                                        const hb::shared::net::chat_command_request& request, double now)
	{
		namespace net = hb::shared::net;
		using chat_commands::chat_command_reason;
		const std::uint16_t role = command_role(session, request.command_id);

		chat_command_reason reason = chat_command_reason::ok;
		chat_commands::chat_command_result detail;
		net::chat_command_result reply;
		reply.command_id = request.command_id;
		// The audit row's id, taken before the command runs so what it makes can name it (HB-0885 origin_ref)
		const bool audited = role > hb::shared::game::player_role_level;
		const std::optional<std::int64_t> log_id =
			audited ? std::optional<std::int64_t>(m_command_log_ids.take()) : std::nullopt;
		if (!take_chat_token(session, now))
		{
			reason = chat_command_reason::rate_limited;
			reply.code = net::chat_command_notice::rate_limited;
		}
		else
		{
			chat_commands::chat_command_manager::resolution resolved = m_chat_commands.resolve(request, role);
			reason = resolved.reason;
			reply = std::move(resolved.reply);
			if (reason == chat_command_reason::ok)
			{
				chat_commands::chat_command_context context{*this, session.character_id, session.account_id, role,
				                                            session.name, request.request_id, log_id};
#ifdef DEF_CLAUDE_TESTING
				// a bot below the command's own role runs it by the grant alone (HB-0732)
				context.bot_grant = role > effective_role(session);
#endif
				detail = m_chat_commands.execute(request.command_id, context, resolved.args);
				reply.code = detail.code;
				reply.arguments = detail.args;
				if (detail.code == net::chat_command_notice::bad_value)
				{
					reason = chat_command_reason::bad_value; // a value only the command could judge
				}
				else if (detail.code != net::chat_command_notice::ok)
				{
					reason = chat_command_reason::command_failed;
				}
			}
		}
		const std::uint16_t true_role = effective_role(session);
		log::debug("chat command {} from '{}' (role {}): reason {}", request.command_id, session.name, true_role,
		           static_cast<std::uint16_t>(reason));
#ifdef DEF_CLAUDE_TESTING
		// The audit row holds the true role and has no field for the grant (HB-0732), so the grant is noted here.
		if (role > true_role)
		{
			log::info("chat command {} from '{}' ran by a bot grant at role {} (audited as role {}): reason {}",
			          request.command_id, session.name, role, true_role, static_cast<std::uint16_t>(reason));
		}
#endif
		reply.request_id = request.request_id; // every path, rate_limited included, answers the request it came from
		if (!detail.deferred)
		{
			session.conn.queue_message(reply.serialize()); // a deferred command answers itself later
		}
		if (detail.ban_job.has_value())
		{
			// HB-0886: the ban and its audit row commit together on the writer (contract 7.2)
			std::optional<hb::shared::game::ban_audit> audit;
			if (audited)
			{
				write_unit unit = chat_command_audit_unit(session, request, reason, detail, *log_id);
				audit = hb::shared::game::ban_audit{std::move(unit.ops[0].table), std::move(unit.ops[0].values),
				                                    std::string(audit_result_column),
				                                    static_cast<std::int64_t>(chat_command_reason::ok),
				                                    static_cast<std::int64_t>(chat_command_reason::command_failed)};
			}
			request_ban_command(session.character_id, request.command_id, request.request_id,
			                    std::move(*detail.ban_job), std::move(audit));
			return;
		}
		if (audited)
		{
			enqueue_player_unit(session.character_id, chat_command_audit_unit(session, request, reason, detail, *log_id));
		}
	}

	void world_runtime::handle_chat_value_query(client_session& session,
	                                            const hb::shared::net::chat_value_query& query, double now)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		if (!take_value_query_token(session, now))
		{
			return; // a dropdown re-asks; excess is dropped without a word
		}
		net::chat_value_options reply;
		reply.query_id = query.query_id;
		reply.status = net::chat_value_status::denied;
		const std::uint16_t role = command_role(session, query.command_id);
		const game::chat_command_def* command = m_chat_commands.find(query.command_id);
		const bool allowed = command != nullptr && role >= command->role_level &&
		                     query.position < command->parameters.size() &&
		                     command->parameters[query.position].value_kind == game::chat_value_kind::held_item_ref &&
		                     role >= command->parameters[query.position].role_level;
		if (allowed)
		{
			const client_session* target = find_session_by_name(query.player_name);
			reply.status = target != nullptr ? net::chat_value_status::ok : net::chat_value_status::player_not_found;
			if (target != nullptr)
			{
				reply.entries = held_item_entries(*target);
			}
		}
		log::debug("chat value query {} for command {} position {} from '{}': status {}, {} entr(ies)",
		           query.query_id, query.command_id, query.position, session.name,
		           static_cast<int>(reply.status), reply.entries.size());
		session.conn.queue_message(reply.serialize());
	}

	bool world_runtime::take_value_query_token(client_session& session, double now)
	{
		if (!session.value_query_started)
		{
			session.value_query_started = true;
			session.value_query_tokens_seconds = now; // the first query of the session: the bucket starts full
			session.value_query_tokens = static_cast<double>(value_query_burst);
		}
		const double elapsed = std::max(0.0, now - session.value_query_tokens_seconds);
		session.value_query_tokens_seconds = now;
		session.value_query_tokens = std::min(static_cast<double>(value_query_burst),
		                                      session.value_query_tokens + elapsed / value_query_refill_seconds);
		if (session.value_query_tokens < 1.0)
		{
			return false;
		}
		session.value_query_tokens -= 1.0;
		return true;
	}

	std::vector<hb::shared::net::chat_value_entry> world_runtime::held_item_entries(const client_session& session)
	{
		std::vector<hb::shared::net::chat_value_entry> entries;
		for (const hb::shared::net::inventory_item& owned : session.inventory)
		{
			if (owned.location != location_inventory && owned.location != location_equipped)
			{
				continue;
			}
			// HB-0840 W.9b: one entry per (item, affix), so an affixed copy lists apart and names its affix
			const std::uint16_t affix_id = owned.affix.affix_id;
			const auto found = std::ranges::find_if(entries, [&owned, affix_id](const hb::shared::net::chat_value_entry& held)
			                                        { return held.item_id == owned.item_id && held.affix_id == affix_id; });
			hb::shared::net::chat_value_entry& entry =
				found != entries.end()
					? *found
					: entries.emplace_back(hb::shared::net::chat_value_entry{.item_id = owned.item_id, .affix_id = affix_id});
			const std::uint64_t summed = static_cast<std::uint64_t>(entry.quantity) + owned.quantity;
			constexpr std::uint64_t quantity_ceiling = std::numeric_limits<std::uint32_t>::max(); // the wire's u32
			entry.quantity = static_cast<std::uint32_t>(std::min(summed, quantity_ceiling));
			if (owned.location == location_equipped)
			{
				entry.flags |= hb::shared::net::chat_value_flag_worn;
			}
		}
		return entries; // one per distinct item, so never past the inventory's own bound
	}

	write_unit world_runtime::chat_command_audit_unit(const client_session& session,
	                                                  const hb::shared::net::chat_command_request& request,
	                                                  chat_commands::chat_command_reason reason,
	                                                  const chat_commands::chat_command_result& detail,
	                                                  std::int64_t log_id)
	{
		std::string arguments;
		for (const std::string& argument : request.arguments)
		{
			if (!arguments.empty())
			{
				arguments.push_back(audit_argument_separator);
			}
			arguments += argument;
		}
		if (arguments.size() > audit_arguments_size)
		{
			arguments.resize(audit_arguments_size);
		}
		write_op op;
		op.kind = write_kind::insert;
		op.schema = hb::shared::db::schema_kind::player;
		op.table = std::string(chat_command_log_table);
		// logged_at is the column's default (UNIX_TIMESTAMP()); the server-assigned id is the replay key
		const std::string key(chat_command_log_key);
		op.values = {{key, log_id},
		             {"account_id", session.account_id},
		             {"character_id", session.character_id},
		             {"role_level", static_cast<std::int64_t>(effective_role(session))},
		             {"command_id", static_cast<std::int64_t>(request.command_id)},
		             {"arguments", std::move(arguments)},
		             {std::string(audit_result_column), static_cast<std::int64_t>(reason)}};
		if (detail.target_character_id.has_value())
		{
			op.values["target_character_id"] = *detail.target_character_id;
		}
		op.condition = {{key, log_id}};
		write_unit unit = atomic_unit(chat_command_log_table);
		unit.ops.push_back(std::move(op));
		for (const chat_commands::chat_command_created_item& item : detail.created_items)
		{
			write_op row;
			row.kind = write_kind::insert;
			row.schema = hb::shared::db::schema_kind::player;
			row.table = std::string(chat_command_log_items_table);
			row.values = {{"log_id", log_id},
			              {"player_item_id", item.player_item_id},
			              {"item_id", item.item_id},
			              {"quantity", item.quantity},
			              {"color_id", item.color_id},
			              {"direction", static_cast<std::int64_t>(item.direction)}};
			// HB-0840: the created copy's affix, NULL for none (no key: the audit outlives a retired affix)
			row.values["affix_id"] =
				item.affix_id != 0 ? hb::shared::db::value{item.affix_id} : hb::shared::db::value{nullptr};
			// HB-0898: a copy of the uiid, no key, so the trail survives the item's moves; NULL for a stack
			row.values["uiid"] = item.uiid != 0 ? hb::shared::db::value{static_cast<std::int64_t>(item.uiid)}
			                                    : hb::shared::db::value{nullptr};
			row.condition = {{"log_id", log_id}, {"player_item_id", item.player_item_id}};
			unit.ops.push_back(std::move(row));
		}
		return unit;
	}

	std::optional<bool> world_runtime::gm_mode_of(std::int64_t character_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return session->gm_mode;
	}

	bool world_runtime::set_gm_mode(std::int64_t character_id, bool on)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return false;
		}
		session->gm_mode = on;
		announce_gm_mode(*session);
		log::info("gm mode {} for '{}'", on ? "on" : "off", session->name);
		return true;
	}

	std::uint8_t world_runtime::announced_gm_mode(const client_session& session)
	{
		if (session.gm_mode)
		{
			return hb::shared::net::gm_mode_gm;
		}
#ifdef DEF_CLAUDE_TESTING
		if (session.bot)
		{
			return hb::shared::net::gm_mode_bot;
		}
#endif
		return hb::shared::net::gm_mode_none;
	}

	void world_runtime::announce_gm_mode(client_session& session)
	{
		hb::shared::net::entity_gm_mode_changed message;
		message.object_id = session.entity.id();
		message.gm_mode = announced_gm_mode(session);
		broadcast_to_observers_of(message.object_id, message.serialize(), true);
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::handle_agent_flags(client_session& session, const hb::shared::net::agent_flags& request)
	{
		const bool bot = (request.flags & hb::shared::net::agent_flag_bot) != 0;
		if (!session.entered)
		{
			return;
		}
		// The god bit is honoured only on a bot, and clears with it (HB-0724).
		const bool god = bot && (request.flags & hb::shared::net::agent_flag_god) != 0;
		if (session.bot_god != god)
		{
			session.bot_god = god;
			if (in_god_mode(session))
			{
				release_creature_locks_on(session.entity.id(), m_now_seconds);
			}
			log::info("bot god mode {} for '{}'", god ? "on" : "off", session.name);
		}
		if (session.bot == bot)
		{
			return;
		}
		session.bot = bot;
		announce_gm_mode(session);
		send_chat_commands(session); // HB-0732: the bot grants join or leave the command list
		log::info("bot {} for '{}'", bot ? "on" : "off", session.name);
	}
#endif

	bool world_runtime::in_god_mode(const client_session& session)
	{
#ifdef DEF_CLAUDE_TESTING
		if (session.bot_god)
		{
			return true;
		}
#endif
		return session.gm_god;
	}

	std::optional<bool> world_runtime::gm_god_of(std::int64_t character_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return session->gm_god;
	}

	std::optional<bool> world_runtime::set_gm_god(std::int64_t character_id, bool on)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		session->gm_god = on;
		const bool in_force = in_god_mode(*session);
		if (in_force)
		{
			release_creature_locks_on(session->entity.id(), m_now_seconds);
		}
		log::info("gm god mode {} for '{}' (god mode in force: {})", on ? "on" : "off", session->name, in_force);
		return in_force;
	}

	std::optional<bool> world_runtime::gm_teleport_of(std::int64_t character_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return session->gm_teleport;
	}

	bool world_runtime::set_gm_teleport(std::int64_t character_id, bool on)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return false;
		}
		session->gm_teleport = on;
		log::info("gm teleport {} for '{}'", on ? "on" : "off", session->name);
		return true;
	}

	void world_runtime::send_own_gm_mode(client_session& session)
	{
		if (announced_gm_mode(session) == hb::shared::net::gm_mode_none)
		{
			return;
		}
		hb::shared::net::entity_gm_mode_changed message;
		message.object_id = session.entity.id();
		message.gm_mode = announced_gm_mode(session);
		session.conn.queue_message(message.serialize());
	}

	std::vector<std::uint8_t> world_runtime::chat_commands_blob(const client_session& session) const
	{
		const std::uint16_t role = effective_role(session);
#ifdef DEF_CLAUDE_TESTING
		if (session.bot)
		{
			// A granted command is listed as at the session's role, with the parameters its own row level shows.
			std::vector<hb::shared::game::chat_command_def> listed = m_chat_commands.live();
			for (hb::shared::game::chat_command_def& command : listed)
			{
				if (command.role_level <= role || !bot_granted(session, command.id))
				{
					continue;
				}
				for (hb::shared::game::chat_command_parameter_def& parameter : command.parameters)
				{
					parameter.role_level = parameter.role_level <= command.role_level ? role : parameter.role_level;
				}
				command.role_level = role;
			}
			return hb::shared::game::serialize_chat_commands_blob(listed, role);
		}
#endif
		return hb::shared::game::serialize_chat_commands_blob(m_chat_commands.live(), role);
	}

	void world_runtime::send_chat_commands(client_session& session)
	{
		hb::shared::net::cache_update update;
		update.resource = static_cast<std::uint16_t>(hb::shared::net::cache_resource::chat_commands);
		update.bytes = chat_commands_blob(session);
		update.server_hash = hb::shared::util::fnv1a_64(std::span<const std::uint8_t>(update.bytes));
		session.conn.queue_message(update.serialize());
	}

} // namespace hb::server
