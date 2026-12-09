#pragma once

#include "server/chat_commands/chat_command_manager.h"
#include "server/chat_commands/cmd_ability_ready.h"
#include "server/chat_commands/cmd_ban.h"
#include "server/chat_commands/cmd_create_item.h"
#include "server/chat_commands/cmd_forget_spell.h"
#include "server/chat_commands/cmd_gm.h"
#include "server/chat_commands/cmd_go_to.h"
#include "server/chat_commands/cmd_god.h"
#include "server/chat_commands/cmd_holiday.h"
#include "server/chat_commands/cmd_kill.h"
#include "server/chat_commands/cmd_learn_spell.h"
#include "server/chat_commands/cmd_reload.h"
#include "server/chat_commands/cmd_remove_item.h"
#include "server/chat_commands/cmd_reset.h"
#include "server/chat_commands/cmd_reply.h"
#include "server/chat_commands/cmd_rocks.h"
#include "server/chat_commands/cmd_season.h"
#include "server/chat_commands/cmd_set_level.h"
#include "server/chat_commands/cmd_set_skill.h"
#include "server/chat_commands/cmd_set_stats.h"
#include "server/chat_commands/cmd_snow.h"
#include "server/chat_commands/cmd_weather.h"
#include "server/chat_commands/cmd_spawn.h"
#include "server/chat_commands/cmd_teleport.h"
#include "server/chat_commands/cmd_to.h"

// Every chat command's registration (HB-0478): one line per command, manager.add<cmd_x>(chat_command_id::x).

namespace hb::server::chat_commands
{

	inline void register_all(chat_command_manager& manager)
	{
		manager.add<cmd_gm>(chat_command_id::gm);
		manager.add<cmd_reload>(chat_command_id::reload);
		manager.add<cmd_spawn>(chat_command_id::spawn);
		manager.add<cmd_create_item>(chat_command_id::create_item);
		manager.add<cmd_remove_item>(chat_command_id::remove_item);
		manager.add<cmd_to>(chat_command_id::to);
		manager.add<cmd_reply>(chat_command_id::reply);
		manager.add<cmd_reply>(chat_command_id::reply_long);
		manager.add<cmd_rocks>(chat_command_id::rocks);
		manager.add<cmd_teleport>(chat_command_id::teleport);
		manager.add<cmd_god>(chat_command_id::god);
		manager.add<cmd_set_level>(chat_command_id::set_level);
		manager.add<cmd_set_stats>(chat_command_id::set_stats);
		manager.add<cmd_learn_spell>(chat_command_id::learn_spell);
		manager.add<cmd_forget_spell>(chat_command_id::forget_spell);
		manager.add<cmd_holiday>(chat_command_id::holiday);
		manager.add<cmd_ability_ready>(chat_command_id::ability_ready);
		manager.add<cmd_reset>(chat_command_id::reset);
		manager.add<cmd_ban>(chat_command_id::ban);
		manager.add<cmd_unban>(chat_command_id::unban);
		manager.add<cmd_ban_info>(chat_command_id::ban_info);
		manager.add<cmd_kill>(chat_command_id::kill);
		manager.add<cmd_set_skill>(chat_command_id::set_skill);
		manager.add<cmd_go_to>(chat_command_id::go_to);
		manager.add<cmd_snow>(chat_command_id::snow);
		manager.add<cmd_season>(chat_command_id::season);
		manager.add<cmd_weather>(chat_command_id::weather);
	}

} // namespace hb::server::chat_commands
