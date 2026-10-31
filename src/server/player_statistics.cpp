#include "player_statistics.h"

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <utility>

namespace hb::server
{

	namespace
	{

		using ordered_json = nlohmann::ordered_json;

		[[nodiscard]] std::int64_t unix_seconds_of(hb::shared::util::unix_millis at)
		{
			return std::chrono::floor<std::chrono::seconds>(at).time_since_epoch().count();
		}

		[[nodiscard]] ordered_json pairs_of(const std::map<std::uint32_t, std::uint64_t>& rows)
		{
			ordered_json out = ordered_json::array();
			for (const auto& [key, value] : rows)
			{
				out.push_back(ordered_json::array({key, value}));
			}
			return out;
		}

		// "stats" and "tables" into `out`, the shape lifetime and every session share.
		void put_counters(ordered_json& out, const statistics_totals& counters)
		{
			out["stats"] = pairs_of(counters.stats);
			ordered_json tables = ordered_json::array();
			for (const auto& [table, rows] : counters.tables)
			{
				tables.push_back(ordered_json::array({table, pairs_of(rows)}));
			}
			out["tables"] = std::move(tables);
		}

		[[nodiscard]] ordered_json session_json(const statistics_session& session)
		{
			ordered_json out = ordered_json::object();
			out["session_id"] = session.session_id;
			out["started_at"] = session.started_at;
			out["last_flush_at"] = session.last_flush_at;
			if (session.ended_at != 0)
			{
				out["ended_at"] = session.ended_at;
			}
			put_counters(out, session.counters);
			return out;
		}

		[[nodiscard]] bool read_u64(const nlohmann::json& value, std::uint64_t& out)
		{
			if (value.is_number_unsigned())
			{
				out = value.get<std::uint64_t>();
				return true;
			}
			if (value.is_number_integer() && value.get<std::int64_t>() >= 0)
			{
				out = static_cast<std::uint64_t>(value.get<std::int64_t>());
				return true;
			}
			return false;
		}

		[[nodiscard]] bool read_i64(const nlohmann::json& object, std::string_view key, std::int64_t& out)
		{
			const auto found = object.find(key);
			if (found == object.end() || !found->is_number_integer())
			{
				return false;
			}
			out = found->get<std::int64_t>();
			return true;
		}

		// [[key, value]...] with keys that fit a u32.
		[[nodiscard]] bool read_pairs(const nlohmann::json& rows, std::map<std::uint32_t, std::uint64_t>& out)
		{
			if (!rows.is_array())
			{
				return false;
			}
			for (const nlohmann::json& row : rows)
			{
				std::uint64_t key = 0;
				std::uint64_t value = 0;
				if (!row.is_array() || row.size() != 2 || !read_u64(row[0], key) || !read_u64(row[1], value) ||
				    key > std::numeric_limits<std::uint32_t>::max())
				{
					return false;
				}
				out[static_cast<std::uint32_t>(key)] += value;
			}
			return true;
		}

		[[nodiscard]] bool read_counters(const nlohmann::json& object, statistics_totals& out)
		{
			const auto stats = object.find("stats");
			const auto tables = object.find("tables");
			if (stats == object.end() || tables == object.end() || !read_pairs(*stats, out.stats) || !tables->is_array())
			{
				return false;
			}
			for (const nlohmann::json& table : *tables)
			{
				std::uint64_t id = 0;
				if (!table.is_array() || table.size() != 2 || !read_u64(table[0], id) ||
				    id > std::numeric_limits<std::uint32_t>::max() ||
				    !read_pairs(table[1], out.tables[static_cast<std::uint32_t>(id)]))
				{
					return false;
				}
			}
			return true;
		}

