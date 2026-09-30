#include "accounts.h"

#include "shared/game/spawn.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <array>
#include <utility>
#include <variant>
#include <vector>

namespace hb::server::login
{
	using hb::shared::net::account_create_result;

	bool account_service::is_valid_name(const std::string& name)
	{
		if (name.size() < hb::shared::net::account_name_min_size ||
		    name.size() > hb::shared::net::account_name_size)
		{
			return false;
		}
		return std::all_of(name.begin(), name.end(), [](char character)
		                   { return (character >= 'a' && character <= 'z') ||
		                            (character >= 'A' && character <= 'Z') ||
		                            (character >= '0' && character <= '9'); });
	}

	bool account_service::is_valid_password(const std::string& password)
	{
		if (password.size() < hb::shared::net::account_password_min_size ||
		    password.size() > hb::shared::net::account_password_size)
		{
			return false;
		}
		// The printable ASCII window a password may be written in, byte for byte - the same reading (and
		// the same two bounds) the chat path states in world_runtime.cpp.
		constexpr char password_printable_min = 32;  // space
		constexpr char password_printable_max = 126; // '~'
		return std::all_of(password.begin(), password.end(),
		                   [](char character)
		                   { return character >= password_printable_min && character <= password_printable_max; });
	}

	bool account_service::is_valid_email(const std::string& email)
	{
		if (email.empty())
		{
			return true; // optional
		}
		if (email.size() > hb::shared::net::account_email_size)
		{
			return false;
		}
		return email.find('@') != std::string::npos && email.find('.') != std::string::npos;
	}

	std::int64_t account_service::now_seconds()
	{
		return hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
	}

	hb::shared::password::sha256_digest account_service::session_proof(const std::string& password,
	                                                                   const std::string& salt,
	                                                                   const std::string& pepper)
	{
		std::vector<std::uint8_t> bytes;
		bytes.reserve(password.size() + salt.size() + pepper.size());
		bytes.insert(bytes.end(), password.begin(), password.end());
		bytes.insert(bytes.end(), salt.begin(), salt.end());
		bytes.insert(bytes.end(), pepper.begin(), pepper.end());
		return hb::shared::password::sha256(bytes);
	}

	bool account_service::proofs_equal(const hb::shared::password::sha256_digest& first,
	                                   const hb::shared::password::sha256_digest& second)
	{
		std::uint8_t difference = 0;
		for (std::size_t i = 0; i < first.size(); ++i)
		{
			difference |= static_cast<std::uint8_t>(first[i] ^ second[i]);
		}
		return difference == 0;
	}

	account_service::account_service(hb::shared::db::database& player_db, hb::shared::db::database& world_db,
	                                 hb::shared::db::database& gamedata_db, std::string pepper)
		: m_player_db(player_db), m_world_db(world_db), m_gamedata_db(gamedata_db), m_pepper(std::move(pepper))
	{
	}

	account_create_result account_service::create(const hb::shared::net::account_create_request& request)
	{
		if (!is_valid_name(request.name) || !is_valid_password(request.password) ||
		    !is_valid_email(request.email))
		{
			log::info("account create rejected (invalid input) for '{}'", request.name);
			return account_create_result::invalid_input;
		}

		// the accounts.name column is COLLATE NOCASE, so this is a case-insensitive check
		if (m_player_db.count("accounts", {{"name", request.name}}) != 0)
		{
			log::info("account create rejected (name taken): '{}'", request.name);
			return account_create_result::name_taken;
		}

		const std::string salt = hb::shared::password::generate_salt_hex();
		const std::string hash = hb::shared::password::hash_password(request.password, salt, m_pepper);

		const std::int64_t row_id = m_player_db.insert("accounts", {{"name", request.name},
		                                                            {"password_hash", hash},
		                                                            {"password_salt", salt},
		                                                            {"email", request.email},
		                                                            {"created_at", now_seconds()}});
		if (row_id < 0)
		{
			// the UNIQUE constraint also backstops creation races
			if (m_player_db.count("accounts", {{"name", request.name}}) != 0)
			{
				return account_create_result::name_taken;
			}
			return account_create_result::server_error;
		}

		log::info("account created: '{}' (id {})", request.name, row_id);
		return account_create_result::ok;
	}

