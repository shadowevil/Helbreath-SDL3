#include "accounts.h"

#include "shared/game/item.h"
#include "shared/game/spawn.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <array>
#include <optional>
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
		return std::all_of(password.begin(), password.end(),
		                   [](char character)
		                   { return character >= hb::shared::ascii::printable_first && character <= hb::shared::ascii::printable_last; });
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

		const hashed_password stored = hash_new_password(request.password);

		const std::int64_t row_id = m_player_db.insert("accounts", {{"name", request.name},
		                                                            {"password_hash", stored.hash},
		                                                            {"password_salt", stored.salt},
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

	account_service::account_credentials account_service::find_account(const std::string& name)
	{
		account_credentials found;
		const hb::shared::db::row_set rows =
			m_player_db.select_rows("accounts", {"id", "password_hash", "password_salt"}, {{"name", name}}, 1);
		if (rows.empty())
		{
			return found;
		}
		const hb::shared::db::row_set::row_view row = rows[0];
		found.found = true;
		found.hash = row.text(rows.column("password_hash"));
		found.salt = row.text(rows.column("password_salt"));
		found.id = row.int64(rows.column("id"));
		return found;
	}

	account_service::password_state account_service::check_password(const std::string& name, const std::string& password,
	                                                                slow_work& work)
	{
		const account_credentials account = find_account(name);
		if (!account.found)
		{
			return password_state::rejected;
		}
		work.account_id = account.id;
		const auto proof = session_proof(password, account.salt, m_pepper);
		const auto cached = m_verified.find(account.id);
		if (cached != m_verified.end() && proofs_equal(cached->second, proof))
		{
			return password_state::verified;
		}
		for (const rejected_proof& known : m_rejected)
		{
			if (known.owner == m_owner && known.account_id == account.id && proofs_equal(known.proof, proof))
			{
				return password_state::rejected;
			}
		}
		work.job.verify = true;
		work.job.password = password;
		work.job.salt = account.salt;
		work.job.expected_hash = account.hash;
		work.proof = proof;
		return password_state::needs_work;
	}

	std::int64_t account_service::verify_credentials(const std::string& name,
	                                                 const std::string& password)
	{
		slow_work work;
		switch (check_password(name, password, work))
		{
		case password_state::verified:
			return work.account_id;
		case password_state::rejected:
			return -1;
		case password_state::needs_work:
			break;
		}
		// Reached only when the caller skipped next_slow_work: still correct, but it hashes on this thread.
		if (!hb::shared::password::verify_password(password, work.job.salt, m_pepper, work.job.expected_hash))
		{
			return -1;
		}
		m_verified[work.account_id] = work.proof;
		return work.account_id;
	}

	std::optional<slow_work> account_service::next_hash_work(const std::string& password)
	{
		if (!is_valid_password(password))
		{
			return std::nullopt;
		}
		for (const hashed_password& done : m_hashed)
		{
			if (done.owner == m_owner && done.password == password)
			{
				return std::nullopt;
			}
		}
		slow_work work;
		work.job.verify = false;
		work.job.password = password;
		work.job.salt = hb::shared::password::generate_salt_hex();
		return work;
	}

	account_service::hashed_password account_service::hash_new_password(const std::string& password)
	{
		for (const hashed_password& done : m_hashed)
		{
			if (done.owner == m_owner && done.password == password)
			{
				return done;
			}
		}
		hashed_password fresh;
		fresh.password = password;
		fresh.salt = hb::shared::password::generate_salt_hex();
		fresh.hash = hb::shared::password::hash_password(password, fresh.salt, m_pepper);
		return fresh;
	}

	std::optional<slow_work> account_service::next_slow_work(const hb::shared::net::account_create_request& request)
	{
		if (!is_valid_name(request.name) || !is_valid_email(request.email) ||
		    m_player_db.count("accounts", {{"name", request.name}}) != 0)
		{
			return std::nullopt; // create() refuses these without hashing
		}
		return next_hash_work(request.password);
	}

	std::optional<slow_work> account_service::next_slow_work(const hb::shared::net::login_request& request)
	{
		slow_work work;
		return check_password(request.name, request.password, work) == password_state::needs_work
		           ? std::optional<slow_work>(std::move(work))
		           : std::nullopt;
	}

	std::optional<slow_work> account_service::next_slow_work(const hb::shared::net::character_create_request& request)
	{
		slow_work work;
		return check_password(request.account, request.password, work) == password_state::needs_work
		           ? std::optional<slow_work>(std::move(work))
		           : std::nullopt;
	}

	std::optional<slow_work> account_service::next_slow_work(const hb::shared::net::change_password_request& request)
	{
		slow_work work;
		switch (check_password(request.account, request.old_password, work))
		{
		case password_state::needs_work:
			return work;
		case password_state::rejected:
			return std::nullopt;
		case password_state::verified:
			break;
		}
		return next_hash_work(request.new_password);
	}

	std::optional<slow_work> account_service::next_slow_work(const hb::shared::net::delete_character_request& request)
	{
		slow_work work;
		return check_password(request.account, request.password, work) == password_state::needs_work
		           ? std::optional<slow_work>(std::move(work))
		           : std::nullopt;
	}

	std::optional<slow_work> account_service::next_slow_work(const hb::shared::net::enter_game_request& request)
	{
		slow_work work;
		return check_password(request.account, request.password, work) == password_state::needs_work
		           ? std::optional<slow_work>(std::move(work))
		           : std::nullopt;
	}

	void account_service::apply_slow_result(const slow_work& work, const password_outcome& outcome)
	{
		if (!work.job.verify)
		{
			m_hashed.push_back(hashed_password{m_owner, work.job.password, work.job.salt, outcome.hash});
			return;
		}
		if (outcome.ok)
		{
			m_verified[work.account_id] = work.proof;
			return;
		}
		m_rejected.push_back(rejected_proof{m_owner, work.account_id, work.proof});
	}

	void account_service::begin_request(std::uint64_t owner)
	{
		m_owner = owner;
	}

	void account_service::end_request()
	{
		const auto owned = [this](const auto& entry) { return entry.owner == m_owner; };
		std::erase_if(m_rejected, owned);
		std::erase_if(m_hashed, owned);
	}

	std::vector<hb::shared::net::character_summary> account_service::characters_of(std::int64_t account_id)
	{
		std::vector<hb::shared::net::character_summary> characters;
		// select_rows orders by the table's primary key, so slot i is the account's i-th oldest character.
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

			// The character's current map as its raw internal name: player stores the id, world names it.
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

			// Dressed-doll gear: player_items (equipped) gives item ids, world items resolves each to a display_id.
			const hb::shared::db::row_set equipped = m_player_db.select_rows(
				"player_items", {"item_id", "worn_slot"},
				{{"character_id", char_id},
				 {"location", static_cast<std::int64_t>(hb::shared::game::item_location::equipped)}},
				static_cast<int>(hb::shared::net::max_worn_items));
			for (const hb::shared::db::row_set::row_view eq : equipped)
			{
				const std::int64_t item_id = eq.int64(equipped.column("item_id"));
				const std::int64_t worn_slot = eq.int64(equipped.column("worn_slot")); // a ring's finger; 0 = derive
				const hb::shared::db::row_set defs =
					m_world_db.select_rows("items", {"display_id", "color_id", "equip_position"}, {{"id", item_id}}, 1);
				for (const hb::shared::db::row_set::row_view def : defs)
				{
					hb::shared::net::worn_item piece;
					piece.display_id = static_cast<std::uint16_t>(def.int64(defs.column("display_id")));
					piece.color_id = static_cast<std::uint16_t>(def.int64(defs.column("color_id")));
					piece.equip_position = static_cast<std::uint8_t>(
						worn_slot != 0 ? worn_slot : def.int64(defs.column("equip_position")));
					entry.worn.push_back(piece);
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

	bool account_service::colors_exist(const hb::shared::game::appearance& look)
	{
		using usage = hb::shared::game::appearance_usage;
		const std::array picked = {std::pair{usage::skin, look.skin}, std::pair{usage::hair, look.hair_color},
		                           std::pair{usage::underwear, look.underwear_color}};
		for (const auto& [kind, id] : picked)
		{
			const std::int64_t found = m_world_db.count(
				"appearance_colors", {{"usage", static_cast<std::int64_t>(kind)}, {"id", static_cast<std::int64_t>(id)}});
			if (found != 1)
			{
				return false;
			}
		}
		return true;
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
		if (!is_valid_name(request.name) || !hb::shared::game::is_valid(request.look) || !colors_exist(request.look) ||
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

		// The starting map's id, read from world at create time and never cached at boot. Without it there is no
		// position to write, so no character.
		const hb::shared::db::row_set starting_rows = m_world_db.select_rows(
			"maps", {"id"}, {{"internal_name", std::string(hb::shared::game::starting_map_name)}}, 1);
		if (starting_rows.empty())
		{
			log::error("character create refused for '{}': starting map '{}' is not in hb_world", request.name,
			           hb::shared::game::starting_map_name);
			return result::server_error;
		}
		const std::int64_t starting_map_id = starting_rows[0].int64(starting_rows.column("id"));

		// HB-0489: every mastery a new character starts above 0 (the resistances), read at create time like the map.
		const hb::shared::db::row_set mastery_rows = m_world_db.select_rows("masteries", {"id", "start_mastery"}, {});
		if (m_world_db.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::error("character create refused for '{}': the hb_world mastery roster could not be read", request.name);
			return result::server_error;
		}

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
		if (position_id < 0)
		{
			log::error("character create: failed to store starting position for '{}'", request.name);
			return result::server_error;
		}
		const hb::shared::db::column_index mastery_id_column = mastery_rows.column("id");
		const hb::shared::db::column_index start_column = mastery_rows.column("start_mastery");
		for (const hb::shared::db::row_set::row_view mastery : mastery_rows)
		{
			const std::int64_t start_mastery = mastery.int64(start_column);
			if (start_mastery <= 0)
			{
				continue; // no row = 0
			}
			const std::int64_t written = m_player_db.insert(
				"character_masteries", {{"character_id", row_id},
			                            {"mastery_id", mastery.int64(mastery_id_column)},
			                            {"mastery", start_mastery},
			                            {"progress", std::int64_t{0}}});
			if (written < 0)
			{
				log::error("character create: failed to store starting mastery {} for '{}'",
				           mastery.int64(mastery_id_column), request.name);
				return result::server_error;
			}
		}
		if (!guard.commit())
		{
			log::error("character create: failed to commit '{}'", request.name);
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

		const hashed_password stored = hash_new_password(request.new_password);
		if (m_player_db.update("accounts", {{"password_hash", stored.hash}, {"password_salt", stored.salt}},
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

		// ONE transaction across player and gamedata; ground items first (a NO ACTION owner key), then the delete
		// cascades the rest. Matched on (id, account_id), so an id alone never deletes another account's row.
		result verdict = result::server_error;
		std::int64_t freed = 0;
		{
			hb::shared::db::database::transaction guard(m_player_db);
			freed = m_gamedata_db.update("ground_items",
			                             {{"owner_character_id", nullptr}, {"owner_protect_until", nullptr}},
			                             {{"owner_character_id", prep.character_id}});
			const std::int64_t removed =
				freed < 0 ? freed
				          : m_player_db.remove("characters", {{"id", prep.character_id}, {"account_id", prep.account_id}});
			if (removed == 0)
			{
				// gone between resolve and now - not possible on this single-threaded loop; answered honestly
				verdict = result::not_found;
			}
			else if (removed > 0 && guard.commit())
			{
				verdict = result::ok;
			}
		}
		if (verdict == result::server_error)
		{
			const hb::shared::db::failure& failure = m_player_db.last_failure();
			log::error("character delete FAILED: '{}' (id {}) - rolled back, nothing deleted (failure kind {}, engine "
			           "code {}: {})",
			           name, prep.character_id, static_cast<int>(failure.kind), failure.native_code, failure.message);
		}
		else if (verdict == result::ok)
		{
			log::info("character deleted: '{}' (id {}, account {}) - {} ground item(s) freed", name, prep.character_id,
			          prep.account_id, freed);
		}
		return answer_delete(prep, verdict);
	}

} // namespace hb::server::login
