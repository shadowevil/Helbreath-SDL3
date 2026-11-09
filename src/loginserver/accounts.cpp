#include "accounts.h"

#include "shared/game/affix.h"
#include "shared/game/affix_catalog.h"
#include "shared/game/character_creation.h"
#include "shared/game/item.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace hb::server::login
{
	using hb::shared::net::account_create_result;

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
	                                 hb::shared::db::database& gamedata_db, std::string pepper,
	                                 const machine_salt& salt)
		: m_player_db(player_db), m_world_db(world_db), m_gamedata_db(gamedata_db), m_pepper(std::move(pepper)),
		  m_access(player_db, salt)
	{
	}

	account_create_result account_service::create(const hb::shared::net::account_create_request& request)
	{
		if (!hb::shared::game::is_valid_name(request.name) || !is_valid_password(request.password) ||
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
		if (!hb::shared::game::is_valid_name(request.name) || !is_valid_email(request.email))
		{
			return std::nullopt; // create() refuses these without hashing
		}
		// HB-0550: the name read runs only while a hash is still owed; once it is, create() reads the name itself
		std::optional<slow_work> work = next_hash_work(request.password);
		if (!work.has_value() || m_player_db.count("accounts", {{"name", request.name}}) != 0)
		{
			return std::nullopt;
		}
		return work;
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

	void account_service::begin_request(std::uint64_t owner, std::string peer_address)
	{
		m_owner = owner;
		m_peer_address = std::move(peer_address);
	}

	account_service::ban_standing account_service::standing_of(std::int64_t account_id)
	{
		const account_ban_state ban = m_access.account_ban(account_id, now_seconds());
		if (ban.read_failed)
		{
			return ban_standing::unknown;
		}
		return ban.refusal != access_refusal::none ? ban_standing::banned : ban_standing::clear;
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
		affix_verdicts verdicts; // HB-0840: each worn affix judged once for the whole list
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
				"player_items", {"item_id", "worn_slot", "color_id", "affix_id"},
				{{"character_id", char_id},
				 {"location", static_cast<std::int64_t>(hb::shared::game::item_location::equipped)}},
				static_cast<int>(hb::shared::net::max_worn_items));
			for (const hb::shared::db::row_set::row_view eq : equipped)
			{
				const std::int64_t item_id = eq.int64(equipped.column("item_id"));
				const std::int64_t worn_slot = eq.int64(equipped.column("worn_slot")); // a ring's finger; 0 = derive
				// HB-0840 plan sect. 9: the doll shows the copy's colour, as the world does - dye, else affix, else type
				const std::int64_t dye = eq.int64(equipped.column("color_id"));
				const hb::shared::db::column_index affix_column = equipped.column("affix_id");
				const hb::shared::db::row_set defs = m_world_db.select_rows(
					"items",
					{"display_id", "color_id", "equip_position", "item_type", "item_sub_type", "max_stack",
					 "ammo_sub_type"},
					{{"id", item_id}}, 1);
				for (const hb::shared::db::row_set::row_view def : defs)
				{
					// the world reads an affix its item's class no longer admits as plain (no tint)
					const hb::shared::db::column_index ammo_column = defs.column("ammo_sub_type");
					const hb::shared::game::affix_item_class item_class = hb::shared::game::affix_item_class_of(
						static_cast<int>(def.int64(defs.column("item_type"))),
						static_cast<int>(def.int64(defs.column("item_sub_type"))),
						static_cast<int>(def.int64(defs.column("equip_position"))),
						static_cast<int>(def.int64(defs.column("max_stack"))),
						def.is_null(ammo_column) ? 0 : static_cast<int>(def.int64(ammo_column)));
					const bool armor_located = hb::shared::game::has_armor_hit_location(
						static_cast<int>(def.int64(defs.column("equip_position"))),
						static_cast<int>(def.int64(defs.column("item_sub_type"))));
					const int affix_color = eq.is_null(affix_column)
					                            ? 0
					                            : loaded_affix_color(eq.int64(affix_column), item_class, armor_located,
					                                                 verdicts);
					hb::shared::net::worn_item piece;
					piece.display_id = static_cast<std::uint16_t>(def.int64(defs.column("display_id")));
					piece.color_id = static_cast<std::uint16_t>(hb::shared::game::affix_color_of(
						static_cast<int>(dye), affix_color,
						static_cast<int>(def.int64(defs.column("color_id"))), item_class));
					piece.equip_position = static_cast<std::uint8_t>(
						worn_slot != 0 ? worn_slot : def.int64(defs.column("equip_position")));
					entry.worn.push_back(piece);
				}
			}

			characters.push_back(std::move(entry));
		}
		return characters;
	}

	int account_service::loaded_affix_color(std::int64_t affix_id, hb::shared::game::affix_item_class item_class,
	                                        bool armor_located, affix_verdicts& verdicts)
	{
		auto verdict = verdicts.find(affix_id);
		if (verdict == verdicts.end())
		{
			verdict = verdicts.emplace(affix_id, serving_affix(affix_id)).first;
		}
		const std::optional<hb::shared::game::affix_definition>& affix = verdict->second;
		const bool serves =
			affix.has_value() && hb::shared::game::affix_admits_piece(*affix, item_class, armor_located);
		return serves ? affix->color_id : 0;
	}

	hb::shared::game::affix_effect_view account_service::effect_view_of(const hb::shared::game::affix_definition& affix,
	                                                                    int effect_id)
	{
		namespace game = hb::shared::game;
		game::affix_effect_view view{.effect_id = effect_id, .claims = {.owner_affix_id = affix.id}};
		const std::int64_t id = effect_id;
		const hb::shared::db::row_set effects = m_world_db.select_rows(
			"item_effects", {"kind", "trigger_type", "value_min", "value_max", "status_effect_id", "lifetime_seconds"},
			{{"id", id}}, 1);
		if (effects.size() == 1)
		{
			const auto cell = [&effects](std::string_view column)
			{
				const hb::shared::db::column_index at = effects.column(column);
				return effects[0].is_null(at) ? 0 : static_cast<int>(effects[0].int64(at));
			};
			view.row = game::affix_effect_row{.id = effect_id,
			                                  .kind = cell("kind"),
			                                  .trigger = cell("trigger_type"),
			                                  .value_min = cell("value_min"),
			                                  .value_max = cell("value_max"),
			                                  .status_effect_id = cell("status_effect_id"),
			                                  .lifetime_seconds = cell("lifetime_seconds")};
		}
		// who else names the row, as the world finds it: any item type's slot, and the lowest loadable affix id
		for (const std::string_view slot : game::item_effect_slot_columns)
		{
			if (view.claims.slotted_by_item)
			{
				break;
			}
			view.claims.slotted_by_item =
				!m_world_db.select_rows("items", {"id"}, {{std::string(slot), id}}, 1).empty();
		}
		for (const std::string_view slot : game::affix_effect_slot_columns)
		{
			const hb::shared::db::row_set sharers =
				m_world_db.select_rows("affixes", game::affix_row_columns(), {{std::string(slot), id}});
			for (const hb::shared::db::row_set::row_view row : sharers)
			{
				game::affix_definition sharer = game::read_affix_row(sharers, row);
				if (game::affix_fault(sharer).empty() && attach_attribute(sharer))
				{
					view.claims.owner_affix_id = std::min(view.claims.owner_affix_id, sharer.id);
				}
			}
		}
		return view;
	}

	bool account_service::attach_attribute(hb::shared::game::affix_definition& affix)
	{
		namespace game = hb::shared::game;
		const std::int64_t attribute_id = affix.attribute_id;
		const hb::shared::db::row_set rows =
			m_world_db.select_rows("affix_attributes", game::affix_attribute_columns(), {{"id", attribute_id}}, 1);
		if (rows.size() != 1)
		{
			return false;
		}
		const game::affix_attribute_definition attribute = game::read_affix_attribute_row(rows, rows[0]);
		if (!game::affix_attribute_fault(attribute).empty())
		{
			return false;
		}
		// a clash counts only with an attribute that loads, as the world's loaded-attribute names
		const hb::shared::db::row_set namesakes = m_world_db.select_rows(
			"affix_attributes", game::affix_attribute_columns(), {{"internal_name", affix.internal_name}}, 1);
		const bool names_an_attribute =
			namesakes.size() == 1 &&
			game::affix_attribute_fault(game::read_affix_attribute_row(namesakes, namesakes[0])).empty();
		if (!game::affix_name_clash_fault(affix, names_an_attribute).empty() ||
		    !game::affix_classes_fault(affix, attribute).empty())
		{
			return false;
		}
		game::attach_affix_attribute(affix, attribute);
		return true;
	}

	std::optional<hb::shared::game::affix_definition> account_service::serving_affix(std::int64_t affix_id)
	{
		namespace game = hb::shared::game;
		// the world's own reading and fault rules (game::read_affix_row and the three fault checks)
		const hb::shared::db::row_set rows =
			m_world_db.select_rows("affixes", game::affix_row_columns(), {{"id", affix_id}}, 1);
		if (rows.size() != 1)
		{
			return std::nullopt;
		}
		game::affix_definition affix = game::read_affix_row(rows, rows[0]);
		if (!game::affix_fault(affix).empty() || !attach_attribute(affix))
		{
			return std::nullopt;
		}
		// F.9, G.8: and over each of its own effect rows, by the one shared rule the world applies
		std::vector<game::affix_effect_view> views;
		for (const int effect_id : affix.effect_ids)
		{
			if (effect_id != game::no_item_effect)
			{
				views.push_back(effect_view_of(affix, effect_id));
			}
		}
		if (!game::affix_serving_fault(affix, views).empty())
		{
			return std::nullopt;
		}
		affix.needs_hit_location = game::affix_needs_hit_location(views); // G.7, as the world derives it
		return affix;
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
		// HB-0886: the bans, the fingerprint and the ledger row; a refused login with the right password is recorded
		const std::optional<std::uint32_t> build_id =
			request.build.has_value() ? std::optional<std::uint32_t>(request.build->build_id) : std::nullopt;
		const login_admission admission = m_access.admit_login(account_id, request.profile, m_peer_address, build_id,
		                                                      require_machine_profile, now_seconds());
		switch (admission.refusal)
		{
		case access_refusal::none:
			break;
		case access_refusal::suspended:
			log::info("login refused (suspended) for '{}'", request.name);
			response.result = hb::shared::net::login_result::account_suspended;
			response.suspended_until = admission.suspended_until;
			return response;
		case access_refusal::account_banned:
		case access_refusal::machine_banned:
			log::info("login refused (banned) for '{}'", request.name);
			response.result = hb::shared::net::login_result::account_banned;
			return response;
		case access_refusal::profile_missing:
			log::info("login refused (no machine profile) for '{}'", request.name);
			response.result = hb::shared::net::login_result::machine_profile_missing;
			return response;
		}
		if (admission.ledger_id < 0)
		{
			response.result = hb::shared::net::login_result::server_error; // logged by the guard
			return response;
		}
		// last_login_at is NULL until this first succeeds (a created-but-never-used account says so)
		static_cast<void>(m_player_db.update("accounts", {{"last_login_at", now_seconds()}},
		                                     {{"id", account_id}}));
		response.result = hb::shared::net::login_result::ok;
		response.ledger_id = static_cast<std::uint64_t>(admission.ledger_id);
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
		const ban_standing standing = standing_of(account_id);
		if (standing == ban_standing::unknown)
		{
			response.result = result::server_error; // fail closed: the ban read failed (logged)
			return response;
		}
		if (standing == ban_standing::banned)
		{
			log::info("character create rejected (banned) for account '{}'", request.account);
			response.result = result::bad_credentials; // D5: a plain refusal
			return response;
		}

		response.result =
			hb::shared::game::create_character(m_player_db, m_world_db, account_id, request, now_seconds()).result;
		response.characters = characters_of(account_id);
		return response;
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

		const std::int64_t character_id = rows[0].int64(rows.column("id"));
		// HB-0886: the bans again (one may have landed at char select) and the ledger row for the character
		const std::optional<std::uint32_t> build_id =
			request.build.has_value() ? std::optional<std::uint32_t>(request.build->build_id) : std::nullopt;
		const entry_admission entry = m_access.admit_entry(account_id, character_id, request.ledger_id, m_peer_address,
		                                                  build_id, require_machine_profile, now_seconds());
		if (entry.ledger_refused)
		{
			prep.result = result::bad_credentials;
			return prep;
		}
		switch (entry.refusal)
		{
		case access_refusal::none:
			break;
		case access_refusal::suspended:
			log::info("enter-game refused (suspended) for account '{}'", request.account);
			prep.result = result::account_suspended;
			prep.suspended_until = entry.suspended_until;
			return prep;
		case access_refusal::account_banned:
		case access_refusal::machine_banned:
		case access_refusal::profile_missing:
			log::info("enter-game refused (banned) for account '{}'", request.account);
			prep.result = result::account_banned;
			return prep;
		}
		if (entry.connection_id < 0)
		{
			prep.result = result::server_error; // logged by the guard
			return prep;
		}
		prep.account_id = account_id;
		prep.character_id = character_id;
		prep.connection_id = entry.connection_id;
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
		const ban_standing standing = standing_of(account_id);
		if (standing == ban_standing::unknown)
		{
			response.result = result::server_error; // fail closed: the ban read failed (logged)
			return response;
		}
		if (standing == ban_standing::banned)
		{
			log::info("password change rejected (banned) for '{}'", request.account);
			response.result = result::bad_credentials; // D5: a plain refusal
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
		const ban_standing standing = standing_of(account_id);
		if (standing == ban_standing::unknown)
		{
			prep.result = result::server_error; // fail closed: the ban read failed (logged)
			return prep;
		}
		if (standing == ban_standing::banned)
		{
			log::info("character delete rejected (banned) for '{}'", request.account);
			prep.result = result::bad_credentials; // D5: a plain refusal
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

#ifdef DEF_CLAUDE_TESTING
	bool account_service::self_test_delete_character(const std::string& name)
	{
		const hb::shared::db::row_set rows = m_player_db.select_rows("characters", {"id", "account_id"}, {{"name", name}}, 1);
		if (rows.empty())
		{
			log::error("self-test delete: no character named '{}'", name);
			return false;
		}
		delete_character_prep prep;
		prep.result = hb::shared::net::delete_character_result::ok;
		prep.character_id = rows[0].int64(rows.column("id"));
		prep.account_id = rows[0].int64(rows.column("account_id"));
		return delete_character(prep, name).result == hb::shared::net::delete_character_result::ok;
	}
#endif

	bool account_service::settle_deleted_items(std::int64_t character_id)
	{
		using hb::shared::db::value;
		// HB-0898: every holder links to item_provenance.id through this column; player_items.id is the row only.
		constexpr std::string_view link_column = "item_provenance_id";
		constexpr std::string_view provenance_key = "id";
		constexpr std::string_view holder_column = "holder_kind";
		const hb::shared::db::where by_character{{"character_id", character_id}};
		const std::string link_name(link_column);
		const std::string key_name(provenance_key);

		// Every whole item the character holds: the links of its player_items rows and of its whole buy-back rows.
		std::vector<value> links;
		const hb::shared::db::row_set bag = m_player_db.select_rows("player_items", {link_name}, by_character);
		if (m_player_db.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return false;
		}
		for (const hb::shared::db::row_set::row_view row : bag)
		{
			if (!row.is_null(bag.column(link_column)))
			{
				links.emplace_back(row.int64(bag.column(link_column)));
			}
		}
		const hb::shared::db::row_set pooled =
			m_gamedata_db.select_rows("buyback_history", {"id", link_name}, by_character);
		if (m_gamedata_db.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return false;
		}
		for (const hb::shared::db::row_set::row_view row : pooled)
		{
			if (row.is_null(pooled.column(link_column)))
			{
				continue;
			}
			links.emplace_back(row.int64(pooled.column(link_column)));
			// the row would cascade with the character, but its key to provenance refuses the removal below first
			if (m_gamedata_db.remove("buyback_history", {{"id", row.int64(pooled.column("id"))}}) < 0)
			{
				return false;
			}
		}
		// HB-0898: the rows go before their provenance (the key is checked per statement); the character's delete
		// would cascade them only after the provenance removal below had been refused.
		if (m_player_db.remove("player_items", by_character) < 0)
		{
			return false;
		}

		// The provenance of those links, and which of their item types is equipment.
		const hb::shared::db::row_set provenance =
			links.empty() ? hb::shared::db::row_set{}
			              : m_player_db.select_rows("item_provenance", {key_name, "item_id"}, {},
			                                        hb::shared::db::one_of{key_name, links});
		if (m_player_db.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return false;
		}
		std::vector<value> item_ids;
		for (const hb::shared::db::row_set::row_view row : provenance)
		{
			item_ids.emplace_back(row.int64(provenance.column("item_id")));
		}
		std::unordered_map<std::int64_t, bool> equipment;
		if (!item_ids.empty())
		{
			const hb::shared::db::row_set defs =
				m_world_db.select_rows("items", {"id", "equip_position"}, {}, hb::shared::db::one_of{"id", item_ids});
			if (m_world_db.last_failure().kind != hb::shared::db::failure_kind::none)
			{
				return false;
			}
			for (const hb::shared::db::row_set::row_view row : defs)
			{
				equipment[row.int64(defs.column("id"))] =
					row.int64(defs.column("equip_position")) != static_cast<std::int64_t>(hb::shared::game::equip_position::none);
			}
		}
		// A provenance row another row still links to (a dupe on the ground, in another pool or bag, or quarantined)
		// is kept as it stands: their keys point at it, and the world's verdict settles that copy.
		std::unordered_set<std::int64_t> still_named;
		if (!links.empty())
		{
			const std::array<std::pair<hb::shared::db::database*, std::string_view>, 4> referrers{
				{{&m_gamedata_db, "ground_items"},
				 {&m_gamedata_db, "buyback_history"},
				 {&m_player_db, "item_quarantine"},
				 {&m_player_db, "player_items"}}};
			for (const auto& [db, table] : referrers)
			{
				const hb::shared::db::row_set named =
					db->select_rows(std::string(table), {link_name}, {}, hb::shared::db::one_of{link_name, links});
				if (db->last_failure().kind != hb::shared::db::failure_kind::none)
				{
					return false;
				}
				for (const hb::shared::db::row_set::row_view row : named)
				{
					still_named.insert(row.int64(named.column(link_column)));
				}
			}
		}
		for (const hb::shared::db::row_set::row_view row : provenance)
		{
			const std::int64_t provenance_id = row.int64(provenance.column(provenance_key));
			if (still_named.contains(provenance_id))
			{
				log::warning("character delete: item provenance {} of character {} is still linked by another row - it is "
				             "kept as it stands",
				             provenance_id, character_id);
				continue;
			}
			const auto kind = equipment.find(row.int64(provenance.column("item_id")));
			const bool keep = kind != equipment.end() && kind->second;
			const std::int64_t written =
				keep ? m_player_db.update("item_provenance",
				                          {{std::string(holder_column),
				                            static_cast<std::int64_t>(hb::shared::game::item_holder::destroyed)}},
				                          {{key_name, provenance_id}})
				     : m_player_db.remove("item_provenance", {{key_name, provenance_id}});
			if (written < 0)
			{
				return false;
			}
		}

		// The flags and the quarantined copies stay, naming no character (their key to it is NO ACTION).
		// HB-0886: the ledger keeps its rows and their character_at; only the character goes
		return m_player_db.update("flag_events", {{"character_id", nullptr}}, by_character) >= 0 &&
		       m_player_db.update("connection_ledger", {{"character_id", nullptr}}, by_character) >= 0 &&
		       m_player_db.update("item_quarantine", {{"character_id", nullptr}}, by_character) >= 0;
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
			if (freed >= 0 && !settle_deleted_items(prep.character_id))
			{
				freed = hb::shared::db::database::failed_call;
			}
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
