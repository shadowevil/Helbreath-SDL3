#include "access_guard.h"

#include "shared/game/account_bans.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <system_error>
#include <utility>

namespace hb::server::login
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace db = hb::shared::db;
		using hb::shared::game::ban_level;
		using hb::shared::game::ledger_part_columns;

		// Separate each HMAC from every other use of the salt or the token; bump the digit if a layout changes.
		constexpr std::string_view part_tag = "hb.part.v1";
		constexpr std::string_view generic_tag = "hb.generic.v1";
		constexpr std::string_view machine_id_tag = "hb.amid.v1";
		constexpr int hex_radix = 16;
		constexpr std::size_t hex_digits_per_byte = hb::shared::password::hex_digits_per_byte;
		// a token mint that meets a taken token (a 128-bit collision) draws once more, then gives up
		constexpr int token_mint_attempts = 2;

		constexpr std::string_view ledger_table = "connection_ledger";
		constexpr std::string_view tokens_table = "account_tokens";
		constexpr std::string_view banned_parts_table = "banned_machine_parts";

		[[nodiscard]] std::size_t slot_of(net::machine_part kind)
		{
			return static_cast<std::size_t>(static_cast<std::uint8_t>(kind) - net::first_machine_part);
		}

		[[nodiscard]] std::vector<std::uint8_t> bytes_of(std::span<const std::uint8_t> digest)
		{
			return std::vector<std::uint8_t>(digest.begin(), digest.end());
		}

		[[nodiscard]] db::value cell_of(const std::optional<machine_digest>& digest)
		{
			return digest.has_value() ? db::value(bytes_of(*digest)) : db::value(nullptr);
		}

		[[nodiscard]] std::optional<machine_digest> digest_of(const db::row_set::row_view& row, db::column_index column)
		{
			if (row.is_null(column))
			{
				return std::nullopt;
			}
			const std::vector<std::uint8_t>& bytes = row.blob(column);
			if (bytes.size() != hb::shared::password::sha256_digest_bytes)
			{
				return std::nullopt;
			}
			machine_digest digest{};
			std::ranges::copy(bytes, digest.begin());
			return digest;
		}

		[[nodiscard]] machine_digest salted_part(const machine_salt& salt, net::machine_part kind,
		                                         const machine_digest& client_digest)
		{
			std::vector<std::uint8_t> message(part_tag.begin(), part_tag.end());
			message.push_back(static_cast<std::uint8_t>(kind));
			message.insert(message.end(), client_digest.begin(), client_digest.end());
			return hb::shared::password::hmac_sha256(salt, message);
		}

		[[nodiscard]] std::vector<std::string> ledger_columns()
		{
			std::vector<std::string> columns = {"id",        "account_id",         "character_id",    "ip_address",
			                                    "outcome",   "generic_set",        "account_machine_id",
			                                    "profile_version", "present_mask", "placeholder_mask", "connected_at"};
			for (const std::string_view column : ledger_part_columns)
			{
				columns.emplace_back(column);
			}
			return columns;
		}
	} // namespace

	std::size_t stored_machine::strong_count() const
	{
		std::size_t count = 0;
		for (std::size_t slot = 0; slot < parts.size(); ++slot)
		{
			if (net::is_strong_part(net::machine_part_at(slot)) && parts[slot].has_value())
			{
				++count;
			}
		}
		return count;
	}

	machine_match match_banned_machine(std::span<const banned_part_hit> strong_hits,
	                                   std::optional<std::int64_t> generic_ban_id)
	{
		// distinct strong kinds per (ban, machine); a map keeps the lowest ban first, so the verdict is stable
		std::map<std::pair<std::int64_t, std::int64_t>, std::set<std::int64_t>> kinds;
		for (const banned_part_hit& hit : strong_hits)
		{
			const auto kind = static_cast<net::machine_part>(hit.part_kind);
			if (hit.part_kind >= net::first_machine_part && net::is_strong_part(kind))
			{
				kinds[{hit.ban_id, hit.machine_index}].insert(hit.part_kind);
			}
		}
		machine_match result;
		for (const auto& [machine, matched] : kinds)
		{
			if (matched.size() >= strong_parts_to_refuse)
			{
				result.refuse = true;
				result.flag = machine_flag::none;
				result.ban_id = machine.first;
				return result;
			}
			if (!result.ban_id.has_value())
			{
				result.flag = machine_flag::one_strong;
				result.ban_id = machine.first;
			}
		}
		if (!result.ban_id.has_value() && generic_ban_id.has_value())
		{
			result.flag = machine_flag::generic_only;
			result.ban_id = generic_ban_id;
		}
		return result;
	}

	stored_machine salt_machine(const machine_salt& salt, const std::optional<net::machine_profile>& profile)
	{
		stored_machine machine;
		if (!profile.has_value())
		{
			return machine;
		}
		net::machine_profile kept = *profile;
		static_cast<void>(net::drop_placeholder_digests(kept));
		machine.has_profile = true;
		machine.present_mask = kept.present_mask;
		machine.placeholder_mask = kept.placeholder_mask;
		for (std::size_t slot = 0; slot < net::machine_part_count; ++slot)
		{
			const net::machine_part kind = net::machine_part_at(slot);
			if (kept.has(kind))
			{
				machine.parts[slot] = salted_part(salt, kind, kept.digest(kind));
			}
		}
		const auto& cpu = machine.parts[slot_of(net::machine_part::cpu_model)];
		const auto& gpu = machine.parts[slot_of(net::machine_part::gpu_model)];
		const auto& ram = machine.parts[slot_of(net::machine_part::ram_total)];
		if (cpu.has_value() && gpu.has_value() && ram.has_value())
		{
			std::vector<std::uint8_t> message(generic_tag.begin(), generic_tag.end());
			for (const machine_digest* part : {&*cpu, &*gpu, &*ram})
			{
				message.insert(message.end(), part->begin(), part->end());
			}
			machine.generic_set = hb::shared::password::hmac_sha256(salt, message);
		}
		return machine;
	}

	access_guard::access_guard(hb::shared::db::database& player_db, const machine_salt& salt)
		: m_player_db(player_db), m_salt(salt)
	{
	}

	std::optional<machine_salt> access_guard::parse_salt(std::string_view hex)
	{
		if (hex.size() != machine_salt_bytes * hex_digits_per_byte)
		{
			return std::nullopt;
		}
		machine_salt salt{};
		for (std::size_t i = 0; i < salt.size(); ++i)
		{
			const std::string_view pair = hex.substr(i * hex_digits_per_byte, hex_digits_per_byte);
			unsigned int byte = 0;
			const auto [end, failure] = std::from_chars(pair.data(), pair.data() + pair.size(), byte, hex_radix);
			if (failure != std::errc() || end != pair.data() + pair.size())
			{
				return std::nullopt;
			}
			salt[i] = static_cast<std::uint8_t>(byte);
		}
		return salt;
	}

	std::string access_guard::generate_salt_hex()
	{
		// each call is 16 random bytes (password::salt_bytes); two make the 32-byte machine salt
		static_assert(hb::shared::password::salt_bytes * 2 == machine_salt_bytes);
		return hb::shared::password::generate_salt_hex() + hb::shared::password::generate_salt_hex();
	}

	std::optional<bool> access_guard::has_machine_history(db::database& player_db)
	{
		const db::row_set banned_rows = player_db.select_rows(std::string(banned_parts_table), {"ban_id"}, {}, 1);
		if (player_db.last_failure().kind != db::failure_kind::none)
		{
			log::error("login: the banned-machine table could not be read");
			return std::nullopt;
		}
		if (!banned_rows.empty())
		{
			return true;
		}
		// the ledger's digests, read until the first one set (a fresh server holds few rows)
		std::vector<std::string> columns(ledger_part_columns.begin(), ledger_part_columns.end());
		columns.emplace_back("generic_set");
		bool found = false;
		const std::int64_t read = player_db.for_each_row(std::string(ledger_table), columns, {},
		                                                 [&found, &columns](const db::live_row& row)
		                                                 {
			                                                 for (std::size_t column = 0; column < columns.size(); ++column)
			                                                 {
				                                                 found = found || !row.is_null(column);
			                                                 }
			                                                 return !found;
		                                                 });
		if (read < 0 || player_db.last_failure().kind != db::failure_kind::none)
		{
			log::error("login: the connection ledger could not be read");
			return std::nullopt;
		}
		return found;
	}

	account_ban_state access_guard::account_ban(std::int64_t account_id, std::int64_t now)
	{
		account_ban_state state;
		const hb::shared::game::ban_record record = hb::shared::game::read_ban_record(m_player_db, account_id, now);
		bool failed = record.read_failed;
#ifdef DEF_CLAUDE_TESTING
		failed = failed || m_test_fail_ban_read;
#endif
		if (failed)
		{
			// fail closed: an unreadable ban record admits nobody (logged by the read)
			state.read_failed = true;
			return state;
		}
		if (!record.active.has_value())
		{
			return state;
		}
		state.ban_id = record.active->id;
		if (record.active->level == ban_level::temporary)
		{
			state.refusal = access_refusal::suspended;
			state.ends_at = record.active->ends_at;
		}
		else
		{
			state.refusal = access_refusal::account_banned;
		}
		return state;
	}

	stored_machine access_guard::store(const std::optional<net::machine_profile>& profile) const
	{
		return salt_machine(m_salt, profile);
	}

	machine_match access_guard::match(const stored_machine& machine)
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_test_fail_match_read)
		{
			return machine_match{.read_failed = true};
		}
