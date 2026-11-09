#pragma once

#include "persistence_character.h"
#include "persistence_unit.h"

#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/game/affix.h"
#include "shared/net/protocol.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// HB-0605: hb_player.mail_letters, one row per letter, its attachments the player_items rows at location 3 (mail)
	// that name it by mail_letter_id. Every type here is a plain value, read on the writer and applied on the tick.
	inline constexpr std::string_view mail_letters_table = "mail_letters";
	inline constexpr std::string_view mail_letters_key = "id"; // server-assigned, MAX + 1 at boot
	inline constexpr std::string_view mail_letter_id_column = "mail_letter_id";

	// One attachment: the item row in wire shape (location mail, no bag position) and its stored use count.
	struct mail_attachment
	{
		hb::shared::net::inventory_item item;
		int usage_count = 0;
		std::optional<hb::shared::game::item_affix_roll> affix; // HB-0840: the row's affix; item.affix is resolved from it
	};

	// One letter, as its holder's session keeps it and as a load or the expiry sweep reads it.
	struct mail_letter_record
	{
		std::int64_t id = 0;
		std::int64_t holder_character_id = 0; // recipient_character_id: the recipient, or the sender once returned
		hb::shared::net::mail_sender_kind sender_kind = hb::shared::net::mail_sender_kind::player;
		std::optional<std::int64_t> sender_character_id; // nullopt: system mail, or the sender's character deleted
		std::optional<std::int64_t> sender_account_id;   // the sender's account (a return needs it); nullopt = unknown
		std::string sender_name;
		std::string subject;
		std::string body;
		std::int64_t gold = 0;
		std::int64_t sent_at = 0;
		std::optional<std::int64_t> expires_at; // nullopt = never
		bool is_read = false;
		bool is_returned = false;
		std::vector<mail_attachment> attachments;
		// --- session-only state, never stored ---
		// Its unit is queued and not yet settled: no take, delete or return until it has landed (or been refused).
		bool pending = false;
		// The database refused returning it once: kept, and never offered as returnable again this session.
		bool return_refused = false;
	};

	// What a letter row needs to land: the letter itself (attachments ride their own item rows).
	[[nodiscard]] write_op mail_letter_insert(const mail_letter_record& letter);
	// Absolute values on one letter by its key.
	[[nodiscard]] write_op mail_letter_update(std::int64_t letter_id, hb::shared::db::fields values);
	[[nodiscard]] write_op mail_letter_remove(std::int64_t letter_id);
	// Every attachment of a letter at once (player_items where mail_letter_id = letter_id), absolute values.
	[[nodiscard]] write_op mail_attachments_update(std::int64_t letter_id, hb::shared::db::fields values);
	// One attachment row, only while it is still in that letter (row id, mail_letter_id and location 3 all match): a
	// stale take matches no row, and must_match refuses its whole unit.
	[[nodiscard]] write_op mail_item_row_update(std::uint64_t row_id, std::int64_t letter_id, hb::shared::db::fields values);
	[[nodiscard]] write_op mail_item_row_remove(std::uint64_t row_id, std::int64_t letter_id);

	// The columns a letter is read with, and the item columns its attachments are read with.
	[[nodiscard]] const std::vector<std::string>& mail_letter_columns();
	[[nodiscard]] const std::vector<std::string>& mail_attachment_columns();

	// One stored attachment row, as read; the tick turns it into a mail_attachment against the item catalog.
	struct stored_mail_attachment
	{
		std::int64_t letter_id = 0;
		stored_item item;
	};

	// One holder's letters with their attachments and each player sender's account, as a load reads them.
	struct stored_mail_inbox
	{
		bool read_failed = false;
		std::vector<mail_letter_record> letters; // attachments unfilled
		std::vector<stored_mail_attachment> attachments;
	};

	// Every letter `holder_character_id` holds, oldest first (sent_at, then id), with its attachment rows and the
	// account of each sender still on record. Never throws: a failed read or a malformed cell is read_failed.
	[[nodiscard]] stored_mail_inbox load_stored_mail(row_source& source, std::int64_t holder_character_id);

	// The letters whose expires_at has passed, at most `limit`, each with its attachment rows and its sender's account.
	struct stored_mail_expiry
	{
		bool read_failed = false;
		std::vector<mail_letter_record> letters; // attachments unfilled
		std::vector<stored_mail_attachment> attachments;
	};
	[[nodiscard]] stored_mail_expiry load_expired_mail(hb::shared::db::connection& connection, std::int64_t now,
	                                                   int limit);

	// What a send's name lookup found, carried from the writer to the tick as values.
	struct mail_lookup_result
	{
		bool read_failed = false;
		std::optional<std::int64_t> target_id; // nullopt = no character has that name
		std::int64_t target_account_id = 0;
		std::string target_name; // the character's own spelling
		std::uint8_t target_side = 0; // game::faction value
		bool ignores_sender = false;
		std::size_t player_letters = 0; // player letters it holds that count against max_mail_player_letters
	};

	// The send lookup: the character by name (one indexed read), whether it ignores the sender, and its counted
	// player letters. Never throws.
	[[nodiscard]] mail_lookup_result lookup_mail_recipient(row_source& source, const std::string& name,
	                                                       std::int64_t sender_character_id);

	// The account of one character, for a system letter to an offline recipient; nullopt = no such character, and
	// read_failed set when the read itself failed.
	[[nodiscard]] std::optional<std::int64_t> lookup_character_account(row_source& source, std::int64_t character_id,
	                                                                   bool& read_failed);

} // namespace hb::server
