#include "persistence_mail.h"

#include "item_affix.h"
#include "persistence_player.h"
#include "persistence_provenance.h"
#include "persistence_social.h"

#include "shared/game/item.h"
#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <map>
#include <string>
#include <utility>

namespace hb::server
{

	// The readers behind load_stored_mail and load_expired_mail: free functions, so there is no class to hold them.
	namespace
	{
		using hb::shared::db::row_set;
		using hb::shared::db::schema_kind;

		[[nodiscard]] mail_letter_record parse_letter(const strict_row& stored)
		{
			mail_letter_record letter;
			letter.id = stored.integer("id");
			letter.holder_character_id = stored.integer("recipient_character_id");
			letter.sender_kind = static_cast<hb::shared::net::mail_sender_kind>(
				std::clamp<std::int64_t>(stored.integer("sender_kind"), 0,
			                             static_cast<std::int64_t>(hb::shared::net::mail_sender_kind::system)));
			letter.sender_character_id = stored.nullable_integer("sender_character_id");
			letter.sender_name = stored.text("sender_name");
			letter.subject = stored.text("subject");
			letter.body = stored.text("body");
			letter.gold = std::max<std::int64_t>(0, stored.integer("gold"));
			letter.sent_at = stored.integer("sent_at");
			letter.expires_at = stored.nullable_integer("expires_at");
			letter.is_read = stored.integer("is_read") != 0;
			letter.is_returned = stored.integer("is_returned") != 0;
			return letter;
		}

		[[nodiscard]] stored_mail_attachment parse_attachment(const strict_row& stored)
		{
			stored_mail_attachment parsed;
			parsed.letter_id = stored.integer(mail_letter_id_column);
			parsed.item.row_id = stored.integer(player_items_key);
			parsed.item.uiid = uiid_of_link(stored.nullable_integer(item_provenance_link)); // HB-0898
			parsed.item.item_id = stored.integer("item_id");
			parsed.item.quantity = stored.integer("quantity");
			parsed.item.location = stored.integer("location");
			parsed.item.current_durability = stored.nullable_integer("current_durability");
			parsed.item.usage_count = stored.integer("usage_count");
			parsed.item.is_soulbound = stored.integer("is_soulbound") != 0;
			parsed.item.color_id = stored.integer("color_id");
			parsed.item.affix =
				read_affix_columns([&stored](std::string_view column) { return stored.nullable_integer(column); });
			return parsed;
		}

		// Each player sender's account, one keyed read per distinct sender; a sender with no row is left unknown.
		[[nodiscard]] bool read_sender_accounts(row_source& source, std::vector<mail_letter_record>& letters)
		{
			std::map<std::int64_t, std::optional<std::int64_t>> accounts;
			for (mail_letter_record& letter : letters)
			{
				if (!letter.sender_character_id.has_value())
				{
					continue;
				}
				const std::int64_t sender = *letter.sender_character_id;
				auto known = accounts.find(sender);
				if (known == accounts.end())
				{
					const auto row = source.select(schema_kind::player, std::string(characters_table), {"account_id"},
					                               {{"id", sender}});
					if (!row.has_value())
					{
						return false;
					}
					std::optional<std::int64_t> account;
					if (!row->empty())
					{
						account = strict_row(*row, (*row)[0]).integer("account_id");
					}
					known = accounts.emplace(sender, account).first;
				}
				letter.sender_account_id = known->second;
				if (!known->second.has_value())
				{
					letter.sender_character_id.reset(); // deleted since: the letter's key goes NULL with it
				}
			}
			return true;
		}

		void sort_oldest_first(std::vector<mail_letter_record>& letters)
		{
			std::ranges::sort(letters, [](const mail_letter_record& left, const mail_letter_record& right)
			                  { return left.sent_at != right.sent_at ? left.sent_at < right.sent_at : left.id < right.id; });
		}

		void read_letters_into(const row_set& rows, std::vector<mail_letter_record>& letters)
		{
			letters.reserve(rows.size());
			for (const row_set::row_view stored : rows)
			{
				letters.push_back(parse_letter(strict_row(rows, stored)));
			}
		}
	} // namespace

