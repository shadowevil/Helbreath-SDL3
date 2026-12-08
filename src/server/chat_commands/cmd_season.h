#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0905: /season [--date YYYY-MM-DD] [--off] - runs the season on another date for this server run (testers
	// preview December in any month), --off returns to the real date, and bare it names the season in force. The
	// date decides only snow or rain, the hold and the storm cap: no snow lands without snowfall.
	class cmd_season final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		// The season in force as the reply names it.
		[[nodiscard]] static chat_command_result status_of(const world_runtime& world);

		static constexpr std::size_t date_at = 0;
		static constexpr std::size_t off_at = 1;
		// {0} date {1} storm cap {2} hold
		static constexpr std::string_view status_forced_snow_key = "chatcmd.season.status.forced.snow";
		static constexpr std::string_view status_real_snow_key = "chatcmd.season.status.real.snow";
		// {0} date
		static constexpr std::string_view status_forced_rain_key = "chatcmd.season.status.forced.rain";
		static constexpr std::string_view status_real_rain_key = "chatcmd.season.status.real.rain";
		// {0} the typed text
		static constexpr std::string_view fail_date_key = "chatcmd.season.fail.date";
		static constexpr std::string_view fail_both_key = "chatcmd.season.fail.both";
	};

} // namespace hb::server::chat_commands
