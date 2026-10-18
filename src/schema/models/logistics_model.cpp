#include "schema/models/models.h"

// logistics - the servers' own records, apart from the game's state: today the chat log (HB-0562). Schema only, no seed,
// and nothing here is precious: rows are history that the world server prunes, so the schema may be dropped and rebuilt.
// Points at no other schema - a line outlives the character and account it names. Ensured by the world server after
// gamedata.

namespace hb::shared::schema::models
{

	// Each model file has its own build(); the anonymous namespace keeps them apart.
	namespace
	{

		schemata::Model build()
		{
			schemata::Model model;
			declare_collations(model);

			{
				// Every DELIVERED chat line, tagged with its channel. Refused lines are not logged. Retention is 7 days: the
				// world server deletes older rows at boot and hourly, in batches, so sent_at is indexed for that sweep.
				table_builder t("chat_messages");
				// Identity.
				t.integer("id").key().rowid();
				// When: Unix seconds.
				t.integer("sent_at");
				// Who spoke: names, not ids, so the line reads on its own after the character is gone.
				t.text("from_account").nocase().max_length(account_name_max_length);
				t.text("from_character").nocase().max_length(character_name_max_length);
				// To whom: set for a whisper (channel 2) only, NULL otherwise.
				t.text("to_account").nocase().null().max_length(account_name_max_length);
				t.text("to_character").nocase().null().max_length(character_name_max_length);
				// Where it went: 0 say, 1 faction, 2 whisper (hb::shared::net::chat_channel).
				t.integer("channel").check("channel IN (0, 1, 2)");
				// What was said: the chat wire cap, in bytes.
				t.text("message").max_length(chat_message_max_length);
				t.table_check("ck_chat_messages_recipient_pair", "(to_account IS NULL) = (to_character IS NULL)");
				t.table_check("ck_chat_messages_recipient_is_whisper", "(channel = 2) = (to_character IS NOT NULL)");
				t.index("idx_chat_messages_sent_at", {"sent_at"});
				t.index("idx_chat_messages_from_character_sent_at", {"from_character", "sent_at"});
				model.add_table(t.take());
			}

			model.retire_table(retired_history_table);
			model.add_table(database_environment_table());

			return model;
		}
	} // namespace

	const schemata::Model& logistics_model()
	{
		static const schemata::Model model = build();
		return model;
	}

} // namespace hb::shared::schema::models
