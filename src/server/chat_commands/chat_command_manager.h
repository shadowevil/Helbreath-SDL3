#pragma once

#include "server/chat_commands/chat_command.h"

#include "shared/db/database.h"
#include "shared/game/chat_command_id.h"
#include "shared/game/chat_command_parse.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::server::chat_commands
{

	// The ids live in shared/ (HB-0617); every command file here names them unqualified.
	using hb::shared::game::chat_command_id;

	// HB-0478: the chat commands the world runs, by id. The classes register at boot (all_chat_commands.h); the
	// hb_world rows load beside them, and link() pairs the two: a row with no class, or a class with no usable row,
	// is logged once and never dispatched.
	class chat_command_manager
	{
	public:
		// Registers a command class; `args` go to its constructor (none for the game's own commands).
		template <typename command_type, typename... args_type>
		void add(chat_command_id id, args_type&&... args)
		{
			m_commands[id] = std::make_unique<command_type>(std::forward<args_type>(args)...);
		}
		// Unregisters a class before link() (HB-0568: a host dropping a game command); unknown ids are ignored.
		void remove(chat_command_id id)
		{
			m_commands.erase(id);
		}

		// hb_world chat_commands + chat_command_parameters; nullopt when a read failed.
		[[nodiscard]] static std::optional<std::vector<hb::shared::game::chat_command_def>> load_catalog(
			hb::shared::db::database& world);

		// hb_world roles.role_level, every level a character may hold; nullopt when the read failed.
		[[nodiscard]] static std::optional<std::vector<std::uint16_t>> load_role_levels(hb::shared::db::database& world);
		void set_role_levels(std::vector<std::uint16_t> levels)
		{
			m_role_levels = std::move(levels);
		}
		// A stored level hb_world roles defines (player, level 0, always counts).
		[[nodiscard]] bool is_known_role(std::int64_t level) const;

		// Holds `rows` and pairs them with the registered classes. Returns how many commands are live.
		std::size_t link(std::vector<hb::shared::game::chat_command_def> rows);

		// The live definition for `id`; nullptr when it has no row, no class, or neither.
		[[nodiscard]] const hb::shared::game::chat_command_def* find(std::uint16_t id) const;

		// A request checked against the live rows at `role_level`: the reply to send unless `reason` is ok, and the
		// parsed arguments when it is. A command above the role answers exactly as one that does not exist.
		struct resolution
		{
			chat_command_reason reason = chat_command_reason::unknown_command;
			hb::shared::net::chat_command_result reply;
			std::vector<hb::shared::game::parsed_argument> args;
		};
		[[nodiscard]] resolution resolve(const hb::shared::net::chat_command_request& request,
		                                 std::uint16_t role_level) const;

		// Runs a live command; the caller has validated its arguments against find(id).
		[[nodiscard]] chat_command_result execute(std::uint16_t id, chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) const;

		// The live definitions, for the per-session chat_commands cache blob.
		[[nodiscard]] const std::vector<hb::shared::game::chat_command_def>& live() const
		{
			return m_live;
		}

	private:
		std::unordered_map<chat_command_id, std::unique_ptr<chat_command>> m_commands;
		std::vector<hb::shared::game::chat_command_def> m_live;
		std::vector<std::uint16_t> m_role_levels;
	};

} // namespace hb::server::chat_commands
