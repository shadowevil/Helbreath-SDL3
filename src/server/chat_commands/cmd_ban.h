#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0886: /ban <player> [--hours N | --days N] [--machine] [--account] <reason> - permanent by default, temporary
	// with a duration, and with --machine every machine the account used too (always permanent). Answers later.
	class cmd_ban final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t player_at = 0;
		static constexpr std::size_t hours_at = 1;
		static constexpr std::size_t days_at = 2;
		static constexpr std::size_t machine_at = 3;
		static constexpr std::size_t account_at = 4;
		static constexpr std::size_t reason_at = 5;
		static constexpr std::string_view fail_duration_both_key = "chatcmd.ban.fail.duration_both";
		static constexpr std::string_view fail_duration_key = "chatcmd.ban.fail.duration";
		static constexpr std::string_view fail_machine_duration_key = "chatcmd.ban.fail.machine_duration";
	};

	// HB-0886: /unban <player> [--account] [note] - lifts every active ban of the account. Answers later.
	class cmd_unban final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t player_at = 0;
		static constexpr std::size_t account_at = 1;
		static constexpr std::size_t note_at = 2;
	};

	// HB-0886: /baninfo <player> [--account] - the account's active ban, or how many it held. Answers later.
	class cmd_ban_info final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t player_at = 0;
		static constexpr std::size_t account_at = 1;
	};

} // namespace hb::server::chat_commands