	write_op mail_letter_insert(const mail_letter_record& letter)
	{
		const hb::shared::db::value sender =
			letter.sender_character_id.has_value() ? hb::shared::db::value{*letter.sender_character_id}
			                                       : hb::shared::db::value{nullptr};
		const hb::shared::db::value expires = letter.expires_at.has_value() ? hb::shared::db::value{*letter.expires_at}
		                                                                    : hb::shared::db::value{nullptr};
		return write_op{write_kind::insert,
		                hb::shared::db::schema_kind::player,
		                std::string(mail_letters_table),
		                {{std::string(mail_letters_key), letter.id},
		                 {"recipient_character_id", letter.holder_character_id},
		                 {"sender_kind", static_cast<std::int64_t>(letter.sender_kind)},
		                 {"sender_character_id", sender},
		                 {"sender_name", letter.sender_name},
		                 {"subject", letter.subject},
		                 {"body", letter.body},
		                 {"gold", letter.gold},
		                 {"sent_at", letter.sent_at},
		                 {"expires_at", expires},
		                 {"is_read", std::int64_t{letter.is_read ? 1 : 0}},
		                 {"is_returned", std::int64_t{letter.is_returned ? 1 : 0}}},
		                {{std::string(mail_letters_key), letter.id}}};
	}