	std::int64_t account_service::verify_credentials(const std::string& name,
	                                                 const std::string& password)
	{
		const hb::shared::db::row_set rows =
			m_player_db.select_rows("accounts", {"id", "password_hash", "password_salt"}, {{"name", name}}, 1);
		if (rows.empty())
		{
			return -1;
		}
		const hb::shared::db::row_set::row_view row = rows[0];
		const std::string& hash = row.text(rows.column("password_hash"));
		const std::string& salt = row.text(rows.column("password_salt"));
		const std::int64_t account_id = row.int64(rows.column("id"));

		// fast path: this process already proved this exact password the slow way
		const auto proof = session_proof(password, salt, m_pepper);
		const auto cached = m_verified.find(account_id);
		if (cached != m_verified.end() && proofs_equal(cached->second, proof))
		{
			return account_id;
		}

		if (!hb::shared::password::verify_password(password, salt, m_pepper, hash))
		{
			return -1;
		}
		m_verified[account_id] = proof;
		return account_id;
	}

	std::vector<hb::shared::net::character_summary> account_service::characters_of(std::int64_t account_id)
	{
		// location=1 == item_location::equipped (src/shared/game/item.h); kept as a local constant so the
		// account layer needn't pull in the game enum.
		constexpr std::int64_t location_equipped = 1;
		std::vector<hb::shared::net::character_summary> characters;
		const hb::shared::db::row_set rows = m_player_db.select_rows(
			"characters", {"id", "name", "sex", "skin", "hair_style", "hair_color", "underwear_color", "level"},
			{{"account_id", account_id}}, static_cast<int>(hb::shared::net::character_slot_count));
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index name_at = rows.column("name");
		const hb::shared::db::column_index sex_at = rows.column("sex");
		const hb::shared::db::column_index skin_at = rows.column("skin");
		const hb::shared::db::column_index hair_style_at = rows.column("hair_style");
		const hb::shared::db::column_index hair_color_at = rows.column("hair_color");
		const hb::shared::db::column_index underwear_color_at = rows.column("underwear_color");
		const hb::shared::db::column_index level_at = rows.column("level");
		characters.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			hb::shared::net::character_summary entry;
			const std::int64_t char_id = row.int64(id_at);
			entry.name = row.text(name_at);
			entry.look.sex = static_cast<std::uint8_t>(row.int64(sex_at));
			entry.look.skin = static_cast<std::uint8_t>(row.int64(skin_at));
			entry.look.hair_style = static_cast<std::uint8_t>(row.int64(hair_style_at));
			entry.look.hair_color = static_cast<std::uint8_t>(row.int64(hair_color_at));
			entry.look.underwear_color = static_cast<std::uint8_t>(row.int64(underwear_color_at));
			entry.level = static_cast<std::uint16_t>(row.int64(level_at));

			// The character's current map as its raw internal name: player.db stores the id, world.db names it.
			// Without world.db the name travels empty, which the select screen already shows as no map line.
			if (m_world_db.is_open())
			{
				const hb::shared::db::row_set positions =
					m_player_db.select_rows("character_position", {"map_id"}, {{"character_id", char_id}}, 1);
				for (const hb::shared::db::row_set::row_view pos : positions)
				{
					const std::int64_t map_id = pos.int64(positions.column("map_id"));
					const hb::shared::db::row_set maps =
						m_world_db.select_rows("maps", {"internal_name"}, {{"id", map_id}}, 1);
					for (const hb::shared::db::row_set::row_view map : maps)
					{
						entry.map_name = map.text(maps.column("internal_name"));
					}
				}
			}

			// Dressed-doll gear: player_items (equipped) gives item ids, world.db items resolves each to a display_id.
			// Skipped when world.db is unavailable (dolls then carry no gear).
			if (m_world_db.is_open())
			{
				const hb::shared::db::row_set equipped = m_player_db.select_rows(
					"player_items", {"item_id"}, {{"character_id", char_id}, {"location", location_equipped}},
					static_cast<int>(hb::shared::net::max_worn_items));
				for (const hb::shared::db::row_set::row_view eq : equipped)
				{
					const std::int64_t item_id = eq.int64(equipped.column("item_id"));
					const hb::shared::db::row_set defs =
						m_world_db.select_rows("items", {"display_id", "equip_position"}, {{"id", item_id}}, 1);
					for (const hb::shared::db::row_set::row_view def : defs)
					{
						hb::shared::net::worn_item piece;
						piece.display_id = static_cast<std::uint16_t>(def.int64(defs.column("display_id")));
						piece.equip_position = static_cast<std::uint8_t>(def.int64(defs.column("equip_position")));
						entry.worn.push_back(piece);
					}
				}
			}

			characters.push_back(std::move(entry));
		}
		return characters;
	}

	hb::shared::net::login_response account_service::login(const hb::shared::net::login_request& request)
	{
		hb::shared::net::login_response response;
		const std::int64_t account_id = verify_credentials(request.name, request.password);
		if (account_id < 0)
		{
			log::info("login rejected (bad credentials) for '{}'", request.name);
			response.result = hb::shared::net::login_result::bad_credentials;
			return response;
		}
		// last_login_at is NULL until this first succeeds (a created-but-never-used account says so)
		static_cast<void>(m_player_db.update("accounts", {{"last_login_at", now_seconds()}},
		                                     {{"id", account_id}}));
		response.result = hb::shared::net::login_result::ok;
		response.characters = characters_of(account_id);
		log::info("login ok: '{}' ({} characters)", request.name, response.characters.size());
		return response;
	}

	hb::shared::net::character_create_response
	account_service::create_character(const hb::shared::net::character_create_request& request)
	{
		using result = hb::shared::net::character_create_result;
		hb::shared::net::character_create_response response;

		const std::int64_t account_id = verify_credentials(request.account, request.password);
		if (account_id < 0)
		{
			log::info("character create rejected (bad credentials) for account '{}'", request.account);
			response.result = result::bad_credentials;
			return response;
		}

		response.result = create_character_verdict(account_id, request);
		response.characters = characters_of(account_id);
		return response;
	}

	hb::shared::net::character_create_result
	account_service::create_character_verdict(std::int64_t account_id,
	                                          const hb::shared::net::character_create_request& request)
	{
		using result = hb::shared::net::character_create_result;

		// Re-validated here against the creation rule (each stat in [base, base+creation_points], summing to
		// base*count+creation_points), never against an archetype preset - a preset is only a client-side starting fill.
		int stat_sum = 0;
		bool stats_in_range = true;
		for (const std::uint8_t stat : request.stats)
		{
			stat_sum += stat;
			stats_in_range = stats_in_range &&
			                 stat >= hb::shared::net::character_stat_base &&
			                 stat <= hb::shared::net::character_stat_base + hb::shared::net::character_creation_points;
		}
		if (!is_valid_name(request.name) || !hb::shared::game::is_valid(request.look) ||
		    !stats_in_range || stat_sum != hb::shared::net::character_stat_creation_sum)
		{
			log::info("character create rejected (invalid input): '{}'", request.name);
			return result::invalid_input;
		}

		if (m_player_db.count("characters", {{"account_id", account_id}}) >=
		    static_cast<std::int64_t>(hb::shared::net::character_slot_count))
		{
			return result::account_full;
		}
		if (m_player_db.count("characters", {{"name", request.name}}) != 0)
		{
			return result::name_taken;
		}

		// The starting map's id, read from world.db at create time and never cached at boot: the world server
		// may seed world.db after this server starts. Without it there is no position to write, so no character.
		if (!m_world_db.is_open())
		{
			log::error("character create refused for '{}': world.db is unavailable, so starting map '{}' has no id",
			           request.name, hb::shared::game::starting_map_name);
			return result::server_error;
		}
		const hb::shared::db::row_set starting_rows = m_world_db.select_rows(
			"maps", {"id"}, {{"internal_name", std::string(hb::shared::game::starting_map_name)}}, 1);
		if (starting_rows.empty())
		{
			log::error("character create refused for '{}': starting map '{}' is not in world.db", request.name,
			           hb::shared::game::starting_map_name);
			return result::server_error;
		}
		const std::int64_t starting_map_id = starting_rows[0].int64(starting_rows.column("id"));

		// The character row and its starting-position row are written atomically: a character
		// must never exist without a position the world server can read.
		hb::shared::db::database::transaction guard(m_player_db);

		const std::int64_t row_id = m_player_db.insert(
			"characters",
			{{"account_id", account_id},
		     {"name", request.name},
		     {"sex", static_cast<std::int64_t>(request.look.sex)},
		     {"skin", static_cast<std::int64_t>(request.look.skin)},
		     {"hair_style", static_cast<std::int64_t>(request.look.hair_style)},
		     {"hair_color", static_cast<std::int64_t>(request.look.hair_color)},
		     {"underwear_color", static_cast<std::int64_t>(request.look.underwear_color)},
		     {"strength", static_cast<std::int64_t>(request.stats[0])},
		     {"vitality", static_cast<std::int64_t>(request.stats[1])},
		     {"dexterity", static_cast<std::int64_t>(request.stats[2])},
		     {"intelligence", static_cast<std::int64_t>(request.stats[3])},
		     {"magic", static_cast<std::int64_t>(request.stats[4])},
		     {"spirit", static_cast<std::int64_t>(request.stats[5])},
		     {"agility", static_cast<std::int64_t>(request.stats[6])},
		     {"unspent_stat_points", static_cast<std::int64_t>(0)},
		     // charisma was dropped from the stat lineup (see migration 0010) but its column is still NOT NULL, so
		     // write the base floor to satisfy the constraint; it is orphaned - never read or shown again.
		     {"charisma", static_cast<std::int64_t>(hb::shared::net::character_stat_base)},
		     {"created_at", now_seconds()}});
		if (row_id < 0)
		{
			// the UNIQUE constraint also backstops creation races
			return m_player_db.count("characters", {{"name", request.name}}) != 0 ? result::name_taken
			                                                                      : result::server_error;
		}

		// A new character is parked at the starting map's initial point (sentinel position),
		// resolved to a concrete tile by the world server at entry.
		const std::int64_t position_id = m_player_db.insert(
			"character_position",
			{{"character_id", row_id},
		     {"map_id", starting_map_id},
		     {"x", static_cast<std::int64_t>(hb::shared::game::position_use_initial_point)},
		     {"y", static_cast<std::int64_t>(hb::shared::game::position_use_initial_point)},
		     {"direction", static_cast<std::int64_t>(hb::shared::game::default_spawn_direction)}});
		if (position_id < 0 || !guard.commit())
		{
			log::error("character create: failed to store starting position for '{}'", request.name);
			return result::server_error;
		}

		log::info("character created: '{}' (id {}, account {})", request.name, row_id, account_id);
		return result::ok;
	}

	enter_game_prep account_service::resolve_enter_game(const hb::shared::net::enter_game_request& request)
	{
		using result = hb::shared::net::enter_game_result;
		enter_game_prep prep;

		const std::int64_t account_id = verify_credentials(request.account, request.password);
		if (account_id < 0)
		{
			log::info("enter-game rejected (bad credentials) for account '{}'", request.account);
			prep.result = result::bad_credentials;
			return prep;
		}

		// ownership: the character must belong to THIS account (closes the original's
		// cross-account enter-game gap by construction)
		const hb::shared::db::row_set rows = m_player_db.select_rows(
			"characters", {"id"}, {{"account_id", account_id}, {"name", request.character}}, 1);
		if (rows.empty())
		{
			log::info("enter-game rejected (not owner): '{}' on account '{}'", request.character,
			          request.account);
			prep.result = result::not_owner;
			return prep;
		}

		prep.account_id = account_id;
		prep.character_id = rows[0].int64(rows.column("id"));
		prep.result = result::ok;
		log::info("enter-game authorized: '{}' (id {}) for account '{}'", request.character,
		          prep.character_id, request.account);
		return prep;
	}

	hb::shared::net::change_password_response
	account_service::change_password(const hb::shared::net::change_password_request& request)
	{
		using result = hb::shared::net::change_password_result;
		hb::shared::net::change_password_response response;

		const std::int64_t account_id = verify_credentials(request.account, request.old_password);
		if (account_id < 0)
		{
			log::info("password change rejected (bad credentials) for '{}'", request.account);
			response.result = result::bad_credentials;
			return response;
		}
		if (!is_valid_password(request.new_password))
		{
			response.result = result::invalid_input;
			return response;
		}

		const std::string salt = hb::shared::password::generate_salt_hex();
		const std::string hash =
			hb::shared::password::hash_password(request.new_password, salt, m_pepper);
		if (m_player_db.update("accounts", {{"password_hash", hash}, {"password_salt", salt}},
		                       {{"id", account_id}}) < 0)
		{
			response.result = result::server_error;
			return response;
		}
		// the old password's session proof must not outlive the change
		m_verified.erase(account_id);

		log::info("password changed for '{}'", request.account);
		response.result = result::ok;
		return response;
	}

	delete_character_prep
	account_service::resolve_delete_character(const hb::shared::net::delete_character_request& request)
	{
		using result = hb::shared::net::delete_character_result;
		delete_character_prep prep;

		const std::int64_t account_id = verify_credentials(request.account, request.password);
		if (account_id < 0)
		{
			log::info("character delete rejected (bad credentials) for '{}'", request.account);
			prep.result = result::bad_credentials;
			return prep;
		}
		prep.account_id = account_id;

		// scoped to the owning account so nobody deletes someone else's character
		const hb::shared::db::row_set rows =
			m_player_db.select_rows("characters", {"id"}, {{"account_id", account_id}, {"name", request.name}}, 1);
		if (rows.empty())
		{
			log::info("character delete rejected (not found): '{}' on account '{}'", request.name,
			          request.account);
			prep.result = result::not_found;
			return prep;
		}
		prep.character_id = rows[0].int64(rows.column("id"));
		prep.result = result::ok;
		return prep;
	}

	hb::shared::net::delete_character_response
	account_service::answer_delete(const delete_character_prep& prep, hb::shared::net::delete_character_result result)
	{
		hb::shared::net::delete_character_response response;
		response.result = result;
		if (prep.account_id >= 0)
		{
			response.characters = characters_of(prep.account_id);
		}
		return response;
	}

	hb::shared::net::delete_character_response
	account_service::delete_character(const delete_character_prep& prep, const std::string& name)
	{
		using result = hb::shared::net::delete_character_result;

		// gamedata.db first: the two databases can't share a transaction, and this order leaves the
		// harmless failure behind if the player.db delete below fails. (see decisions/server-data.md)
		if (!m_gamedata_db.is_open())
		{
			log::warning("character delete refused: '{}' (id {}) - gamedata.db is not open, so its buy-back rows and "
			             "ground-item ownership could not be cleared",
			             name, prep.character_id);
			return answer_delete(prep, result::server_error);
		}
		{
			hb::shared::db::database::transaction guard(m_gamedata_db);
			const std::int64_t buybacks = m_gamedata_db.remove(
				"buyback_history", {{"character_id", prep.character_id}, {"account_id", prep.account_id}});
			// owner and window together: a ground item row allows one only with the other
			const std::int64_t freed =
				m_gamedata_db.update("ground_items", {{"owner_character_id", nullptr}, {"owner_protect_until", nullptr}},
				                     {{"owner_character_id", prep.character_id}});
			if (buybacks < 0 || freed < 0 || !guard.commit())
			{
				log::error("character delete refused: '{}' (id {}) - its gamedata.db rows could not be cleared "
				           "(rolled back, nothing deleted)",
				           name, prep.character_id);
				return answer_delete(prep, result::server_error);
			}
			log::info("character delete: '{}' (id {}) - {} buy-back row(s) deleted, {} ground item(s) freed", name,
			          prep.character_id, buybacks, freed);
		}

		// player.db: matched on (id, account_id), so a character id alone can never delete another account's row.
		// Child rows (position, items, spell book) cascade via their foreign keys.
		const std::int64_t removed =
			m_player_db.remove("characters", {{"id", prep.character_id}, {"account_id", prep.account_id}});
		if (removed < 0)
		{
			log::error("character delete FAILED after gamedata cleanup: '{}' (id {}) - the character remains, without "
			           "its buy-back list or its ground-item claims",
			           name, prep.character_id);
			return answer_delete(prep, result::server_error);
		}
		if (removed == 0)
		{
			// deleted between resolve and now - by another request on this same single-threaded loop, which cannot
			// happen today; answered honestly rather than assumed
			return answer_delete(prep, result::not_found);
		}
		log::info("character deleted: '{}' (id {}, account {})", name, prep.character_id, prep.account_id);
		return answer_delete(prep, result::ok);
	}

} // namespace hb::server::login
