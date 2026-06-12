#include "accounts.h"

#include "shared/util/log.h"
#include "shared/util/password.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <utility>
#include <vector>

namespace hb::server::login
{
namespace
{

using hb::shared::net::account_create_result;

constexpr std::size_t name_min = 3;
constexpr std::size_t password_min = 4;

bool is_valid_name(const std::string& name)
{
	if (name.size() < name_min || name.size() > hb::shared::net::account_name_size)
	{
		return false;
	}
	return std::all_of(name.begin(), name.end(), [](char character)
	                   { return (character >= 'a' && character <= 'z') ||
	                            (character >= 'A' && character <= 'Z') ||
	                            (character >= '0' && character <= '9'); });
}

bool is_valid_password(const std::string& password)
{
	if (password.size() < password_min || password.size() > hb::shared::net::account_password_size)
	{
		return false;
	}
	return std::all_of(password.begin(), password.end(),
	                   [](char character) { return character >= 32 && character <= 126; });
}

bool is_valid_email(const std::string& email)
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

std::int64_t now_seconds()
{
	return std::chrono::duration_cast<std::chrono::seconds>(
	           std::chrono::system_clock::now().time_since_epoch())
	    .count();
}

// cheap per-session proof of a password the slow hash already verified once;
// salt and pepper are fixed-length, so the concatenation cannot be ambiguous
std::array<std::uint8_t, 32> session_proof(const std::string& password, const std::string& salt,
                                           const std::string& pepper)
{
	std::vector<std::uint8_t> bytes;
	bytes.reserve(password.size() + salt.size() + pepper.size());
	bytes.insert(bytes.end(), password.begin(), password.end());
	bytes.insert(bytes.end(), salt.begin(), salt.end());
	bytes.insert(bytes.end(), pepper.begin(), pepper.end());
	return hb::shared::password::sha256(bytes);
}

bool proofs_equal(const std::array<std::uint8_t, 32>& first,
                  const std::array<std::uint8_t, 32>& second)
{
	// constant-time comparison
	unsigned char difference = 0;
	for (std::size_t i = 0; i < first.size(); ++i)
	{
		difference |= static_cast<unsigned char>(first[i] ^ second[i]);
	}
	return difference == 0;
}

} // namespace

account_service::account_service(hb::shared::db::database& player_db, std::string pepper)
	: m_player_db(player_db), m_pepper(std::move(pepper))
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
	const auto rows = m_player_db.select("accounts", {"id", "password_hash", "password_salt"},
	                                     {{"name", name}}, 1);
	if (rows.empty())
	{
		return -1;
	}
	const auto& row = rows.front();
	const auto& hash = std::get<std::string>(row.at("password_hash"));
	const auto& salt = std::get<std::string>(row.at("password_salt"));
	const std::int64_t account_id = std::get<std::int64_t>(row.at("id"));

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
	std::vector<hb::shared::net::character_summary> characters;
	const auto rows = m_player_db.select(
		"characters", {"name", "sex", "skin", "hair_style", "hair_color", "underwear_color", "level"},
		{{"account_id", account_id}}, static_cast<int>(hb::shared::net::character_slot_count));
	characters.reserve(rows.size());
	for (const auto& row : rows)
	{
		hb::shared::net::character_summary entry;
		entry.name = std::get<std::string>(row.at("name"));
		entry.look.sex = static_cast<std::uint8_t>(std::get<std::int64_t>(row.at("sex")));
		entry.look.skin = static_cast<std::uint8_t>(std::get<std::int64_t>(row.at("skin")));
		entry.look.hair_style = static_cast<std::uint8_t>(std::get<std::int64_t>(row.at("hair_style")));
		entry.look.hair_color = static_cast<std::uint8_t>(std::get<std::int64_t>(row.at("hair_color")));
		entry.look.underwear_color =
			static_cast<std::uint8_t>(std::get<std::int64_t>(row.at("underwear_color")));
		entry.level = static_cast<std::uint16_t>(std::get<std::int64_t>(row.at("level")));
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

	// the client sent optimistically; everything is re-validated here
	int stat_sum = 0;
	bool stats_in_range = true;
	for (const std::uint8_t stat : request.stats)
	{
		stat_sum += stat;
		stats_in_range = stats_in_range &&
		                 stat >= hb::shared::net::character_stat_minimum &&
		                 stat <= hb::shared::net::character_stat_maximum;
	}
	if (!is_valid_name(request.name) || !hb::shared::game::is_valid(request.look) ||
	    !stats_in_range || stat_sum != hb::shared::net::character_stat_pool)
	{
		log::info("character create rejected (invalid input): '{}'", request.name);
		response.result = result::invalid_input;
		response.characters = characters_of(account_id);
		return response;
	}

	if (m_player_db.count("characters", {{"account_id", account_id}}) >=
	    static_cast<std::int64_t>(hb::shared::net::character_slot_count))
	{
		response.result = result::account_full;
		response.characters = characters_of(account_id);
		return response;
	}
	if (m_player_db.count("characters", {{"name", request.name}}) != 0)
	{
		response.result = result::name_taken;
		response.characters = characters_of(account_id);
		return response;
	}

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
	     {"charisma", static_cast<std::int64_t>(request.stats[5])},
	     {"created_at", now_seconds()}});
	if (row_id < 0)
	{
		// the UNIQUE constraint also backstops creation races
		response.result = m_player_db.count("characters", {{"name", request.name}}) != 0
		                      ? result::name_taken
		                      : result::server_error;
		response.characters = characters_of(account_id);
		return response;
	}

	log::info("character created: '{}' (id {}, account {})", request.name, row_id, account_id);
	response.result = result::ok;
	response.characters = characters_of(account_id);
	return response;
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

hb::shared::net::delete_character_response
account_service::delete_character(const hb::shared::net::delete_character_request& request)
{
	using result = hb::shared::net::delete_character_result;
	hb::shared::net::delete_character_response response;

	const std::int64_t account_id = verify_credentials(request.account, request.password);
	if (account_id < 0)
	{
		log::info("character delete rejected (bad credentials) for '{}'", request.account);
		response.result = result::bad_credentials;
		return response;
	}

	// scoped to the owning account so nobody deletes someone else's character;
	// child rows cascade via their foreign keys
	const std::int64_t removed =
		m_player_db.remove("characters", {{"account_id", account_id}, {"name", request.name}});
	if (removed < 0)
	{
		response.result = result::server_error;
		response.characters = characters_of(account_id);
		return response;
	}
	if (removed == 0)
	{
		response.result = result::not_found;
		response.characters = characters_of(account_id);
		return response;
	}

	log::info("character deleted: '{}' (account {})", request.name, account_id);
	response.result = result::ok;
	response.characters = characters_of(account_id);
	return response;
}

} // namespace hb::server::login
