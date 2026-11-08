#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <optional>
#include <string>
#include <utility>

// HB-0886: /ban, /unban and /baninfo on the world's side - the database half on the persistence writer, the answer and
// the kick on the tick. Members declared in world_runtime.h.

namespace hb::server
{

	namespace
	{
		constexpr std::string_view job_ban_command = "ban command";
	}

	void world_runtime::request_ban_command(std::int64_t character_id, std::uint16_t command_id,
	                                        std::uint16_t request_id, hb::shared::game::ban_command command,
	                                        std::optional<hb::shared::game::ban_audit> audit)
	{
		const client_session* caller = find_session_by_character(character_id);
		if (caller == nullptr)
		{
			return;
		}
		// The job copies values only (R5); the runtime pointer rides to the completion, which runs on the tick.
		const std::uint64_t accept_sequence = caller->accept_sequence;
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_ban_command),
			[runtime, accept_sequence, command_id, request_id, command = std::move(command),
			 audit = std::move(audit)](hb::shared::db::connection& connection) -> persistence_completion
			{
				hb::shared::game::ban_reply reply;
				try
				{
					reply = hb::shared::game::run_ban_command(connection.view(hb::shared::db::schema_kind::player), command,
					                                          audit);
				}
				catch (const std::exception& failure)
				{
					log::error("ban command on '{}' failed: {}", command.target, failure.what());
				}
				return [runtime, accept_sequence, command_id, request_id, reply = std::move(reply)]()
				{ runtime->finish_ban_command(accept_sequence, command_id, request_id, reply); };
			}});
	}

	bool world_runtime::banned_this_run(std::int64_t account_id) const
	{
		const auto found = m_banned_accounts.find(account_id);
		return found != m_banned_accounts.end() &&
		       (found->second == 0 || hb::shared::util::to_db(hb::shared::util::now_unix_seconds()) < found->second);
	}

	void world_runtime::finish_ban_command(std::uint64_t accept_sequence, std::uint16_t command_id,
	                                       std::uint16_t request_id, const hb::shared::game::ban_reply& reply)
	{
		if (reply.kick_account_id.has_value())
		{
			const std::int64_t account_id = *reply.kick_account_id;
			std::size_t kicked = 0;
			for (client_session& session : m_clients)
			{
				if (session.account_id == account_id)
				{
					session.ban_kick = true;
					++kicked;
				}
			}
			// an entry the login server authorized just before the ban: its reservation goes, and a preload still
			// reading (or a claim) is refused from here on
			m_banned_accounts[account_id] = reply.kick_until;
			const std::size_t dropped = m_pending.cancel_account(account_id);
			log::info("ban: account {} banned - {} world session(s) closing, {} pending entr(ies) dropped", account_id,
			          kicked, dropped);
		}
		if (reply.lifted_account_id.has_value())
		{
			m_banned_accounts.erase(*reply.lifted_account_id);
		}
		client_session* caller = find_session_by_sequence(accept_sequence);
		if (caller == nullptr)
		{
			return;
		}
		hb::shared::net::chat_command_result result;
		result.command_id = command_id;
		result.request_id = request_id;
		result.code = reply.code;
		result.arguments = reply.args;
		caller->conn.queue_message(result.serialize());
	}

} // namespace hb::server
