#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0905: /snow [depth] [--clear] - sets the snow depth (0 bare .. 1 deepest) on the GM's map now, --clear sets it
	// to 0, and bare it names the depth. A building's depth is its town's, so the town is what changes.
	class cmd_snow final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		// A typed depth as a number in 0..1; nullopt for anything else.
		[[nodiscard]] static std::optional<double> depth_named(std::string_view text);
		// A depth as the replies show it.
		[[nodiscard]] static std::string depth_text(double depth);

		static constexpr std::size_t depth_at = 0;
		static constexpr std::size_t clear_at = 1;
		static constexpr double bare_depth = 0.0;
		static constexpr double deepest_depth = 1.0;
		// {0} map {1} depth
		static constexpr std::string_view ok_key = "chatcmd.snow.ok";
		static constexpr std::string_view status_key = "chatcmd.snow.status";
		// {0} the typed text
		static constexpr std::string_view fail_value_key = "chatcmd.snow.fail.value";
		static constexpr std::string_view fail_both_key = "chatcmd.snow.fail.both";
		// {0} map
		static constexpr std::string_view fail_map_key = "chatcmd.snow.fail.map";
	};

} // namespace hb::server::chat_commands
