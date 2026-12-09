#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0905: /weather [level] [--clear] - sets the weather level (0 dry .. 1 the heaviest storm) on the GM's map now,
	// --clear sets it dry, and bare it names the level. A building shows its town's sky, so the town is what changes.
	// The sim carries on from the new level as it does after any change.
	class cmd_weather final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		// A typed level as a number in 0..1; nullopt for anything else.
		[[nodiscard]] static std::optional<double> level_named(std::string_view text);
		// A level as the replies show it.
		[[nodiscard]] static std::string level_text(double level);

		static constexpr std::size_t level_at = 0;
		static constexpr std::size_t clear_at = 1;
		static constexpr double dry_level = 0.0;
		static constexpr double heaviest_level = 1.0;
		// {0} map {1} level
		static constexpr std::string_view ok_key = "chatcmd.weather.ok";
		static constexpr std::string_view status_key = "chatcmd.weather.status";
		// {0} the typed text
		static constexpr std::string_view fail_value_key = "chatcmd.weather.fail.value";
		static constexpr std::string_view fail_both_key = "chatcmd.weather.fail.both";
		// {0} map
		static constexpr std::string_view fail_map_key = "chatcmd.weather.fail.map";
	};

} // namespace hb::server::chat_commands
