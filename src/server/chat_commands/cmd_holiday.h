#pragma once

#include "server/chat_commands/chat_command.h"

#include "shared/game/holiday.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0751: /holiday [holiday] [--auto] - forces a holiday server-wide (every client re-skins its interiors), returns
	// to the date schedule with --auto, or answers the holiday in force when left bare. `none` forces no holiday.
	class cmd_holiday final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		// The holiday a typed tag names (any case); `none` is a valid force (no holiday), anything else is nullopt.
		[[nodiscard]] static std::optional<hb::shared::game::holiday> holiday_named(std::string_view text);

		using holiday = hb::shared::game::holiday;
		static constexpr std::array all_holidays = {holiday::none,     holiday::christmas, holiday::easter,
		                                                        holiday::halloween, holiday::carnival,  holiday::day_of_dead};
		static constexpr std::size_t holiday_at = 0;
		static constexpr std::size_t auto_at = 1;
		static constexpr std::string_view ok_key = "chatcmd.holiday.ok";
		static constexpr std::string_view ok_auto_key = "chatcmd.holiday.ok_auto";
		static constexpr std::string_view status_forced_key = "chatcmd.holiday.status.forced";
		static constexpr std::string_view status_scheduled_key = "chatcmd.holiday.status.scheduled";
		static constexpr std::string_view fail_unknown_key = "chatcmd.holiday.fail.unknown";
		static constexpr std::string_view fail_both_key = "chatcmd.holiday.fail.both";
	};

} // namespace hb::server::chat_commands