		[[nodiscard]] std::optional<statistics_session> read_session(const nlohmann::json& object)
		{
			statistics_session session;
			std::int64_t id = 0;
			if (!object.is_object() || !read_i64(object, "session_id", id) || id <= 0 ||
			    !read_i64(object, "started_at", session.started_at) ||
			    !read_i64(object, "last_flush_at", session.last_flush_at) || !read_counters(object, session.counters))
			{
				return std::nullopt;
			}
			session.session_id = static_cast<std::uint64_t>(id);
			if (object.contains("ended_at") && !read_i64(object, "ended_at", session.ended_at))
			{
				return std::nullopt;
			}
			return session;
		}

		// "<digits>" then one of the file's own suffixes: the character id, or nullopt for any other name.
		[[nodiscard]] std::optional<std::int64_t> character_of_file_name(std::string_view name)
		{
			std::int64_t id = 0;
			const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), id);
			if (error != std::errc{} || id <= 0)
			{
				return std::nullopt;
			}
			std::string_view rest(end, static_cast<std::size_t>(name.data() + name.size() - end));
			const std::string json = std::string(player_statistics_store::file_extension);
			const std::string scratch = json + std::string(player_statistics_store::scratch_suffix);
			if (rest == json || rest == scratch)
			{
				return id;
			}
			// <id>.broken.json or <id>.broken<n>.json
			if (!rest.starts_with(player_statistics_store::broken_suffix) || !rest.ends_with(json))
			{
				return std::nullopt;
			}
			rest.remove_prefix(player_statistics_store::broken_suffix.size());
			rest.remove_suffix(json.size());
			const bool numbered = std::ranges::all_of(rest, [](char c) { return c >= '0' && c <= '9'; });
			return numbered ? std::optional<std::int64_t>(id) : std::nullopt;
		}

		// <id>.broken.json for 0, <id>.broken<n>.json after.
		[[nodiscard]] std::string broken_name(std::int64_t character_id, int number)
		{
			return std::to_string(character_id) + std::string(player_statistics_store::broken_suffix) +
			       (number == 0 ? std::string() : std::to_string(number)) +
			       std::string(player_statistics_store::file_extension);
		}

	} // namespace

	// --- the counters ---

	void statistics_totals::add(const statistics_tally& tally)
	{
		for (std::size_t id = 0; id < tally.stats.size(); ++id)
		{
			if (tally.stats[id] != 0)
			{
				stats[static_cast<std::uint32_t>(id)] += tally.stats[id];
			}
		}
		for (std::size_t table = 0; table < tally.tables.size(); ++table)
		{
			for (const auto& [key, value] : tally.tables[table])
			{
				if (value != 0)
				{
					tables[static_cast<std::uint32_t>(table)][key] += value;
				}
			}
		}
	}

	void statistics_totals::add(const statistics_totals& totals)
	{
		for (const auto& [id, value] : totals.stats)
		{
			stats[id] += value;
		}
		for (const auto& [table, rows] : totals.tables)
		{
			std::map<std::uint32_t, std::uint64_t>& into = tables[table];
			for (const auto& [key, value] : rows)
			{
				into[key] += value;
			}
		}
	}

	std::uint64_t statistics_totals::stat(statistic id) const
	{
		const auto found = stats.find(static_cast<std::uint32_t>(id));
		return found != stats.end() ? found->second : 0;
	}

	std::uint64_t statistics_totals::row(statistic_table table, std::uint32_t key) const
	{
		const auto found = tables.find(static_cast<std::uint32_t>(table));
		if (found == tables.end())
		{
			return 0;
		}
		const auto value = found->second.find(key);
		return value != found->second.end() ? value->second : 0;
	}

	// --- the file format ---

	std::string player_statistics_store::serialize(const statistics_document& document)
	{
		ordered_json out = ordered_json::object();
		out["format"] = format_version;
		out["character_id"] = document.character_id;
		out["character_created_at"] = document.character_created_at;
		out["updated_at"] = document.updated_at;
		ordered_json lifetime = ordered_json::object();
		put_counters(lifetime, document.lifetime);
		out["lifetime"] = std::move(lifetime);
		out["session"] = document.session.has_value() ? session_json(*document.session) : ordered_json(nullptr);
		ordered_json recent = ordered_json::array();
		for (const statistics_session& closed : document.recent_sessions)
		{
			recent.push_back(session_json(closed));
		}
		out["recent_sessions"] = std::move(recent);
		return hb::shared::config::dump_authored_json(out) + "\n";
	}

	std::optional<statistics_document> player_statistics_store::parse(std::string_view text)
	{
		const nlohmann::json in = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
		std::int64_t format = 0;
		statistics_document document;
		if (in.is_discarded() || !in.is_object() || !read_i64(in, "format", format) || format != format_version ||
		    !read_i64(in, "character_id", document.character_id) || !read_i64(in, "updated_at", document.updated_at))
		{
			return std::nullopt;
		}
		// Absent in a file written before the identity check: 0, unknown, stamped at the next write.
		if (in.contains("character_created_at") &&
		    !read_i64(in, "character_created_at", document.character_created_at))
		{
			return std::nullopt;
		}
		const auto lifetime = in.find("lifetime");
		const auto session = in.find("session");
		const auto recent = in.find("recent_sessions");
		if (lifetime == in.end() || !lifetime->is_object() || !read_counters(*lifetime, document.lifetime) ||
		    session == in.end() || recent == in.end() || !recent->is_array())
		{
			return std::nullopt;
		}
		if (!session->is_null())
		{
			document.session = read_session(*session);
			if (!document.session.has_value())
			{
				return std::nullopt;
			}
		}
		for (const nlohmann::json& closed : *recent)
		{
			std::optional<statistics_session> read = read_session(closed);
			if (!read.has_value())
			{
				return std::nullopt;
			}
			document.recent_sessions.push_back(std::move(*read));
		}
		return document;
	}

	bool player_statistics_store::close_into_recent(statistics_document& document, const statistics_session& closed, int kept)
	{
		const bool already = std::ranges::any_of(document.recent_sessions, [&closed](const statistics_session& session)
		                                         { return session.session_id == closed.session_id; });
		if (already)
		{
			return false; // a replayed close: that session is in the list
		}
		document.recent_sessions.insert(document.recent_sessions.begin(), closed);
		const std::size_t cap = static_cast<std::size_t>(std::max(0, kept));
		if (document.recent_sessions.size() > cap)
		{
			document.recent_sessions.resize(cap);
		}
		return true;
	}

	// --- the folder ---

	std::filesystem::path player_statistics_store::directory_under(const std::filesystem::path& assets_dir)
	{
		return assets_dir / data_directory / statistics_directory / players_directory;
	}

	std::filesystem::path player_statistics_store::file_of(std::int64_t character_id) const
	{
		return m_directory / (std::to_string(character_id) + std::string(file_extension));
	}

	void player_statistics_store::open(const std::filesystem::path& directory)
	{
		m_directory = directory;
		m_open = true;
		m_writer.post(
			[directory]
			{
				std::error_code code;
				std::filesystem::create_directories(directory, code);
				if (code)
				{
					log::error("statistics: cannot create {} ({}) - no player statistics is kept", directory.string(),
					           code.message());
				}
			});
	}

	void player_statistics_store::sweep(std::unordered_map<std::int64_t, std::int64_t> existing)
	{
		if (!m_open)
		{
			return;
		}
		m_writer.post([this, existing = std::move(existing)] { sweep_on_writer(existing); });
	}

	void player_statistics_store::sweep_on_writer(const std::unordered_map<std::int64_t, std::int64_t>& existing)
	{
		std::error_code code;
		std::vector<std::filesystem::path> orphans;
		std::size_t statistics_files = 0;
		for (const std::filesystem::directory_entry& item : std::filesystem::directory_iterator(m_directory, code))
		{
			const std::optional<std::int64_t> id = character_of_file_name(item.path().filename().string());
			if (!id.has_value() || !item.is_regular_file(code))
			{
				continue;
			}
			++statistics_files;
			if (!existing.contains(*id))
			{
				orphans.push_back(item.path());
			}
		}
		if (code)
		{
			log::warning("statistics: could not list {} ({}) - the boot sweep is skipped", m_directory.string(),
			             code.message());
			return;
		}
		// No characters at all beside statistics files reads as a bad read, never as "delete them all".
		if (existing.empty() && statistics_files != 0)
		{
			log::warning("statistics: the characters read found none, yet {} statistics file(s) exist - the boot sweep is "
			             "skipped and every file stays",
			             statistics_files);
			return;
		}
		m_created_at = existing; // each later load checks its file against its character's
		std::size_t removed = 0;
		for (const std::filesystem::path& orphan : orphans)
		{
			removed += m_writer.remove_now(orphan) ? 1 : 0;
		}
		if (removed != 0)
		{
			log::info("statistics: removed {} file(s) of characters that no longer exist", removed);
		}
	}

	// --- the tick ---

	std::uint64_t player_statistics_store::begin(std::int64_t character_id, std::int64_t map_id, const statistics_time& now)
	{
		if (!m_open)
		{
			return 0;
		}
		if (const auto live = m_live.find(character_id); live != m_live.end())
		{
			end(character_id, live->second.session_id, now); // never two sessions for one character
		}
		// Unique and rising: the start in ms, nudged past the last one handed out.
		const std::uint64_t now_ms =
			static_cast<std::uint64_t>(std::max<std::int64_t>(0, now.wall.time_since_epoch().count()));
		m_last_session_id = std::max(now_ms, m_last_session_id + 1);
		live_statistics& live = m_live[character_id];
		live.session_id = m_last_session_id;
		live.started_at = unix_seconds_of(now.wall);
		live.map_id = map_id;
		live.accrued_until = now.steady;
		live.dirty = true;
		tally_add(live, statistic::sessions, 1);
		const int kept = m_sessions_kept;
		const std::uint64_t session_id = live.session_id;
		m_writer.post([this, character_id, kept, session_id] { load_on_writer(character_id, kept, session_id); });
		return session_id;
	}

	void player_statistics_store::tally_add(live_statistics& live, statistic stat, std::uint64_t amount)
	{
		live.unflushed.stats[static_cast<std::size_t>(stat)] += amount;
		live.dirty = true;
		++live.revision;
	}

	void player_statistics_store::add(std::int64_t character_id, statistic stat, std::uint64_t amount)
	{
		if (amount == 0)
		{
			return;
		}
		const auto found = m_live.find(character_id);
		if (found != m_live.end())
		{
			tally_add(found->second, stat, amount);
		}
	}

	void player_statistics_store::add(std::int64_t character_id, statistic_table table, std::int64_t key,
	                              std::uint64_t amount)
	{
		if (amount == 0 || key < 0 || key > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
		{
			return;
		}
		const auto found = m_live.find(character_id);
		if (found == m_live.end())
		{
			return;
		}
		found->second.unflushed.tables[static_cast<std::size_t>(table)][static_cast<std::uint32_t>(key)] += amount;
		found->second.dirty = true;
		++found->second.revision;
	}

	void player_statistics_store::accrue(live_statistics& live, std::chrono::steady_clock::time_point now)
	{
		if (now <= live.accrued_until)
		{
			return;
		}
		const std::int64_t whole = std::chrono::duration_cast<std::chrono::seconds>(now - live.accrued_until).count();
		if (whole <= 0)
		{
			return;
		}
		const std::uint64_t seconds = static_cast<std::uint64_t>(whole);
		// Not through tally_add: play time alone never moves the revision (the client ticks its time tile itself).
		live.unflushed.stats[static_cast<std::size_t>(statistic::seconds_played)] += seconds;
		live.dirty = true;
		if (live.map_id >= 0 && live.map_id <= static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
		{
			const std::size_t table = static_cast<std::size_t>(statistic_table::seconds_on_map);
			live.unflushed.tables[table][static_cast<std::uint32_t>(live.map_id)] += seconds;
		}
		live.accrued_until += std::chrono::seconds(whole);
	}

	void player_statistics_store::map_changed(std::int64_t character_id, std::int64_t map_id, const statistics_time& now)
	{
		const auto found = m_live.find(character_id);
		if (found == m_live.end() || found->second.map_id == map_id)
		{
			return;
		}
		accrue(found->second, now.steady);
		found->second.map_id = map_id;
		tally_add(found->second, statistic::map_changes, 1);
	}

	void player_statistics_store::hand_over(std::int64_t character_id, live_statistics& live, const statistics_time& now,
	                                    bool closing)
	{
		accrue(live, now.steady);
		const std::int64_t at = unix_seconds_of(now.wall);
		statistics_tally delta = std::move(live.unflushed);
		live.unflushed = statistics_tally{};
		live.dirty = false;
		live.handed_over.add(delta); // the view keeps seeing it while the writer folds it in
		const int kept = m_sessions_kept;
		const std::uint64_t session_id = live.session_id;
		const std::int64_t started_at = live.started_at;
		m_writer.post(
			[this, character_id, kept, closing, at, session_id, started_at, delta = std::move(delta)]
			{
				statistics_document& document = document_on_writer(character_id, kept, session_id);
				// The writer folds the delta into lifetime and the session alike, in the same rewrite.
				if (!document.session.has_value() || document.session->session_id != session_id)
				{
					document.session = statistics_session{.session_id = session_id, .started_at = started_at};
				}
				document.lifetime.add(delta);
				document.session->counters.add(delta);
				document.session->last_flush_at = at;
				document.updated_at = at;
				if (closing)
				{
					statistics_session closed = std::move(*document.session);
					closed.ended_at = at;
					document.session.reset();
					static_cast<void>(close_into_recent(document, closed, kept));
				}
				write_on_writer(document);
				if (closing)
				{
					m_documents.erase(character_id);
					m_read_only.erase(character_id);
				}
			});
	}

	void player_statistics_store::step(double now_seconds, double flush_seconds, const statistics_time& now)
	{
		if (!m_open)
		{
			return;
		}
		if (m_last_flush_seconds < 0.0)
		{
			m_last_flush_seconds = now_seconds;
			return;
		}
		if (now_seconds - m_last_flush_seconds < flush_seconds)
		{
			return;
		}
		m_last_flush_seconds = now_seconds;
		flush_all(now);
	}

	void player_statistics_store::flush_all(const statistics_time& now)
	{
		for (auto& [character_id, live] : m_live)
		{
			accrue(live, now.steady);
			if (live.dirty)
			{
				hand_over(character_id, live, now, false);
			}
		}
	}

	void player_statistics_store::end(std::int64_t character_id, std::uint64_t session_id, const statistics_time& now)
	{
		const auto found = m_live.find(character_id);
		if (found == m_live.end())
		{
			return;
		}
		if (found->second.session_id != session_id)
		{
			log::warning("statistics: character {} left with session {}, but session {} is the live one - it stays open",
			             character_id, session_id, found->second.session_id);
			return;
		}
		hand_over(character_id, found->second, now, true);
		m_live.erase(found);
	}

	void player_statistics_store::end_all(const statistics_time& now)
	{
		for (auto& [character_id, live] : m_live)
		{
			hand_over(character_id, live, now, true);
		}
		m_live.clear();
	}

	// --- the owner's view ---

	bool player_statistics_store::take_landed()
	{
		take_loaded();
		const bool landed = m_landed_unasked;
		m_landed_unasked = false;
		return landed;
	}

	void player_statistics_store::take_loaded()
	{
		if (!m_loaded_waiting.load(std::memory_order_acquire))
		{
			return;
		}
		std::vector<loaded_lifetime> landed;
		{
			const std::lock_guard lock(m_loaded_mutex);
			landed.swap(m_loaded);
			m_loaded_waiting.store(false, std::memory_order_relaxed);
		}
		for (loaded_lifetime& loaded : landed)
		{
			// A session that ended, or a later one of the same character, takes nothing from an older read.
			const auto found = m_live.find(loaded.character_id);
			if (found == m_live.end() || found->second.session_id != loaded.session_id ||
			    found->second.lifetime_at_entry.has_value())
			{
				continue;
			}
			found->second.lifetime_at_entry = std::move(loaded.lifetime);
			++found->second.revision;
			m_landed_unasked = true;
		}
	}

	statistics_view_state player_statistics_store::view(std::int64_t character_id, const statistics_time& now,
	                                                    statistics_view& out)
	{
		take_loaded(); // take_landed still reports what this took to the flush pass
		const auto found = m_live.find(character_id);
		if (found == m_live.end())
		{
			return statistics_view_state::offline;
		}
		live_statistics& live = found->second;
		accrue(live, now.steady);
		if (!live.lifetime_at_entry.has_value())
		{
			return statistics_view_state::loading;
		}
		// The file's session block is exactly what was handed over; lifetime is the read plus all of this session.
		out.session = live.handed_over;
		out.session.add(live.unflushed);
		out.lifetime = *live.lifetime_at_entry;
		out.lifetime.add(out.session);
		out.revision = live.revision;
		return statistics_view_state::ready;
	}

	hb::shared::net::statistics_block player_statistics_store::wire_block_of(const statistics_totals& totals)
	{
		namespace net = hb::shared::net;
		net::statistics_block block;
		for (const auto& [id, value] : totals.stats)
		{
			// An id this build does not know (kept in the file) has no label and no place on the wire.
			if (value != 0 && id != 0 && id < statistic_slots)
			{
				block.stats.push_back({.id = static_cast<std::uint8_t>(id), .value = value});
			}
		}
		const auto higher = [](const net::statistics_row& left, const net::statistics_row& right)
		{ return left.value != right.value ? left.value > right.value : left.key < right.key; };
		for (const auto& [table, rows] : totals.tables)
		{
			if (table == 0 || table >= statistic_table_slots)
			{
				continue;
			}
			net::statistics_table_entry entry{.table_id = static_cast<std::uint8_t>(table)};
			for (const auto& [key, value] : rows)
			{
				if (value != 0)
				{
					entry.rows.push_back({.key = key, .value = value});
				}
			}
			if (entry.rows.size() > net::max_statistics_rows_per_table)
			{
				// The highest values stay; ties go to the lower key, then the rows go back into key order.
				const auto cut = entry.rows.begin() + static_cast<std::ptrdiff_t>(net::max_statistics_rows_per_table);
				std::ranges::nth_element(entry.rows, cut, higher);
				entry.rows.erase(cut, entry.rows.end());
				std::ranges::sort(entry.rows, {}, &net::statistics_row::key);
			}
			if (!entry.rows.empty())
			{
				block.tables.push_back(std::move(entry));
			}
		}
		return block;
	}

	// --- the writer thread ---

	bool player_statistics_store::move_aside_on_writer(const std::filesystem::path& file, std::int64_t character_id)
	{
		// Never over an earlier broken file: the first free name of .broken, .broken1, .broken2 ...
		for (int number = 0; number < broken_names_max; ++number)
		{
			const std::filesystem::path aside = m_directory / broken_name(character_id, number);
			std::error_code code;
			const bool taken = std::filesystem::exists(aside, code);
			if (code)
			{
				return false;
			}
			if (taken)
			{
				continue;
			}
			std::filesystem::rename(file, aside, code);
			if (code)
			{
				log::warning("statistics: could not move {} aside to {} ({})", file.filename().string(),
				             aside.filename().string(), code.message());
				return false;
			}
			log::warning("statistics: {} moved aside to {}", file.filename().string(), aside.filename().string());
			return true;
		}
		return false;
	}

	player_statistics_store::file_read player_statistics_store::read_on_writer(std::int64_t character_id,
	                                                                   statistics_document& document)
	{
		const std::filesystem::path file = file_of(character_id);
		std::error_code code;
		const bool exists = std::filesystem::exists(file, code);
		if (code)
		{
			return file_read::unreadable;
		}
		if (!exists)
		{
			return file_read::missing;
		}
		const std::uintmax_t size = std::filesystem::file_size(file, code);
		if (code)
		{
			return file_read::unreadable;
		}
		std::string bytes(static_cast<std::size_t>(size), '\0');
		{
			// Closed before any move aside: Windows will not rename a file that is still open.
			std::ifstream in(file, std::ios::binary);
			in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
			if (!in || static_cast<std::uintmax_t>(in.gcount()) != size)
			{
				return file_read::unreadable;
			}
		}
		std::optional<statistics_document> read = parse(bytes);
		const auto known = m_created_at.find(character_id);
		const bool earlier_character = read.has_value() && known != m_created_at.end() &&
		                               read->character_created_at != 0 && read->character_created_at != known->second;
		if (read.has_value() && read->character_id == character_id && !earlier_character)
		{
			document = std::move(*read);
			return file_read::loaded;
		}
		log::error("statistics: {} {} - it is moved aside and character {} starts a fresh statistics", file.string(),
		           earlier_character ? "belongs to an earlier character with this id" : "is not a statistics file",
		           character_id);
		return move_aside_on_writer(file, character_id) ? file_read::replaced : file_read::unreadable;
	}

	void player_statistics_store::load_on_writer(std::int64_t character_id, int kept, std::uint64_t session_id)
	{
		statistics_document document;
		document.character_id = character_id;
		if (read_on_writer(character_id, document) == file_read::unreadable)
		{
			// Counted in memory this session, never written: a later write must not replace what could not be read.
			m_read_only.insert(character_id);
			log::error("statistics: the file of character {} could not be read - this session is counted but not saved",
			           character_id);
		}
		if (const auto known = m_created_at.find(character_id); known != m_created_at.end())
		{
			document.character_created_at = known->second;
		}
		// A session a crash left open closes as of its last flush, which its counters and lifetime both reflect.
		if (document.session.has_value())
		{
			statistics_session closed = std::move(*document.session);
			closed.ended_at = closed.last_flush_at;
			document.session.reset();
			const std::uint64_t closed_id = closed.session_id;
			static_cast<void>(close_into_recent(document, closed, kept));
			write_on_writer(document);
			log::info("statistics: character {} had session {} still open (a crash) - closed as of its last flush",
			          character_id, closed_id);
		}
		// The lifetime as read (empty when unreadable or replaced): the tick adds this session's changes to it.
		{
			const std::lock_guard lock(m_loaded_mutex);
			m_loaded.push_back({.character_id = character_id, .session_id = session_id, .lifetime = document.lifetime});
			m_loaded_waiting.store(true, std::memory_order_release);
		}
		m_documents[character_id] = std::move(document);
	}

	statistics_document& player_statistics_store::document_on_writer(std::int64_t character_id, int kept,
	                                                                  std::uint64_t session_id)
	{
		if (!m_documents.contains(character_id))
		{
			load_on_writer(character_id, kept, session_id); // only if its load never ran: begin always queues one first
		}
		return m_documents[character_id];
	}

	void player_statistics_store::write_on_writer(const statistics_document& document)
	{
		if (m_read_only.contains(document.character_id))
		{
			return;
		}
		static_cast<void>(m_writer.replace_now(file_of(document.character_id), serialize(document)));
	}

} // namespace hb::server
