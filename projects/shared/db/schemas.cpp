#include "shared/db/schemas.h"

namespace hb::shared::db
{

const std::vector<migration>& player_migrations()
{
	static const std::vector<migration> steps = {
		{1, "accounts table",
		 "CREATE TABLE accounts ("
		 "  id INTEGER PRIMARY KEY,"
		 "  name TEXT NOT NULL UNIQUE COLLATE NOCASE,"
		 "  password_hash TEXT NOT NULL,"
		 "  password_salt TEXT NOT NULL,"
		 "  email TEXT NOT NULL DEFAULT '',"
		 "  created_at INTEGER NOT NULL,"
		 "  last_login_at INTEGER NOT NULL DEFAULT 0"
		 ");"},
		{2, "characters table",
		 "CREATE TABLE characters ("
		 "  id INTEGER PRIMARY KEY,"
		 "  account_id INTEGER NOT NULL REFERENCES accounts(id),"
		 "  name TEXT NOT NULL UNIQUE COLLATE NOCASE,"
		 "  sex INTEGER NOT NULL,"
		 "  skin INTEGER NOT NULL,"
		 "  hair_style INTEGER NOT NULL,"
		 "  hair_color INTEGER NOT NULL,"
		 "  underwear_color INTEGER NOT NULL,"
		 "  strength INTEGER NOT NULL,"
		 "  vitality INTEGER NOT NULL,"
		 "  dexterity INTEGER NOT NULL,"
		 "  intelligence INTEGER NOT NULL,"
		 "  magic INTEGER NOT NULL,"
		 "  charisma INTEGER NOT NULL,"
		 "  level INTEGER NOT NULL DEFAULT 1,"
		 "  created_at INTEGER NOT NULL"
		 ");"
		 "CREATE INDEX idx_characters_account ON characters(account_id);"},
		// character_items / character_skills arrive with the persistence design.
		// RULE: every table hanging off a character declares
		//   character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE
		// (foreign keys are enforced at open), so deleting a character cascades
		// through everything it owns - items, skills, future state - in one delete.
	};
	return steps;
}

const std::vector<migration>& gamedata_migrations()
{
	// content tables (items, npcs, magic, skills, drops) arrive as each original
	// config table is ported into the database
	static const std::vector<migration> steps = {};
	return steps;
}

const std::vector<migration>& world_migrations()
{
	// ground_items / npc_spawns arrive with the world simulation
	static const std::vector<migration> steps = {};
	return steps;
}

} // namespace hb::shared::db
