#pragma once

#include "atomic_file_writer.h"

#include "shared/game/statistics.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/unix_time.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// THE PLAYER STATISTICS (HB-0794, plan player_statistics.md): per character, what it did - lifetime totals, the session in
// progress and its last few closed sessions - in one file, <assets>/data/statistics/players/<character_id>.json. The
// tick only counts (one array or hash increment per tap); a writer thread owns the files and the lifetime totals,
// and every write is one atomic whole-file rewrite, so lifetime and session never disagree after a crash. For the
// owner's Statistics tab the tick keeps the lifetime read at entry plus what it handed over, and never reads a file.

namespace hb::server
{

	// The ids live in shared/game/statistics.h (the client labels them); the server names them unqualified.
	using statistic = hb::shared::game::statistic;
	using statistic_table = hb::shared::game::statistic_table;
	using hb::shared::game::statistic_slots;
	using hb::shared::game::statistic_table_slots;

	// What the tick counts: stats by id, tables by id then key.
	struct statistics_tally
	{
		std::array<std::uint64_t, statistic_slots> stats{};
		std::array<std::unordered_map<std::uint32_t, std::uint64_t>, statistic_table_slots> tables{};
	};

	// The file's counters, sorted, keeping ids this build does not know.
	struct statistics_totals
	{
		std::map<std::uint32_t, std::uint64_t> stats;
		std::map<std::uint32_t, std::map<std::uint32_t, std::uint64_t>> tables;

		void add(const statistics_tally& tally);
		void add(const statistics_totals& totals);
		[[nodiscard]] std::uint64_t stat(statistic id) const;
		[[nodiscard]] std::uint64_t row(statistic_table table, std::uint32_t key) const;
	};

	// One session block; ended_at is 0 while it runs. Times are Unix seconds.
	struct statistics_session
	{
		std::uint64_t session_id = 0;
		std::int64_t started_at = 0;
		std::int64_t last_flush_at = 0;
		std::int64_t ended_at = 0;
		statistics_totals counters;
	};

	// One character's file.
	struct statistics_document
	{
		std::int64_t character_id = 0;
		// hb_player characters.created_at, 0 until known: a file whose value differs belongs to an earlier character
		// with the same id (a DEV database reset) and is moved aside rather than continued.
		std::int64_t character_created_at = 0;
		std::int64_t updated_at = 0;
		statistics_totals lifetime;
		std::optional<statistics_session> session; // the session in progress; null offline
		std::vector<statistics_session> recent_sessions; // closed, newest first
	};

	// worldserver.json "statistics": the one source of the statistics defaults.
	struct statistics_tuning
	{
		double flush_seconds = 60.0; // how often an online character's statistics file is rewritten
		int sessions_kept = 5;       // closed sessions each file keeps, newest first
		double push_seconds = 10.0;  // HB-0794: how often an open Statistics tab is refreshed, when anything moved

		[[nodiscard]] bool operator==(const statistics_tuning&) const = default;
	};

	// An instant on both clocks: the wall clock stamps the file, the steady clock measures time played.
	struct statistics_time
	{
		hb::shared::util::unix_millis wall{};
		std::chrono::steady_clock::time_point steady{};

		[[nodiscard]] static statistics_time now()
		{
			return {hb::shared::util::now_unix_millis(), std::chrono::steady_clock::now()};
		}
	};

	// What a character's statistics stand at for its owner (statistics_snapshot): the file's totals plus every change
	// since, handed to the writer or not.
	struct statistics_view
	{
		statistics_totals session;
		statistics_totals lifetime;
		std::uint64_t revision = 0; // moves with every count (play time excepted); equal means nothing changed
	};

	enum class statistics_view_state : std::uint8_t
	{
		offline, // no session open: nothing counted
		loading, // the session runs, but the writer has not read the lifetime from the file yet
		ready,   // the view is filled
	};

	class player_statistics_store
	{
	public:
		static constexpr int format_version = 1;
		// Under the assets root, as holiday_schedule's data folder.
		static constexpr std::string_view data_directory = "data";
		static constexpr std::string_view statistics_directory = "statistics";
		static constexpr std::string_view players_directory = "players";
		static constexpr std::string_view file_extension = ".json";
		// <id>.broken.json, then <id>.broken1.json ...: a file that would not parse, or an earlier character's.
		static constexpr std::string_view broken_suffix = ".broken";
		static constexpr int broken_names_max = 1000; // past it the move fails and the character's file is left alone
		// The scratch suffix hb::shared::config::write_text_atomic gives a file while it is written (config.cpp holds
		// the same literal); the sweep removes a gone character's leftover one.
		static constexpr std::string_view scratch_suffix = ".tmp";
		static constexpr std::string_view writer_label = "statistics";

		player_statistics_store() = default;

		// The folder (created on the writer); nothing is counted before it is opened.
		void open(const std::filesystem::path& directory);
		[[nodiscard]] bool is_open() const { return m_open; }
		[[nodiscard]] static std::filesystem::path directory_under(const std::filesystem::path& assets_dir);
		[[nodiscard]] std::filesystem::path file_of(std::int64_t character_id) const;
		// The boot sweep, on the writer, from every stored character (id -> created_at): a gone character's files are
		// deleted, one path each. An empty set while statistics files exist is taken as a bad read: nothing is deleted.
		void sweep(std::unordered_map<std::int64_t, std::int64_t> existing);

