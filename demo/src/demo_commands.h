#pragma once

#include "server/world_runtime.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace hb::server
{
	class creature_service;
	class item_service;
}

namespace hb::shared::db
{
	class database;
}

namespace hb::demo
{

	// HB-0568: the demo's world-control commands (/weather, /time, /spawn, /give, ...). Real chat commands: classes on
	// the world's public controls, registered and catalogued through the world's chat command extension; their rows
	// and text are data (content/demo_commands.json in the vault).
	class demo_commands
	{
	public:
		// What /give and /spawn resolve a name against: the world's services, alive while it runs.
		struct lookups
		{
			const hb::server::item_service& items;
			const hb::server::creature_service& creatures;
		};

		// Reads the rows from the vault and inserts their localization into the world schema; call before the world's
		// services load (the cache reads localization once). False after logging.
		[[nodiscard]] bool load(hb::shared::db::database& world);
		// The extension the world runtime takes; the services resolve item and creature references by name. It holds
		// this object, which must outlive the runtime.
		[[nodiscard]] hb::server::world_runtime::chat_command_extension extension(
			const hb::server::item_service& items, const hb::server::creature_service& creatures);

	private:
		static constexpr std::string_view commands_entry = "demo_commands.json"; // in the vault's content.hba

		std::vector<hb::shared::game::chat_command_def> m_rows;
		std::optional<lookups> m_lookups;
	};

} // namespace hb::demo