#endif
		std::vector<db::value> strong;
		for (std::size_t slot = 0; slot < machine.parts.size(); ++slot)
		{
			if (net::is_strong_part(net::machine_part_at(slot)) && machine.parts[slot].has_value())
			{
				strong.emplace_back(bytes_of(*machine.parts[slot]));
			}
		}
		std::vector<banned_part_hit> hits;
		if (!strong.empty())
		{
			const db::row_set rows = m_player_db.select_rows(std::string(banned_parts_table),
			                                                 {"ban_id", "machine_index", "part_kind"}, {},
			                                                 db::one_of{"part_digest", std::move(strong)});
			if (m_player_db.last_failure().kind != db::failure_kind::none)
			{
				log::error("login: the banned-machine read failed - refused");
				return machine_match{.read_failed = true};
			}
			for (const db::row_set::row_view row : rows)
			{
				hits.push_back(banned_part_hit{row.int64(rows.column("ban_id")), row.int64(rows.column("machine_index")),
				                               row.int64(rows.column("part_kind"))});
			}
		}
		std::optional<std::int64_t> generic_ban;
		if (hits.empty() && machine.generic_set.has_value())
		{
			const db::row_set rows = m_player_db.select_rows(
				std::string(banned_parts_table), {"ban_id"},
				{{"part_digest", bytes_of(*machine.generic_set)}, {"part_kind", hb::shared::game::generic_set_part_kind}}, 1);
			if (m_player_db.last_failure().kind != db::failure_kind::none)
			{
				log::error("login: the banned generic-set read failed - refused");
				return machine_match{.read_failed = true};
			}
			if (!rows.empty())
			{
				generic_ban = rows[0].int64(rows.column("ban_id"));
			}
		}
		return match_banned_machine(hits, generic_ban);
	}

	std::optional<account_token> access_guard::token_of(std::int64_t account_id, std::int64_t now)
	{
		for (int attempt = 0; attempt < token_mint_attempts; ++attempt)
		{
			const db::row_set rows =
				m_player_db.select_rows(std::string(tokens_table), {"token"}, {{"account_id", account_id}}, 1);
			if (!rows.empty())
			{
				const std::vector<std::uint8_t>& bytes = rows[0].blob(rows.column("token"));
				if (bytes.size() != account_token_size)
				{
					log::error("login: account {} holds a malformed token", account_id);
					return std::nullopt;
				}
				account_token token{};
				std::ranges::copy(bytes, token.begin());
				return token;
			}
			std::random_device source;
			account_token token{};
			for (std::size_t i = 0; i < token.size(); i += sizeof(std::uint32_t))
			{
				const std::uint32_t word = source();
				std::memcpy(token.data() + i, &word, sizeof(word));
			}
			if (m_player_db.insert(std::string(tokens_table),
			                       {{"account_id", account_id}, {"token", bytes_of(token)}, {"minted_at", now}}) >= 0)
			{
				return token;
			}
			// a taken token or a concurrent mint: read again, then draw again
		}
		log::error("login: could not mint the token of account {}", account_id);
		return std::nullopt;
	}

	std::optional<machine_digest> access_guard::machine_id_of(std::int64_t account_id, const stored_machine& machine,
	                                                          std::int64_t now)
	{
		if (machine.strong_count() == 0)
		{
			return std::nullopt;
		}
		const std::optional<account_token> token = token_of(account_id, now);
		if (!token.has_value())
		{
			return std::nullopt;
		}
		std::vector<std::uint8_t> message(machine_id_tag.begin(), machine_id_tag.end());
		for (std::size_t slot = 0; slot < machine.parts.size(); ++slot)
		{
			if (!net::is_strong_part(net::machine_part_at(slot)))
			{
				continue;
			}
			const machine_digest part = machine.parts[slot].value_or(machine_digest{});
			message.insert(message.end(), part.begin(), part.end());
		}
		return hb::shared::password::hmac_sha256(*token, message);
	}

	db::fields access_guard::machine_fields(const stored_machine& machine) const
	{
		db::fields values;
		for (std::size_t slot = 0; slot < machine.parts.size(); ++slot)
		{
			values[std::string(ledger_part_columns[slot])] = cell_of(machine.parts[slot]);
		}
		values["generic_set"] = cell_of(machine.generic_set);
		values["profile_version"] =
			machine.has_profile ? db::value(static_cast<std::int64_t>(net::machine_profile_version)) : db::value(nullptr);
		values["present_mask"] = machine.has_profile ? db::value(static_cast<std::int64_t>(machine.present_mask))
		                                             : db::value(nullptr);
		values["placeholder_mask"] = machine.has_profile ? db::value(static_cast<std::int64_t>(machine.placeholder_mask))
		                                                 : db::value(nullptr);
		return values;
	}

	stored_machine access_guard::machine_of_row(const db::row_set& rows, db::row_set::row_view row)
	{
		stored_machine machine;
		machine.has_profile = !row.is_null(rows.column("profile_version"));
		if (machine.has_profile)
		{
			machine.present_mask = static_cast<std::uint16_t>(row.int64(rows.column("present_mask")));
			machine.placeholder_mask = static_cast<std::uint16_t>(row.int64(rows.column("placeholder_mask")));
		}
		for (std::size_t slot = 0; slot < machine.parts.size(); ++slot)
		{
			machine.parts[slot] = digest_of(row, rows.column(ledger_part_columns[slot]));
		}
		machine.generic_set = digest_of(row, rows.column("generic_set"));
		return machine;
	}

	login_admission access_guard::admit_login(std::int64_t account_id,
	                                          const std::optional<net::machine_profile>& profile,
	                                          const std::string& ip_address, std::optional<std::uint32_t> build_id,
	                                          bool require_profile, std::int64_t now)
	{
		login_admission admission;
		const stored_machine machine = store(profile);
		const account_ban_state ban = account_ban(account_id, now);
		machine_match matched;
		std::optional<std::int64_t> matched_ban;
		if (ban.read_failed)
		{
			return admission; // ledger_id -1, no row: answered server_error
		}
		if (ban.refusal != access_refusal::none)
		{
			admission.refusal = ban.refusal;
			admission.suspended_until = ban.ends_at;
			matched_ban = ban.ban_id;
		}
		else if (require_profile && (!machine.has_profile || machine.strong_count() < net::machine_profile_min_strong_parts))
		{
			admission.refusal = access_refusal::profile_missing;
		}
		else
		{
			matched = match(machine);
			if (matched.read_failed)
			{
				return admission; // ledger_id -1, no row: answered server_error
			}
			matched_ban = matched.ban_id;
			if (matched.refuse)
			{
				admission.refusal = access_refusal::machine_banned;
			}
		}
		db::fields values = machine_fields(machine);
		values["account_id"] = account_id;
		values["connected_at"] = now;
		values["ip_address"] = ip_address;
		values["client_build_id"] =
			build_id.has_value() ? db::value(static_cast<std::int64_t>(*build_id)) : db::value(nullptr);
		values["account_machine_id"] = cell_of(machine_id_of(account_id, machine, now));
		values["outcome"] = static_cast<std::int64_t>(admission.refusal);
		values["machine_flag"] = static_cast<std::int64_t>(matched.flag);
		values["matched_ban_id"] = matched_ban.has_value() ? db::value(*matched_ban) : db::value(nullptr);
		admission.ledger_id = m_player_db.insert(std::string(ledger_table), values);
		if (admission.ledger_id < 0)
		{
			log::error("login: the connection ledger row for account {} could not be written", account_id);
		}
		if (matched.flag != machine_flag::none)
		{
			log::warning("login: account {} matched banned machine of ban {} ({}) - admitted and flagged", account_id,
			             *matched.ban_id, matched.flag == machine_flag::one_strong ? "one strong part" : "generic parts");
		}
		return admission;
	}

	std::optional<bool> access_guard::is_latest_login(std::int64_t account_id, std::int64_t ledger_id)
	{
		// one index dive on (account_id, outcome): any admitted row of the account newer than this one
		const std::int64_t newer = m_player_db.count(
			std::string(ledger_table),
			{{"account_id", account_id}, {"outcome", static_cast<std::int64_t>(access_refusal::none)}},
			db::greater_than{"id", ledger_id});
		if (newer < 0 || m_player_db.last_failure().kind != db::failure_kind::none)
		{
			log::error("enter-game: the ledger of account {} could not be read - refused", account_id);
			return std::nullopt;
		}
		return newer == 0;
	}

	entry_admission access_guard::admit_entry(std::int64_t account_id, std::int64_t character_id,
	                                          std::optional<std::uint64_t> ledger_id, const std::string& ip_address,
	                                          std::optional<std::uint32_t> build_id, bool require_profile,
	                                          std::int64_t now)
	{
		entry_admission admission;
		const account_ban_state ban = account_ban(account_id, now);
		if (ban.read_failed)
		{
			return admission; // connection_id -1: answered server_error
		}
		if (ban.refusal != access_refusal::none)
		{
			admission.refusal = ban.refusal;
			admission.suspended_until = ban.ends_at;
			return admission;
		}
		stored_machine machine;
		std::optional<machine_digest> machine_id;
		bool usable = false;
		if (ledger_id.has_value())
		{
			const db::row_set rows = m_player_db.select_rows(std::string(ledger_table), ledger_columns(),
			                                                 {{"id", static_cast<std::int64_t>(*ledger_id)}}, 1);
			if (m_player_db.last_failure().kind != db::failure_kind::none)
			{
				log::error("enter-game: ledger row {} could not be read - refused", *ledger_id);
				return admission;
			}
			const bool owned = !rows.empty() && rows[0].int64(rows.column("account_id")) == account_id;
			if (owned)
			{
				// the row's machine is matched even when the row is spent, so a stale id never skips the match
				machine = machine_of_row(rows, rows[0]);
				machine_id = digest_of(rows[0], rows.column("account_machine_id"));
				const db::row_set::row_view row = rows[0];
				usable = row.int64(rows.column("outcome")) == static_cast<std::int64_t>(access_refusal::none) &&
				         row.is_null(rows.column("character_id")) && row.text(rows.column("ip_address")) == ip_address &&
				         now - row.int64(rows.column("connected_at")) <= ledger_entry_window_seconds;
			}
			if (usable)
			{
				const std::optional<bool> latest = is_latest_login(account_id, static_cast<std::int64_t>(*ledger_id));
				if (!latest.has_value())
				{
					return admission;
				}
				usable = *latest;
			}
		}
		if (!usable && require_profile)
		{
			// one world entry per login row: the account's newest admitted login, unspent, from this address, recent
			log::warning("enter-game refused: ledger row {} of account {} is not its latest unspent login from this "
			             "address within {} s",
			             ledger_id.value_or(0), account_id, ledger_entry_window_seconds);
			admission.ledger_refused = true;
			return admission;
		}
		const machine_match matched = match(machine);
		if (matched.read_failed)
		{
			return admission;
		}
		if (matched.refuse)
		{
			admission.refusal = access_refusal::machine_banned;
			return admission;
		}
		if (usable)
		{
			// spent once: only while character_id is still NULL, so two entries racing on one row cannot both take it
			const std::int64_t spent =
				m_player_db.update(std::string(ledger_table), {{"character_id", character_id}, {"character_at", now}},
				                   {{"id", static_cast<std::int64_t>(*ledger_id)}}, db::is_null{"character_id"});
			if (spent < 0)
			{
				log::error("enter-game: ledger row {} could not take its character", *ledger_id);
				return admission; // connection_id -1: the caller answers server_error
			}
			if (spent == 0)
			{
				log::warning("enter-game refused: ledger row {} was spent by another entry", *ledger_id);
				admission.ledger_refused = true;
				return admission;
			}
			admission.connection_id = static_cast<std::int64_t>(*ledger_id);
			return admission;
		}
		// Debug only (no fingerprint required): no usable login row, so the entry gets a row of its own
		db::fields values = machine_fields(machine);
		values["account_id"] = account_id;
		values["character_id"] = character_id;
		values["connected_at"] = now;
		values["character_at"] = now;
		values["ip_address"] = ip_address;
		values["client_build_id"] =
			build_id.has_value() ? db::value(static_cast<std::int64_t>(*build_id)) : db::value(nullptr);
		values["account_machine_id"] = cell_of(machine_id);
		values["outcome"] = static_cast<std::int64_t>(access_refusal::none);
		values["machine_flag"] = static_cast<std::int64_t>(matched.flag);
		values["matched_ban_id"] = matched.ban_id.has_value() ? db::value(*matched.ban_id) : db::value(nullptr);
		admission.connection_id = m_player_db.insert(std::string(ledger_table), values);
		if (admission.connection_id < 0)
		{
			log::error("enter-game: the connection ledger row for account {} could not be written", account_id);
		}
		return admission;
	}

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// A fingerprint whose parts are the digests of `seed` + the kind, as a client would send them.
		[[nodiscard]] net::machine_profile test_profile(std::string_view seed, std::uint16_t parts_mask)
		{
			net::machine_profile profile;
			for (std::size_t slot = 0; slot < net::machine_part_count; ++slot)
			{
				const net::machine_part kind = net::machine_part_at(slot);
				if ((parts_mask & net::machine_part_bit(kind)) != 0)
				{
					profile.set(kind, net::machine_part_digest_of(kind, std::string(seed) + std::to_string(slot)));
				}
			}
			return profile;
		}

		constexpr std::uint16_t every_part = 0xFF;
	} // namespace

	bool access_guard::self_test_rules()
	{
		hb::shared::util::self_test_checks check;
		const std::array<banned_part_hit, 2> two_strong = {banned_part_hit{7, 0, 1}, banned_part_hit{7, 0, 3}};
		const std::array<banned_part_hit, 2> split = {banned_part_hit{7, 0, 1}, banned_part_hit{7, 1, 3}};
		const std::array<banned_part_hit, 2> same_kind = {banned_part_hit{7, 0, 2}, banned_part_hit{7, 0, 2}};
		const machine_match refused = match_banned_machine(two_strong, std::nullopt);
		check(refused.refuse && refused.ban_id == 7, "access: two strong parts of one banned machine refuse");
		const machine_match spread = match_banned_machine(split, std::nullopt);
		check(!spread.refuse && spread.flag == machine_flag::one_strong,
		      "access: one strong part on each of two machines only flags");
		check(!match_banned_machine(same_kind, std::nullopt).refuse,
		      "access: one strong kind twice is one part, not two");
		const machine_match generic = match_banned_machine({}, 9);
		check(!generic.refuse && generic.flag == machine_flag::generic_only && generic.ban_id == 9,
		      "access: a generic-only match flags");
		check(match_banned_machine({}, std::nullopt).flag == machine_flag::none, "access: no hit, no flag");

		const machine_salt salt = *parse_salt(std::string(machine_salt_bytes * hex_digits_per_byte, 'a'));
		const machine_salt other = *parse_salt(std::string(machine_salt_bytes * hex_digits_per_byte, 'b'));
		const net::machine_profile profile = test_profile("pc", every_part);
		const stored_machine first = salt_machine(salt, profile);
		check(first.strong_count() == hb::shared::game::ledger_strong_part_count && first.generic_set.has_value() &&
		          salt_machine(salt, profile).parts == first.parts && salt_machine(other, profile).parts[0] != first.parts[0],
		      "access: parts salt the same with one salt, differently with another");
		net::machine_profile placeholder = profile;
		placeholder.set(net::machine_part::system_uuid,
		                net::machine_part_digest_of(net::machine_part::system_uuid, "00000000000000000000000000000000"));
		const stored_machine dropped = salt_machine(salt, placeholder);
		check(!dropped.parts[0].has_value() &&
		          (dropped.placeholder_mask & net::machine_part_bit(net::machine_part::system_uuid)) != 0,
		      "access: a placeholder part is never stored, so it never matches");
		check(!parse_salt("xyz").has_value() && generate_salt_hex().size() == machine_salt_bytes * hex_digits_per_byte &&
		          parse_salt(generate_salt_hex()).has_value(),
		      "access: the salt is 64 hex digits");
		return check.ok();
	}

	bool access_guard::self_test_database(const std::string& account_name, const std::string& other_account_name)
	{
		hb::shared::util::self_test_checks check;
		const auto account_of = [this](const std::string& name) -> std::int64_t
		{
			const db::row_set rows = m_player_db.select_rows("accounts", {"id"}, {{"name", name}}, 1);
			return rows.empty() ? -1 : rows[0].int64(rows.column("id"));
		};
		const std::int64_t banned = account_of(account_name);
		const std::int64_t other = account_of(other_account_name);
		check(banned > 0 && other > 0 && banned != other, "access db: both test accounts exist");
		if (banned <= 0 || other <= 0 || banned == other)
		{
			return check.ok();
		}
		const std::int64_t now = static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count());
		constexpr std::string_view test_ip = "192.0.2.10";
		constexpr std::uint32_t test_build = 4242;
		const net::machine_profile banned_pc = test_profile("banned-pc", every_part);
		const auto row_of = [this](std::int64_t id)
		{ return m_player_db.select_rows(std::string(ledger_table), {}, {{"id", id}}, 1); };

		// a clean login: admitted, its row holds the machine, the token and the address
		const login_admission clean = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		const db::row_set clean_row = row_of(clean.ledger_id);
		check(clean.refusal == access_refusal::none && clean.ledger_id > 0 && !clean_row.empty() &&
		          !clean_row[0].is_null(clean_row.column("account_machine_id")) &&
		          !clean_row[0].is_null(clean_row.column("part_nic_mac")) &&
		          clean_row[0].text(clean_row.column("ip_address")) == test_ip &&
		          clean_row[0].int64(clean_row.column("client_build_id")) == test_build &&
		          m_player_db.count(std::string(tokens_table), {{"account_id", banned}}) == 1,
		      "access db: an admitted login writes its ledger row and mints the account token");
		const login_admission again = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		const db::row_set again_row = row_of(again.ledger_id);
		check(!again_row.empty() && again_row[0].blob(again_row.column("account_machine_id")) ==
		                                clean_row[0].blob(clean_row.column("account_machine_id")) &&
		          m_player_db.count(std::string(tokens_table), {{"account_id", banned}}) == 1,
		      "access db: the same machine keeps its account-machine id, and the token is minted once");
		check(admit_login(other, std::nullopt, std::string(test_ip), test_build, true, now).refusal ==
		              access_refusal::profile_missing &&
		          admit_login(other, test_profile("thin", net::machine_part_bit(net::machine_part::nic_mac)),
		                      std::string(test_ip), test_build, true, now)
		                  .refusal == access_refusal::profile_missing &&
		          admit_login(other, std::nullopt, std::string(test_ip), test_build, false, now).refusal ==
		              access_refusal::none,
		      "access db: no block or one strong part is refused when required, admitted when not");

		// the three levels
		const hb::shared::game::ban_actor gm{other, std::nullopt};
		hb::shared::game::ban_request temporary{banned, ban_level::temporary, now + 3600, "self-test", gm, now};
		const hb::shared::game::ban_outcome temp_ban = hb::shared::game::issue_ban(m_player_db, temporary);
		const login_admission suspended = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		check(temp_ban.result == hb::shared::game::ban_result::ok && suspended.refusal == access_refusal::suspended &&
		          suspended.suspended_until == now + 3600 && suspended.ledger_id > 0,
		      "access db: a temporary ban suspends until its end, and the refused login is in the ledger");
		check(admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now + 3601).refusal ==
		          access_refusal::none,
		      "access db: an ended temporary ban refuses nothing");
		hb::shared::game::ban_request permanent{banned, ban_level::permanent, 0, "self-test", gm, now};
		const hb::shared::game::ban_outcome perm_ban = hb::shared::game::issue_ban(m_player_db, permanent);
		check(perm_ban.result == hb::shared::game::ban_result::ok &&
		          admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now).refusal ==
		              access_refusal::account_banned &&
		          admit_entry(banned, 0, static_cast<std::uint64_t>(clean.ledger_id), std::string(test_ip), test_build,
		                      true, now)
		                  .refusal == access_refusal::account_banned,
		      "access db: a permanent ban supersedes the temporary one and refuses login and entry");
		// the account may have logged in from other machines before this test (a verify script's wire login)
		const std::optional<std::size_t> machines_before = hb::shared::game::count_account_machines(m_player_db, banned);
		hb::shared::game::ban_request machine{banned, ban_level::machine, 0, "self-test", gm, now};
		const hb::shared::game::ban_outcome machine_ban = hb::shared::game::issue_ban(m_player_db, machine);
		check(machine_ban.result == hb::shared::game::ban_result::ok && machines_before.has_value() &&
		          *machines_before >= 1 && machine_ban.machines == *machines_before &&
		          m_player_db.count(std::string(banned_parts_table), {{"ban_id", machine_ban.ban_id}}) >=
		              static_cast<std::int64_t>(hb::shared::game::ledger_strong_part_count + 1),
		      "access db: a machine ban snapshots every machine of the account, at least this one's five strong parts "
		      "and generic set");
		check(hb::shared::game::issue_ban(m_player_db, permanent).result == hb::shared::game::ban_result::machine_active,
		      "access db: a ban over an active machine ban is refused");

		// another account on the banned machine
		check(admit_login(other, banned_pc, std::string(test_ip), test_build, true, now).refusal ==
		          access_refusal::machine_banned,
		      "access db: another account on the banned machine is refused");
		net::machine_profile two_parts = test_profile("fresh-pc", every_part);
		two_parts.set(net::machine_part::system_uuid, banned_pc.digest(net::machine_part::system_uuid));
		two_parts.set(net::machine_part::nic_mac, banned_pc.digest(net::machine_part::nic_mac));
		check(admit_login(other, two_parts, std::string(test_ip), test_build, true, now).refusal ==
		          access_refusal::machine_banned,
		      "access db: two strong parts of the banned machine refuse");
		net::machine_profile one_part = test_profile("fresh-pc", every_part);
		one_part.set(net::machine_part::os_install_id, banned_pc.digest(net::machine_part::os_install_id));
		const login_admission flagged = admit_login(other, one_part, std::string(test_ip), test_build, true, now);
		const db::row_set flagged_row = row_of(flagged.ledger_id);
		check(flagged.refusal == access_refusal::none && !flagged_row.empty() &&
		          flagged_row[0].int64(flagged_row.column("machine_flag")) ==
		              static_cast<std::int64_t>(machine_flag::one_strong) &&
		          flagged_row[0].int64(flagged_row.column("matched_ban_id")) == machine_ban.ban_id,
		      "access db: one strong part admits and flags the login");
		net::machine_profile generic_only = test_profile("fresh-pc", every_part);
		for (const net::machine_part kind :
		     {net::machine_part::cpu_model, net::machine_part::gpu_model, net::machine_part::ram_total})
		{
			generic_only.set(kind, banned_pc.digest(kind));
		}
		const login_admission generic = admit_login(other, generic_only, std::string(test_ip), test_build, true, now);
		const db::row_set generic_row = row_of(generic.ledger_id);
		check(generic.refusal == access_refusal::none && !generic_row.empty() &&
		          generic_row[0].int64(generic_row.column("machine_flag")) ==
		              static_cast<std::int64_t>(machine_flag::generic_only),
		      "access db: every generic part alone admits and flags the login");

		// unban: every ban lifted, the snapshot gone, the machine free again
		const std::optional<std::size_t> lifted =
			hb::shared::game::lift_bans(m_player_db, banned, gm, std::string("self-test"), now);
		check(lifted == std::optional<std::size_t>(1) &&
		          m_player_db.count(std::string(banned_parts_table), {{"ban_id", machine_ban.ban_id}}) == 0 &&
		          admit_login(other, banned_pc, std::string(test_ip), test_build, true, now).refusal ==
		              access_refusal::none &&
		          admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now).refusal ==
		              access_refusal::none,
		      "access db: /unban lifts the ban, deletes its machine parts and frees the machine");
		const hb::shared::game::ban_record record = hb::shared::game::read_ban_record(m_player_db, banned, now);
		check(!record.active.has_value() && record.earlier == 3, "access db: the lifted bans stay as history");

		// fail closed: a failed ban or banned-machine read refuses as a server error and writes no row
		const auto ledger_rows = [this](std::int64_t account)
		{ return m_player_db.count(std::string(ledger_table), {{"account_id", account}}); };
		const std::int64_t rows_before = ledger_rows(banned);
		m_test_fail_ban_read = true;
		const login_admission ban_unread = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		const entry_admission entry_unread =
			admit_entry(banned, 0, std::nullopt, std::string(test_ip), test_build, true, now);
		const account_ban_state state_unread = account_ban(banned, now);
		m_test_fail_ban_read = false;
		check(ban_unread.refusal == access_refusal::none && ban_unread.ledger_id < 0 &&
		          entry_unread.refusal == access_refusal::none && !entry_unread.ledger_refused &&
		          entry_unread.connection_id < 0 && state_unread.read_failed && ledger_rows(banned) == rows_before,
		      "access db: an unreadable ban record refuses login, entry and the D5 gate as a server error, no row");
		m_test_fail_match_read = true;
		const login_admission match_unread = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		m_test_fail_match_read = false;
		check(match_unread.refusal == access_refusal::none && match_unread.ledger_id < 0 &&
		          ledger_rows(banned) == rows_before,
		      "access db: an unreadable banned-machine table refuses the login as a server error, no row");

		// a ledger id admits one entry: the account's latest login, unspent, from its address, within the window
		const db::row_set owned = m_player_db.select_rows("characters", {"id"}, {{"account_id", banned}}, 1);
		check(!owned.empty(), "access db: the test account holds a character (the verify creates one)");
		if (owned.empty())
		{
			return check.ok();
		}
		const std::int64_t hero = owned[0].int64(owned.column("id"));
		constexpr std::string_view other_ip = "192.0.2.11";
		const auto entry_of = [&](std::int64_t ledger, std::string_view ip, std::int64_t at, bool required)
		{
			return admit_entry(banned, hero, static_cast<std::uint64_t>(ledger), std::string(ip), test_build, required,
			                   at);
		};
		const login_admission first = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		check(first.ledger_id > 0 && entry_of(first.ledger_id, other_ip, now, true).ledger_refused &&
		          entry_of(first.ledger_id, test_ip, now + ledger_entry_window_seconds + 1, true).ledger_refused,
		      "access db: a login row from another address, or past the entry window, admits no entry");
		const login_admission second = admit_login(banned, banned_pc, std::string(test_ip), test_build, true, now);
		check(second.ledger_id > first.ledger_id && entry_of(first.ledger_id, test_ip, now, true).ledger_refused,
		      "access db: an older login row admits no entry once a newer login is admitted");
		const entry_admission entered = entry_of(second.ledger_id, test_ip, now, true);
		const db::row_set entered_row = row_of(second.ledger_id);
		check(!entered.ledger_refused && entered.refusal == access_refusal::none &&
		          entered.connection_id == second.ledger_id && !entered_row.empty() &&
		          entered_row[0].int64(entered_row.column("character_id")) == hero,
		      "access db: the latest login row admits its entry and takes the character");
		check(entry_of(second.ledger_id, test_ip, now, true).ledger_refused,
		      "access db: a spent login row admits no second entry (a replay)");
		const entry_admission fallback = entry_of(second.ledger_id, test_ip, now, false);
		check(!fallback.ledger_refused && fallback.connection_id > second.ledger_id,
		      "access db: without fingerprints required (Debug) a spent row gives the entry a row of its own");

		// contract 7.2: a ban command and its chat_command_log row are one unit, the row carrying the command's result
		constexpr std::string_view audit_table = "chat_command_log";
		constexpr std::int64_t audit_ok = 0;
		constexpr std::int64_t audit_failed = 8;
		constexpr std::int64_t gm_role = 50;
		constexpr std::int64_t ban_info_command = 21;
		const std::int64_t first_audit_id = m_player_db.max_of(std::string(audit_table), "id") + 1;
		const auto audit_of = [&](std::int64_t id)
		{
			return hb::shared::game::ban_audit{std::string(audit_table),
			                                   {{"id", id},
			                                    {"account_id", other},
			                                    {"role_level", gm_role},
			                                    {"command_id", ban_info_command},
			                                    {"arguments", account_name}},
			                                   "result_code", audit_ok, audit_failed};
		};
		hb::shared::game::ban_command info;
		info.action = hb::shared::game::ban_action::info;
		info.caller = gm;
		info.target = account_name;
		info.by_account = true;
		info.now = now;
		const hb::shared::game::ban_reply info_reply =
			hb::shared::game::run_ban_command(m_player_db, info, audit_of(first_audit_id));
		info.target = "no-such-account-hb0886";
		const hb::shared::game::ban_reply missing_reply =
			hb::shared::game::run_ban_command(m_player_db, info, audit_of(first_audit_id + 1));
		const auto audit_result = [this, audit_table](std::int64_t id) -> std::int64_t
		{
			const db::row_set rows = m_player_db.select_rows(std::string(audit_table), {"result_code"}, {{"id", id}}, 1);
			return rows.empty() ? -1 : rows[0].int64(rows.column("result_code"));
		};
		check(first_audit_id > 0 && info_reply.code == net::chat_command_notice::ok &&
		          audit_result(first_audit_id) == audit_ok &&
		          missing_reply.code == net::chat_command_notice::command_failed &&
		          audit_result(first_audit_id + 1) == audit_failed,
		      "access db: a ban command writes its audit row in its own transaction, with the command's result");
		return check.ok();
	}
#endif

} // namespace hb::server::login
