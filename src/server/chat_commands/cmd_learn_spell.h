#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hb::server
{
	struct spell_definition;
}

namespace hb::server::chat_commands
{

	// HB-0732: /learnspell <spell|all> [player=self] [force=false] - a learnable spell into an online character's
	// book, or every learnable one with "all". INT and Spirit are enforced as the shop enforces them; force is the
	// GM bypass. Never the shop's learn path: no gold, no shop.
	class cmd_learn_spell final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		[[nodiscard]] static chat_command_result learn_all(chat_command_context& context, std::int64_t target,
		                                                   const std::string& target_name, bool force);
		[[nodiscard]] static chat_command_result learn_one(chat_command_context& context, std::int64_t target,
		                                                   const std::string& target_name,
		                                                   const spell_definition& spell, bool force);

		static constexpr std::size_t spell_at = 0;
		static constexpr std::size_t player_at = 1;
		static constexpr std::size_t force_at = 2;
		static constexpr std::string_view ok_key = "chatcmd.learn_spell.ok";
		static constexpr std::string_view ok_all_key = "chatcmd.learn_spell.ok_all";
		static constexpr std::string_view fail_spell_key = "chatcmd.learn_spell.fail.spell";
		static constexpr std::string_view fail_known_key = "chatcmd.learn_spell.fail.known";
		static constexpr std::string_view fail_int_key = "chatcmd.learn_spell.fail.int";
		static constexpr std::string_view fail_spirit_key = "chatcmd.learn_spell.fail.spirit";
		static constexpr std::string_view fail_none_key = "chatcmd.learn_spell.fail.none";
		static constexpr std::string_view fail_player_key = "chatcmd.learn_spell.fail.player";
	};

} // namespace hb::server::chat_commands