		// --- the tick ---
		// World entry: the session starts and its id is returned; the file is read on the writer, and a session a
		// crash left open is closed there first.
		std::uint64_t begin(std::int64_t character_id, std::int64_t map_id, const statistics_time& now);
		// The one counting entry point (a script API can sit on it later); an offline character counts nothing.
		void add(std::int64_t character_id, statistic stat, std::uint64_t amount = 1);
		void add(std::int64_t character_id, statistic_table table, std::int64_t key, std::uint64_t amount = 1);
		// A warp onto another map: the time so far goes to the old map.
		void map_changed(std::int64_t character_id, std::int64_t map_id, const statistics_time& now);
		// The periodic flush, when `flush_seconds` of the monotonic clock have passed.
		void step(double now_seconds, double flush_seconds, const statistics_time& now);
		// Every live character's changes to the writer now.
		void flush_all(const statistics_time& now);
		// Logout or disconnect of the session `session_id` (another session's id ends nothing): the session moves
		// into recent_sessions in one rewrite.
		void end(std::int64_t character_id, std::uint64_t session_id, const statistics_time& now);
		void end_all(const statistics_time& now);
		void set_sessions_kept(int kept) { m_sessions_kept = kept; }
		// Blocks until the writer has landed every file.
		void drain() { m_writer.drain(); }

		// --- the owner's view (HB-0794), on the tick; no file is touched ---
		// Takes the lifetimes the writer read at world entry into their live sessions. Any caller may (a view does).
		void take_loaded();
		// Takes the waiting reads, then true when any reached a live session since the last call, whoever took it:
		// the flush pass's cue to send the owed snapshots that were waiting for a read.
		[[nodiscard]] bool take_landed();
		// The character's statistics now, play time accrued first; `out` is filled only when ready.
		[[nodiscard]] statistics_view_state view(std::int64_t character_id, const statistics_time& now,
		                                         statistics_view& out);
		// The wire block of `totals`: known ids only, zero values omitted, each table's highest rows up to the cap.
		[[nodiscard]] static hb::shared::net::statistics_block wire_block_of(const statistics_totals& totals);
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] bool is_live(std::int64_t character_id) const { return m_live.contains(character_id); }
#endif

		// --- the file format (any thread) ---
		[[nodiscard]] static std::string serialize(const statistics_document& document);
		// nullopt for anything but a well-formed format-1 file.
		[[nodiscard]] static std::optional<statistics_document> parse(std::string_view text);
		// Moves `closed` to the front of recent_sessions unless its id is already there (a replayed close), then
		// drops the oldest past `kept`; true when it moved.
		static bool close_into_recent(statistics_document& document, const statistics_session& closed, int kept);

	private:
		// One online character on the tick: only what the writer has not been handed yet.
		struct live_statistics
		{
			std::uint64_t session_id = 0;
			std::int64_t started_at = 0;
			statistics_tally unflushed;
			std::int64_t map_id = 0;
			std::chrono::steady_clock::time_point accrued_until{}; // play time is counted up to here
			bool dirty = false;
			// HB-0794: the view's sources. Everything handed to the writer this session (the session block, less the
			// unflushed part), the lifetime the writer read at entry (nullopt until it lands), and a change counter.
			statistics_totals handed_over;
			std::optional<statistics_totals> lifetime_at_entry;
			std::uint64_t revision = 0;
		};
		// A lifetime the writer read for a world entry, on its way to the tick (m_loaded).
		struct loaded_lifetime
		{
			std::int64_t character_id = 0;
			std::uint64_t session_id = 0;
			statistics_totals lifetime;
		};
		// What a read of a character's file found.
		enum class file_read : std::uint8_t
		{
			missing,    // no file: a fresh statistics
			loaded,     // read and parsed
			replaced,   // broken or an earlier character's: moved aside, a fresh statistics
			unreadable, // could not be read or moved aside: counted in memory, never written
		};

		// Whole seconds since accrued_until go to seconds_played and the current map; the remainder carries.
		static void accrue(live_statistics& live, std::chrono::steady_clock::time_point now);
		static void tally_add(live_statistics& live, statistic stat, std::uint64_t amount);
		void hand_over(std::int64_t character_id, live_statistics& live, const statistics_time& now, bool closing);

		// --- the writer thread only ---
		// Reads the file, closes a crash's leftover session, and posts the lifetime to the tick for `session_id`.
		void load_on_writer(std::int64_t character_id, int kept, std::uint64_t session_id);
		[[nodiscard]] file_read read_on_writer(std::int64_t character_id, statistics_document& document);
		[[nodiscard]] bool move_aside_on_writer(const std::filesystem::path& file, std::int64_t character_id);
		statistics_document& document_on_writer(std::int64_t character_id, int kept, std::uint64_t session_id);
		void write_on_writer(const statistics_document& document);
		void sweep_on_writer(const std::unordered_map<std::int64_t, std::int64_t>& existing);

		std::filesystem::path m_directory;
		bool m_open = false;
		int m_sessions_kept = statistics_tuning{}.sessions_kept;
		double m_last_flush_seconds = -1.0; // < 0: the clock starts at the first step
		std::uint64_t m_last_session_id = 0;
		std::unordered_map<std::int64_t, live_statistics> m_live;
		// Touched by writer jobs alone: the online characters' files as the writer holds them, the characters whose
		// file could not be read this session (never written), and every stored character's created_at from the sweep.
		std::unordered_map<std::int64_t, statistics_document> m_documents;
		std::unordered_set<std::int64_t> m_read_only;
		std::unordered_map<std::int64_t, std::int64_t> m_created_at;
		// The one hand-off writer -> tick: loaded lifetimes, under the mutex; the flag lets the tick skip the lock.
		std::mutex m_loaded_mutex;
		std::vector<loaded_lifetime> m_loaded;
		std::atomic<bool> m_loaded_waiting{false};
		bool m_landed_unasked = false; // the tick's: a read reached a live session since take_landed last asked
		atomic_file_writer m_writer{std::string(writer_label)}; // last: stopped first, after the state it reads
	};

} // namespace hb::server
