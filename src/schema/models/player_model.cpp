#include "schema/models/models.h"
#include "shared/game/gameobject.h"
#include "shared/game/profession.h"

#include <cstdint>
#include <format>
#include <limits>
#include <string>

// player - accounts, characters and their belongings: schema only, no seed, rebuilt by dropping it in development. Points
// into world (ensured after it); gamedata points in here (.claude/design/plans/completed/mysql_transition.md sect. 2.6).

namespace hb::shared::schema::models
{

	// Each model file has its own build(); the anonymous namespace keeps the three apart.
	namespace
	{

		schemata::Model build()
		{
			namespace game = hb::shared::game;
			schemata::Model model;
			declare_collations(model);

			{
				table_builder t("accounts");
				t.integer("id").key().rowid();
				t.text("name").nocase().unique().max_length(account_name_max_length);
				// Required, and with no default: an account is created with the address it registered with,
				// and '' is not an address. Bounded by its wire field (C2a).
				t.text("email").max_length(account_email_max_length);
				t.text("password_hash");
				t.text("password_salt");
				// Standing: HB-0478. 1 = the account is eligible to act as a GM, so its character role applies; 0 = always treated
				// as a player. Set in the database, not chosen by the player.
				t.integer("is_gm_available").defaults("0").flag();
				// Unix seconds.
				t.integer("created_at");
				// Unix seconds, or NULL for an account that has never logged in.
				t.integer("last_login_at").null();
				model.add_table(t.take());
			}

			{
				// HB-0478: a character's chat-command role level, granted only by editing this table in the database (never by
				// a command). No row = level 0. The value is checked against world roles when the world loads it.
				table_builder t("character_roles");
				t.integer("character_id").key();
				t.integer("role_level").defaults("0").check("role_level >= 0");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// HB-0478: the audit trail of every chat command run at role level above 0, success or failure.
				table_builder t("chat_command_log");
				// Identity. Server-assigned (minted like an item guid, no AUTO_INCREMENT) so the row and its items go in one unit; also the replay key.
				t.integer("id").key();
				// Unix seconds; the insert may leave it out (the default is the server clock, an expression default).
				t.integer("logged_at").defaults("(UNIX_TIMESTAMP())");
				// Who. The character row may go; the entry stays, with a NULL character.
				t.integer("account_id");
				t.integer("character_id").null();
				// The character the command was aimed at, or NULL when it had none (or the character is gone).
				t.integer("target_character_id").null();
				t.integer("role_level").check("role_level >= 0");
				// What. command_id is world chat_commands.id with no key: the entry outlives a retired command.
				t.integer("command_id").check("command_id > 0");
				t.text("arguments").max_length(chat_command_log_arguments_max_length);
				t.integer("result_code").check("result_code >= 0");
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references("character_id", "characters", "id", schemata::ReferentialAction::set_null);
				t.references("target_character_id", "characters", "id", schemata::ReferentialAction::set_null);
				t.index("idx_chat_command_log_account_logged_at", {"account_id", "logged_at"});
				t.index("idx_chat_command_log_character_id", {"character_id"});
				t.index("idx_chat_command_log_target_character_id", {"target_character_id"});
				model.add_table(t.take());
			}

			{
				// HB-0478: what a logged command created, one row per item stack.
				table_builder t("chat_command_log_items");
				// Identity.
				t.integer("id").key().rowid();
				t.integer("log_id");
				// The created instance (player_items.guid), with no key: the entry outlives the item.
				t.integer("player_item_id").null();
				// What. item_id is the world items.id definition, with no key: the entry outlives a retired item.
				// direction: 0 created, 1 removed (HB-0593).
				t.integer("direction").defaults("0").flag();
				t.integer("item_id");
				t.integer("quantity").check("quantity > 0");
				t.integer("color_id").defaults("0").check("color_id >= 0");
				// HB-0840: the created copy's affix; NULL = none. World affixes.id with no key: the entry outlives the affix.
				t.integer("affix_id").null().check("affix_id >= 1");
				t.references("log_id", "chat_command_log", "id", schemata::ReferentialAction::cascade);
				t.index("idx_chat_command_log_items_log_id", {"log_id"});
				model.add_table(t.take());
			}

			{
				// HB-0563: the characters a character lists as friends. One-sided: the other character is never asked or
				// told. The 50-row cap and the same-faction rule are the server's.
				table_builder t("character_friends");
				// Who lists whom; integer ids, never names. Either character's deletion takes the row with it.
				t.integer("character_id").key();
				t.integer("other_character_id").key();
				// Unix seconds.
				t.integer("added_at");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references("other_character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.table_check("ck_character_friends_not_self", "character_id <> other_character_id");
				// "Who lists me": presence pushes. other_character_id is second in the key, so it needs its own index.
				t.index("idx_character_friends_other_character_id", {"other_character_id"});
				model.add_table(t.take());
			}

			{
				// HB-0563: the characters a character ignores; their chat never reaches it and they see it offline. The
				// 50-row cap is the server's.
				table_builder t("character_ignores");
				// Who ignores whom; integer ids, never names. Either character's deletion takes the row with it.
				t.integer("character_id").key();
				t.integer("other_character_id").key();
				// Unix seconds.
				t.integer("added_at");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references("other_character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.table_check("ck_character_ignores_not_self", "character_id <> other_character_id");
				// "Who ignores me": chat filtering and presence. other_character_id is second in the key.
				t.index("idx_character_ignores_other_character_id", {"other_character_id"});
				model.add_table(t.take());
			}

			{
				// HB-0489: a character's mastery in each art, 0..100. No row = 0; the server writes a row per mastery whose
				// world start_mastery is above 0 when it creates the character.
				table_builder t("character_masteries");
				t.integer("character_id").key();
				// world masteries(id). CASCADE: a mastery removed from the world leaves every character. Never -1, the
				// world's not_applicable row (HB-0490).
				t.integer("mastery_id").key().check("mastery_id >= 0");
				t.integer("mastery").defaults("0").check("mastery BETWEEN 0 AND 100");
				// Hidden counter toward the next point.
				t.integer("progress").defaults("0").check("progress >= 0");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references_in("mastery_id", "world", "masteries", "id", schemata::ReferentialAction::cascade);
				// mastery_id is second in the primary key, so its foreign key needs an index of its own.
				t.index("idx_character_masteries_mastery_id", {"mastery_id"});
				model.add_table(t.take());
			}

			{
				// HB-0645: the professions a character has learned. Deleting the row is unlearning it, skill and all.
				table_builder t("character_professions");
				// Identity.
				t.integer("character_id").key();
				// world professions(id). CASCADE: a profession removed from the world leaves every character.
				t.integer("profession_id").key();
				// Standing. progress counts hundredths of a unit toward the next point (profession_progress_scale) and
				// travels as a u32 (profession_skills).
				t.integer("skill")
					.defaults(std::to_string(game::profession_skill_start))
					.check(std::format("skill BETWEEN {} AND {}", game::profession_skill_start, game::profession_skill_max));
				t.integer("progress")
					.defaults("0")
					.check(std::format("progress BETWEEN 0 AND {}", std::numeric_limits<std::uint32_t>::max()));
				// Bookkeeping: Unix seconds.
				t.integer("learned_at");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references_in("profession_id", "world", "professions", "id", schemata::ReferentialAction::cascade);
				// profession_id is second in the primary key, so its foreign key needs an index of its own.
				t.index("idx_character_professions_profession_id", {"profession_id"});
				model.add_table(t.take());
			}

			{
				// HB-0834: the private alchemy recipes a character knows (recipes with learn_mode 2, 3 or 4). Unlearning the
				// profession KEEPS the rows, so nothing here cascades from character_professions.
				table_builder t("character_recipes");
				// Identity and keys.
				t.integer("character_id").key();
				// world recipes(id). CASCADE: a recipe removed from the world leaves every character.
				t.integer("recipe_id").key();
				// Bookkeeping: Unix seconds.
				t.integer("learned_at");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references_in("recipe_id", "world", "recipes", "id", schemata::ReferentialAction::cascade);
				// recipe_id is second in the primary key, so its foreign key needs an index of its own.
				t.index("idx_character_recipes_recipe_id", {"recipe_id"});
				model.add_table(t.take());
			}

			{
				// HB-0660: a game object a character placed (a campfire from a cooking kit). One per owner per source
				// item: placing again replaces the row. Boot reloads the rows and drops the expired.
				table_builder t("placed_gameobjects");
				// Identity and keys.
				t.integer("id").key().rowid();
				t.integer("owner_character_id");
				// world gameobjects(id), maps(id), items(id): the type, where it stands, and the item that placed it
				// (X18, X19, X20). The object and the map take the row with them; the item cannot be deleted from under it.
				t.integer("gameobject_id");
				t.integer("map_id");
				t.integer("x_pos").check(std::format("x_pos BETWEEN 0 AND {}", gameobject_tile_max));
				t.integer("y_pos").check(std::format("y_pos BETWEEN 0 AND {}", gameobject_tile_max));
				t.integer("source_item_id");
				// Bookkeeping: Unix seconds.
				t.integer("expires_at").check("expires_at > 0");
				t.references("owner_character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references_in("gameobject_id", "world", "gameobjects", "id", schemata::ReferentialAction::cascade);
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				t.references_in("source_item_id", "world", "items", "id", schemata::ReferentialAction::no_action);
				t.unique_index("UX_placed_gameobjects_owner_character_id_source_item_id",
				               {"owner_character_id", "source_item_id"});
				t.index("idx_placed_gameobjects_map_id", {"map_id"});
				t.index("idx_placed_gameobjects_gameobject_id", {"gameobject_id"});
				t.index("idx_placed_gameobjects_source_item_id", {"source_item_id"});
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
				// HB-0767: one row per jailed character, absent when free. The lock counts down only while the character is
				// online (1999 m_iLockedMapTime), so logging out does not serve the sentence.
				table_builder t("character_jail");
				t.integer("character_id").key();
				// world maps(id): the jail map. NO ACTION, as character_position: a jail map in use cannot be deleted.
				t.integer("map_id");
				// A duration in seconds; the unit is in the name.
				t.integer("remaining_seconds").check("remaining_seconds >= 0");
				t.references("character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::no_action);
				t.index("idx_character_jail_map_id", {"map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("character_spells");
				t.integer("id").key().rowid();
				t.integer("account_id");
				t.integer("character_id");
				// world spells(id). CASCADE: a spell removed from the world leaves every spell book (X3).
				t.integer("spell_id");
				// account_id is a redundant copy of the character's account: the composite key refuses a row whose
				// account is not its character's and cascades on delete.
				t.references_composite({"character_id", "account_id"}, "characters", {"id", "account_id"},
				                       schemata::ReferentialAction::cascade);
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references_in("spell_id", "world", "spells", "id", schemata::ReferentialAction::cascade);
				// A character's identity in its spell book; account_id is never part of it.
				t.unique_index("UX_character_spells_character_id_spell_id", {"character_id", "spell_id"});
				// Both columns, in order: what the composite key above stands on (InnoDB makes its own otherwise).
				t.index("idx_character_spells_character", {"character_id", "account_id"});
				t.index("idx_character_spells_account_id", {"account_id"});
				// The unique key has spell_id second, so it does not lead an index there without this one.
				t.index("idx_character_spells_spell_id", {"spell_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("characters");
				t.integer("id").key().rowid();
				t.integer("account_id");
				t.text("name").nocase().unique().max_length(character_name_max_length);
				t.integer("sex");
				// HB-0629: 1 once the world has granted the creation items (only the world mints player_items guids).
				t.integer("starter_items_granted").defaults("0").flag();
				// appearance_colors ids, from 1 (HB-0442); 0 is never a colour here.
				t.integer("skin").check("skin > 0");
				t.integer("hair_style");
				t.integer("hair_color").check("hair_color > 0");
				t.integer("underwear_color").check("underwear_color > 0");
				t.integer("strength");
				t.integer("vitality");
				t.integer("dexterity");
				t.integer("intelligence");
				t.integer("magic");
				t.integer("charisma");
				t.integer("spirit").defaults("10");
				t.integer("agility").defaults("10");
				t.integer("unspent_stat_points").defaults("0");
				t.integer("level").defaults("1");
				t.integer("experience").defaults("0");
				// The current pools; NULL means "not stored yet" (a character never saved enters at full, derived from
				// its stats), never a -1.
				t.integer("cur_hp").null();
				t.integer("cur_mp").null();
				t.integer("cur_sp").null();
				t.integer("hunger").defaults("100");
				// HB-0424: critical strikes banked; a count, so never negative.
				t.integer("critical_strikes").defaults("0").check("critical_strikes >= 0");
				t.integer("faction").defaults("0");
				// HB-0629: the path chosen at the path NPC (hb_world archetypes); NULL = not chosen yet.
				t.integer("archetype_id").null();
				// The PvP opt-in, hb::shared::game::engagement: 0 civilian, 1 combatant - an on/off flag, and
				// .claude/design/combat_design.md documents no third value.
				t.integer("engagement").defaults("0").flag();
				// Unix seconds of the last switch at the city hall (HB-0519); NULL = never switched.
				t.integer("engagement_changed_at").null();
				// HB-0563: who sees each social field of this character, one column per field, kept together: 0 nobody, 1
				// characters on its own friends list, 2 anyone who lists it. Online state and name always show.
				t.integer("level_visibility").defaults("1").check("level_visibility BETWEEN 0 AND 2");
				t.integer("map_visibility").defaults("1").check("map_visibility BETWEEN 0 AND 2");
				// How many times the character has been branded criminal. Replaces the old is_criminal, which
				// was a count in all but name - a flag cannot say "twice".
				t.integer("criminal_count").defaults("0").check("criminal_count >= 0");
				// Unix seconds.
				t.integer("created_at");
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::no_action);
				t.index("idx_characters_account", {"account_id"});
				t.references_in("archetype_id", "world", "archetypes", "id", schemata::ReferentialAction::no_action);
				t.index("idx_characters_archetype_id", {"archetype_id"});
				// The parent key of every (character_id, account_id) reference below. A composite foreign key
				// needs a unique key over exactly its parent columns.
				t.unique_index("UX_characters_id_account_id", {"id", "account_id"});
				model.add_table(t.take());
			}

			{
				// HB-0605: a letter in a character's mailbox. Its attachments are player_items rows at location 3 (mail),
				// pointing here by mail_letter_id; the 30-letter, 5-attachment and 7-day rules are the server's.
				table_builder t("mail_letters");
				// Identity. Server-minted (no AUTO_INCREMENT), like chat_command_log, so the letter and its items go in one unit.
				t.integer("id").key();
				// Who holds it: the recipient, or the sender once returned. Their deletion takes the letter (and, by
				// player_items' own key, its attachments).
				t.integer("recipient_character_id");
				// Who sent it: sender_kind 0 player, 1 gm, 2 system. The sender's row may go; the letter stays with a NULL
				// sender_character_id (always NULL for system mail). sender_name is the name as sent ('' for system).
				t.integer("sender_kind").check("sender_kind BETWEEN 0 AND 2");
				t.integer("sender_character_id").null();
				t.text("sender_name").max_length(character_name_max_length);
				// What it says, rich_text source within the wire byte caps.
				t.text("subject").max_length(mail_subject_max_length);
				t.text("body").max_length(mail_body_max_length);
				t.integer("gold").defaults("0").check("gold >= 0");
				// Unix seconds. expires_at NULL = never (system, GM and returned mail).
				t.integer("sent_at");
				t.integer("expires_at").null();
				// Standing.
				t.integer("is_read").defaults("0").flag();
				t.integer("is_returned").defaults("0").flag();
				t.references("recipient_character_id", "characters", "id", schemata::ReferentialAction::cascade);
				t.references("sender_character_id", "characters", "id", schemata::ReferentialAction::set_null);
				// The inbox read, oldest first; it also backs the recipient key.
				t.index("idx_mail_letters_recipient_sent_at", {"recipient_character_id", "sent_at"});
				t.index("idx_mail_letters_sender_character_id", {"sender_character_id"});
				// The expiry sweep's range read (expires_at < now).
				t.index("idx_mail_letters_expires_at", {"expires_at"});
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
				// appearance_colors id for the item's usage; 0 = default art, no tint (HB-0442).
				t.integer("color_id").defaults("0").check("color_id >= 0");
				// HB-0840: the copy's affix id (models.h).
				affix_copy_columns(t, "player_items");
				t.integer("quantity").defaults("1");
				t.integer("usage_count").defaults("0");
				// NULL = never initialised, which reads as full (the definition's max_durability). Was -1
				// standing in for that.
				t.integer("current_durability").null();
				// 1 once a soulbound_on_equip item is first worn: bound to its character from then on (HB-0502).
				t.integer("is_soulbound").defaults("0").flag();
				// hb::shared::game::item_location: 0 inventory, 1 equipped, 2 storage, 3 mail (HB-0605).
				t.integer("location").defaults("0").check("location BETWEEN 0 AND 3");
				// The equip_position a worn piece occupies; 0 = not worn (HB-0466).
				t.integer("worn_slot").defaults("0").check("worn_slot BETWEEN 0 AND 15");
				// The letter carrying it, set exactly when location is 3, mail (HB-0605). Meanwhile character_id and
				// account_id are the letter's holder. The letter's deletion takes it.
				t.integer("mail_letter_id").null();
				t.integer("pos_x").defaults("0");
				t.integer("pos_y").defaults("0");
				t.integer("pos_z").defaults("1");
				// Unix seconds, both.
				t.integer("obtained_when");
				t.integer("last_updated");
				t.references_composite({"character_id", "account_id"}, "characters", {"id", "account_id"},
				                       schemata::ReferentialAction::cascade);
				t.references("account_id", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references_in("item_id", "world", "items", "id", schemata::ReferentialAction::no_action);
				t.references("mail_letter_id", "mail_letters", "id", schemata::ReferentialAction::cascade);
				t.table_check("ck_player_items_mail_letter_on_mail", "(location = 3) = (mail_letter_id IS NOT NULL)");
				// Both columns, in order: it backs the composite key above, and serves every read by character_id.
				t.index("idx_player_items_character", {"character_id", "account_id"});
				t.index("idx_player_items_account_id", {"account_id"});
				t.index("idx_player_items_item_id", {"item_id"});
				// A letter's attachments, and its key.
				t.index("idx_player_items_mail_letter_id", {"mail_letter_id"});
				model.add_table(t.take());
			}

			model.retire_table(retired_history_table);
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