	write_op mail_letter_update(std::int64_t letter_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(mail_letters_table),
		                std::move(values), {{std::string(mail_letters_key), letter_id}}};
	}

	write_op mail_letter_remove(std::int64_t letter_id)
	{
		return write_op{write_kind::remove, hb::shared::db::schema_kind::player, std::string(mail_letters_table), {},
		                {{std::string(mail_letters_key), letter_id}}};
	}

	write_op mail_attachments_update(std::int64_t letter_id, hb::shared::db::fields values)
	{
		return write_op{write_kind::update, hb::shared::db::schema_kind::player, std::string(player_items_table),
		                std::move(values), {{std::string(mail_letter_id_column), letter_id}}};
	}

	namespace
	{
		[[nodiscard]] hb::shared::db::where in_letter(std::uint64_t row_id, std::int64_t letter_id)
		{
			return {{std::string(player_items_key), static_cast<std::int64_t>(row_id)},
			        {std::string(mail_letter_id_column), letter_id},
			        {"location", static_cast<std::int64_t>(hb::shared::game::item_location::mail)}};
		}
	} // namespace

	write_op mail_item_row_update(std::uint64_t row_id, std::int64_t letter_id, hb::shared::db::fields values)
	{
		write_op op{write_kind::update, hb::shared::db::schema_kind::player, std::string(player_items_table),
		            std::move(values), in_letter(row_id, letter_id)};
		op.must_match = true;
		return op;
	}

	write_op mail_item_row_remove(std::uint64_t row_id, std::int64_t letter_id)
	{
		write_op op{write_kind::remove, hb::shared::db::schema_kind::player, std::string(player_items_table), {},
		            in_letter(row_id, letter_id)};
		op.must_match = true;
		return op;
	}

	const std::vector<std::string>& mail_letter_columns()
	{
		static const std::vector<std::string> columns{
			"id",      "recipient_character_id", "sender_kind", "sender_character_id", "sender_name", "subject",
			"body",    "gold",                   "sent_at",     "expires_at",          "is_read",     "is_returned"};
		return columns;
	}

	const std::vector<std::string>& mail_attachment_columns()
	{
		static const std::vector<std::string> columns = with_affix_columns(
			{std::string(player_items_key), std::string(item_provenance_link), "item_id", "quantity", "location",
			 "current_durability", "usage_count", "is_soulbound", "color_id", std::string(mail_letter_id_column)});
		return columns;
	}

	stored_mail_inbox load_stored_mail(row_source& source, std::int64_t holder_character_id)
	{
		stored_mail_inbox loaded;
		try
		{
			const auto letters = source.select(schema_kind::player, std::string(mail_letters_table), mail_letter_columns(),
			                                   {{"recipient_character_id", holder_character_id}});
			const auto items = source.select(
				schema_kind::player, std::string(player_items_table), mail_attachment_columns(),
				{{"character_id", holder_character_id},
				 {"location", static_cast<std::int64_t>(hb::shared::game::item_location::mail)}});
			if (!letters.has_value() || !items.has_value())
			{
				loaded.read_failed = true;
				return loaded;
			}
			read_letters_into(*letters, loaded.letters);
			for (const row_set::row_view stored : *items)
			{
				loaded.attachments.push_back(parse_attachment(strict_row(*items, stored)));
			}
			if (!read_sender_accounts(source, loaded.letters))
			{
				loaded = stored_mail_inbox{};
				loaded.read_failed = true;
				return loaded;
			}
			sort_oldest_first(loaded.letters);
		}
		catch (const std::exception& failure)
		{
			log::error("mail: reading the inbox of character {} failed: {}", holder_character_id, failure.what());
			loaded = stored_mail_inbox{};
			loaded.read_failed = true;
		}
		return loaded;
	}

	stored_mail_expiry load_expired_mail(hb::shared::db::connection& connection, std::int64_t now, int limit)
	{
		stored_mail_expiry found;
		try
		{
			// The range read Schemata filters (expires_at < now, NULL never matching), served by its index (HB-0605).
			const row_set rows = connection.view(schema_kind::player)
			                         .select_rows(std::string(mail_letters_table), mail_letter_columns(), {},
			                                      hb::shared::db::less_than{"expires_at", now}, limit);
			if (connection.last_failure().kind != hb::shared::db::failure_kind::none)
			{
				found.read_failed = true;
				return found;
			}
			read_letters_into(rows, found.letters);
			connection_row_source source(connection);
			for (const mail_letter_record& letter : found.letters)
			{
				const auto items = source.select(schema_kind::player, std::string(player_items_table),
				                                 mail_attachment_columns(), {{std::string(mail_letter_id_column), letter.id}});
				if (!items.has_value())
				{
					found = stored_mail_expiry{};
					found.read_failed = true;
					return found;
				}
				for (const row_set::row_view stored : *items)
				{
					found.attachments.push_back(parse_attachment(strict_row(*items, stored)));
				}
			}
			if (!read_sender_accounts(source, found.letters))
			{
				found = stored_mail_expiry{};
				found.read_failed = true;
			}
		}
		catch (const std::exception& failure)
		{
			log::error("mail: reading the expired letters failed: {}", failure.what());
			found = stored_mail_expiry{};
			found.read_failed = true;
		}
		return found;
	}

	mail_lookup_result lookup_mail_recipient(row_source& source, const std::string& name,
	                                         std::int64_t sender_character_id)
	{
		mail_lookup_result found;
		try
		{
			const auto rows = source.select(schema_kind::player, std::string(characters_table),
			                                {"id", "account_id", "name", "faction"}, {{"name", name}});
			if (!rows.has_value())
			{
				found.read_failed = true;
				return found;
			}
			if (rows->empty())
			{
				return found;
			}
			const strict_row row(*rows, (*rows)[0]);
			const std::int64_t target = row.integer("id");
			const auto ignored = source.select(schema_kind::player, std::string(character_ignores_table),
			                                   {"other_character_id"},
			                                   {{"character_id", target}, {"other_character_id", sender_character_id}});
			// Only the counted letters: player mail not returned (sender_kind 0, is_returned 0).
			const auto letters = source.select(
				schema_kind::player, std::string(mail_letters_table), {std::string(mail_letters_key)},
				{{"recipient_character_id", target},
				 {"sender_kind", static_cast<std::int64_t>(hb::shared::net::mail_sender_kind::player)},
				 {"is_returned", std::int64_t{0}}});
			if (!ignored.has_value() || !letters.has_value())
			{
				found.read_failed = true;
				return found;
			}
			found.target_id = target;
			found.target_account_id = row.integer("account_id");
			found.target_name = row.text("name");
			found.target_side = static_cast<std::uint8_t>(row.integer("faction"));
			found.ignores_sender = !ignored->empty();
			found.player_letters = letters->size();
		}
		catch (const std::exception& failure)
		{
			log::error("mail: looking up recipient '{}' failed: {}", name, failure.what());
			found = mail_lookup_result{};
			found.read_failed = true;
		}
		return found;
	}

	std::optional<std::int64_t> lookup_character_account(row_source& source, std::int64_t character_id,
	                                                     bool& read_failed)
	{
		read_failed = false;
		try
		{
			const auto rows = source.select(schema_kind::player, std::string(characters_table), {"account_id"},
			                                {{"id", character_id}});
			if (!rows.has_value())
			{
				read_failed = true;
				return std::nullopt;
			}
			if (rows->empty())
			{
				return std::nullopt;
			}
			return strict_row(*rows, (*rows)[0]).integer("account_id");
		}
		catch (const std::exception& failure)
		{
			log::error("mail: reading the account of character {} failed: {}", character_id, failure.what());
			read_failed = true;
			return std::nullopt;
		}
	}

} // namespace hb::server
