#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0732: /forgetspell <spell|all> [player=self] - takes a spell (HB-0733: or the whole book) from an online
	// character's book and tells its client (spell_forgotten). A spell a worn item grants stays castable through the grant.
	class cmd_forget_spell final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		[[nodiscard]] static chat_command_result forget_all(chat_command_context& context, std::int64_t target,
		                                                    const std::string& target_name);

		static constexpr std::size_t spell_at = 0;
		static constexpr std::size_t player_at = 1;
		static constexpr std::string_view ok_key = "chatcmd.forget_spell.ok";
		static constexpr std::string_view fail_spell_key = "chatcmd.forget_spell.fail.spell";
		static constexpr std::string_view fail_unknown_key = "chatcmd.forget_spell.fail.unknown";
		static constexpr std::string_view ok_all_key = "chatcmd.forget_spell.ok_all";
		static constexpr std::string_view fail_none_key = "chatcmd.forget_spell.fail.none";
		static constexpr std::string_view fail_player_key = "chatcmd.forget_spell.fail.player";
	};

} // namespace hb::server::chat_commands
