#include "schema/models/models.h"
#include "shared/net/protocol.h"

// player - accounts, characters and their belongings
//
// SCHEMA ONLY, AND NEVER A SEED. Nothing here ships rows, and a data migration that touches these
// tables is a backfill, never a seed.
//
// DISPOSABLE WHILE THE PROJECT IS IN DEVELOPMENT (user rule, 2026-09-16: "anything in the
// user-space is temporary, so can be lost"). A change to this model may be deployed by dropping the
// schema and letting the login server build it fresh, not by migrating it - which is why the keys and
// guards below can be exactly what the standards ask for without a path for existing rows. Only the
// world schema's rows must survive a change.
//
// THIS SCHEMA POINTS INTO WORLD through real cross-schema keys (P4): character_position.map_id ->
// maps(id), character_spells.spell_id -> spells(id), player_items.item_id -> items(id). So it is
// ensured AFTER world, by the login server once the world server has built it.
//
// GAMEDATA POINTS IN HERE (buyback_history, ground_items.owner_character_id), so gamedata is
// ensured after this one.

namespace hb::shared::schema::models
{

	namespace
	{

		// Sized by their wire fields (C2a); the login server refuses anything longer.
		constexpr int account_name_max_length = static_cast<int>(hb::shared::net::account_name_size);
		constexpr int account_email_max_length = static_cast<int>(hb::shared::net::account_email_size);
		constexpr int character_name_max_length = static_cast<int>(hb::shared::net::character_name_size);

		schemata::Model build()
		{
			schemata::Model model;
			declare_collations(model);

			{
				table_builder t("accounts");
				t.integer("id").key().autoincrement();
				t.text("name").nocase().unique().max_length(account_name_max_length);
				t.text("password_hash");
				t.text("password_salt");
				// Required, and with no default: an account is created with the address it registered with,
				// and '' is not an address. Bounded by its wire field (C2a).
				t.text("email").max_length(account_email_max_length);
				// Unix seconds.
				t.integer("created_at");
				// Unix seconds, or NULL for an account that has never logged in.
				t.integer("last_login_at").null();
				model.add_table(t.take());
			}

			{
				table_builder t("character_position");
				// One row per character, keyed BY it: always characters.id, written explicitly, so key() and
				// no rowid() (no AUTO_INCREMENT on MySQL; plan sect. 2.3).
				t.integer("character_id").key();
				// world maps(id). NO ACTION: a map a character stands on cannot be deleted from under it (X2).
				t.integer("map_id");
				t.integer("x");
				t.integer("y");
				t.integer("direction");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::no_action);
				t.index("idx_character_position_map_id", {"map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("character_spells");
				t.integer("id").key().rowid();
				t.integer("account_id");
				t.integer("character_id");
				// world spells(id). CASCADE: a spell removed from the world leaves every spell book (X3).
				t.integer("spell_id");
				// account_id is a REDUNDANT copy of the character's account, so the database ties the two:
				// a row whose account is not its character's is refused, and deleting the character removes
				// the row. The composite key replaces the old single-column key on character_id.
				t.references_composite({"character_id", "account_id"}, "characters", {"id", "account_id"},
				                       schemata::ReferentialAction::cascade);
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references_in("spell_id", "world", "spells", "id", schemata::ReferentialAction::cascade);
				// A character's identity in its spell book; account_id is never part of it. It also leads with
				// character_id, which is what the composite key above needs indexed.
				t.unique_index("UX_character_spells_character_id_spell_id", {"character_id", "spell_id"});
				t.index("idx_character_spells_account_id", {"account_id"});
				// The unique key has spell_id second, so it does not lead an index there without this one.
				t.index("idx_character_spells_spell_id", {"spell_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("characters");
				t.integer("id").key().autoincrement();
				t.integer("account_id");
				t.text("name").nocase().unique().max_length(character_name_max_length);
				t.integer("sex");
				t.integer("skin");
				t.integer("hair_style");
				t.integer("hair_color");
				t.integer("underwear_color");
				t.integer("strength");
				t.integer("vitality");
				t.integer("dexterity");
				t.integer("intelligence");
				t.integer("magic");
				t.integer("charisma");
				t.integer("level").defaults("1");
				// Unix seconds.
				t.integer("created_at");
				t.integer("hunger").defaults("100");
				t.integer("faction").defaults("0");
				// The PvP opt-in, hb::shared::game::engagement: 0 civilian, 1 combatant - an on/off flag, and
				// .claude/design/combat_design.md documents no third value.
				t.integer("engagement").defaults("0").flag();
				// How many times the character has been branded criminal. Replaces the old is_criminal, which
				// was a count in all but name - a flag cannot say "twice".
				t.integer("criminal_count").defaults("0").check("criminal_count >= 0");
				// The current pools, or NULL for "not stored yet": a character that has never been saved
				// enters at full, derived from its stats. Was -1 standing in for that; NULL is what unset
				// means (models.h).
				t.integer("cur_hp").null();
				t.integer("cur_mp").null();
				t.integer("cur_sp").null();
				t.integer("experience").defaults("0");
				t.integer("spirit").defaults("10");
				t.integer("agility").defaults("10");
				t.integer("unspent_stat_points").defaults("0");
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::no_action);
				t.index("idx_characters_account", {"account_id"});
				// The parent key of every (character_id, account_id) reference below. SQLite refuses a
				// composite foreign key whose parent columns carry no unique key of exactly that shape.
				t.unique_index("UX_characters_id_account_id", {"id", "account_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("player_items");
				t.integer("guid").key().rowid();
				t.integer("account_id");
				// NULL = account storage, held by no character. A NULL in a composite key's column switches
				// the key off for that row (MATCH SIMPLE), which is exactly the meaning wanted.
				t.integer("character_id").null();
				// world items(id). NO ACTION: an item somebody owns cannot be deleted from the world (X1).
				t.integer("item_id");
				t.integer("quantity").defaults("1");
				t.integer("location").defaults("0");
				t.integer("pos_x").defaults("0");
				t.integer("pos_y").defaults("0");
				t.integer("pos_z").defaults("1");
				// Unix seconds, both.
				t.integer("obtained_when");
				t.integer("last_updated");
				t.integer("usage_count").defaults("0");
				// NULL = never initialised, which reads as full (the definition's max_durability). Was -1
				// standing in for that.
				t.integer("current_durability").null();
				t.references_composite({"character_id", "account_id"}, "characters", {"id", "account_id"},
				                       schemata::ReferentialAction::cascade);
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references_in("item_id", "world", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_player_items_character", {"character_id"});
				t.index("idx_player_items_account_id", {"account_id"});
				t.index("idx_player_items_item_id", {"item_id"});
				model.add_table(t.take());
			}

			model.add_table(schema_migrations_table());
			model.add_table(database_environment_table());

			return model;
		}

	} // namespace

	const schemata::Model& player_model()
	{
		static const schemata::Model model = build();
		return model;
	}

} // namespace hb::shared::schema::models
