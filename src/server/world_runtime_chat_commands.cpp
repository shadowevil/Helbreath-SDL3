#include "world_runtime.h"

#include "persistence_player.h"

#include "chat_commands/all_chat_commands.h"

#include "shared/game/chat_command_parse.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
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
	} // namespace

	void world_runtime::load_chat_commands(hb::shared::db::database& world)
	{
		chat_commands::register_all(m_chat_commands);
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
		const std::size_t live = m_chat_commands.link(rows.value_or(std::vector<hb::shared::game::chat_command_def>{}));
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

	void world_runtime::handle_chat_command(client_session& session,
	                                        const hb::shared::net::chat_command_request& request, double now)
	{
		namespace net = hb::shared::net;
		using chat_commands::chat_command_reason;
		const std::uint16_t role = effective_role(session);

		chat_command_reason reason = chat_command_reason::ok;
		chat_commands::chat_command_result detail;
		net::chat_command_result reply;
		reply.command_id = request.command_id;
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
				                                            session.name, request.request_id};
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
		log::debug("chat command {} from '{}' (role {}): reason {}", request.command_id, session.name, role,
		           static_cast<std::uint16_t>(reason));
		reply.request_id = request.request_id; // every path, rate_limited included, answers the request it came from
		if (!detail.deferred)
		{
			session.conn.queue_message(reply.serialize()); // a deferred command answers itself later
		}
		if (role > hb::shared::game::player_role_level)
		{
			enqueue_player_unit(session.character_id, chat_command_audit_unit(session, request, reason, detail,
			                                                                  m_command_log_ids.take()));
		}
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
		             {"result_code", static_cast<std::int64_t>(reason)}};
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
			              {"color_id", item.color_id}};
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
		hb::shared::net::entity_gm_mode_changed message;
		message.object_id = session->entity.id();
		message.gm_mode = on ? 1 : 0;
		broadcast_to_observers_of(message.object_id, message.serialize(), true);
		log::info("gm mode {} for '{}'", on ? "on" : "off", session->name);
		return true;
	}

	void world_runtime::send_own_gm_mode(client_session& session)
	{
		if (!session.gm_mode)
		{
			return;
		}
		hb::shared::net::entity_gm_mode_changed message;
		message.object_id = session.entity.id();
		message.gm_mode = 1;
		session.conn.queue_message(message.serialize());
	}

	std::vector<std::uint8_t> world_runtime::chat_commands_blob(std::uint16_t role_level) const
	{
		return hb::shared::game::serialize_chat_commands_blob(m_chat_commands.live(), role_level);
	}

	void world_runtime::send_chat_commands(client_session& session)
	{
		hb::shared::net::cache_update update;
		update.resource = static_cast<std::uint16_t>(hb::shared::net::cache_resource::chat_commands);
		update.bytes = chat_commands_blob(effective_role(session));
		update.server_hash = hb::shared::util::fnv1a_64(std::span<const std::uint8_t>(update.bytes));
		session.conn.queue_message(update.serialize());
	}

} // namespace hb::server
