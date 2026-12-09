#pragma once

#include "shared/util/claude_testing.h"

#include <cstdint>

namespace hb::shared::game
{

	// HB-0478/HB-0617: every chat command's id (shared: the client intercepts /to by it) - its hb_world
	// chat_commands.id. Never reused, never renumbered; dispatch is by this id alone, the invoker text is
	// only how a player types it.
	enum class chat_command_id : std::uint16_t
	{
		gm = 1,     // HB-0479: /gm [on|off]
		reload = 2, // HB-0477: /reload - data migrations, then a content sweep
		spawn = 3,  // HB-0587: /spawn <creature> <amount> [modifiers] - GM creatures that never respawn
		create_item = 4, // HB-0593: /createitem <item> [amount] [player] [force]
		remove_item = 5, // HB-0593: /removeitem <player> <item> [amount]
		to = 6,          // HB-0562: /to <player> - enters the client's whisper channel; a no-op on the server
		reply = 7,       // HB-0634: /r <message>
		reply_long = 8,  // HB-0634: /reply <message> - the same command
		rocks = 9,       // HB-0676: /rocks [map] - the map's rock spawner, to the console log
		teleport = 10,   // HB-0678: /teleport [on|off] - a GM's middle click teleports them
		god = 11,        // HB-0724: /god [on|off] - no harm lands on the GM and no creature hunts them
		set_level = 12,    // HB-0732: /setlevel <level> [player]
		set_stats = 13,    // HB-0732: /setstats <str> <vit> <dex> <int> <mag> <spi> <agi> [player]
		learn_spell = 14,  // HB-0732: /learnspell <spell|all> [player] [force]
		forget_spell = 15, // HB-0732: /forgetspell <spell> [player]
		holiday = 16,      // HB-0751: /holiday [holiday] [--auto] - force a holiday server-wide, or return to the schedule
		ability_ready = 17, // HB-0857: /abilityready [--player <name>] - a worn special ability's cooldown ends
		reset = 18,        // HB-0866: /reset <stat|mastery|profession|level> [--player <name>] - undo one kind of progress
		ban = 19,          // HB-0886: /ban <player> [--hours N | --days N] [--machine] [--account] <reason>
		unban = 20,        // HB-0886: /unban <player> [--account] [note]
		ban_info = 21,     // HB-0886: /baninfo <player> [--account]
		kill = 22,         // HB-0882: /kill --radius N - kills every creature within N tiles, crediting the GM
		set_skill = 23,    // HB-0903: /setskill <profession> <level> [--player <name>] - a profession's skill, learned when missing
		go_to = 24,        // HB-0718: /goto <map> [x y] [--player <name>] - a GM moves a character to a map and tile
		snow = 25,         // HB-0905: /snow [depth] [--clear] - the snow depth on the GM's map, or names it
		season = 26,       // HB-0905: /season [--date YYYY-MM-DD] [--off] - the season's date for this server run
		weather = 27,      // HB-0905: /weather [level] [--clear] - the weather level on the GM's map, or names it
#ifdef DEF_CLAUDE_TESTING
		// the self-tests' command: no hb_world row ever carries it
		self_test_probe = 0xFFFF,
#endif
	};

} // namespace hb::shared::game
