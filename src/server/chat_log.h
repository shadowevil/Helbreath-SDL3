#pragma once

#include "shared/game/entity.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace hb::server
{

	// The chat moderation log (.claude/design/plans/completed/chat_system.md, phase 8).
	//
	// A 90-day record of every line a player TRIED to say, accepted or refused, written by the world
	// server to disk as JSONL - one JSON object per line, one file per UTC day, at
	// <directory>/chat-YYYY-MM-DD.jsonl. It is a MODERATION ARTEFACT and nothing else: the game never
	// reads it back, no packet carries it, and no query path exists. The client-side chat history
	// dialog is a separate, deferred feature that merely happens to hold the same text.
	//
	// A log file rather than a table, deliberately: nothing here is served at runtime, joined against
	// game state, or transactional, and there is exactly one writer - so a table would buy nothing and
	// would put chat inserts in contention with position and inventory saves for SQLite's single
	// writer. Retention becomes deleting a file rather than a mass DELETE plus a VACUUM that rewrites
	// the database under a lock.
	//
	// This is deliberately NOT routed through hb::log. That logger is for DIAGNOSTICS, and its level
	// filter and console wiring must never be able to silently drop a moderation record - nor should
	// chat ever flood worldserver.log. Alongside a CLI's primary data output this is the one sanctioned
	// exception to the all-output-through-hb::log rule. hb::log is still used for messages ABOUT this
	// writer (a failed open, a rotation, a dropped buffer), which are diagnostics.
	//
	// Cost model: writes are buffered and flushed on a ~1s timer or after a line threshold, whichever
	// comes first, and on shutdown. There is never an fsync on the chat path - losing a second of chat
	// to a crash is acceptable, stalling a game tick on a disk write is not.

	// --- tunable defaults (every one of these is overridable from worldserver.json) -------------

	// How long a day's file is kept before the retention sweep deletes it. THE PRIVACY CONTROL, and so
	// a config value rather than a constant: an operator must be able to move it without a rebuild.
	// A value of zero or less disables the sweep entirely (files are kept forever).
	inline constexpr int chat_log_default_retention_days = 90;
	// Where the day files live, relative to the server's working directory (bin/server). Covered by
	// .gitignore's bin/**/logs/ rule.
	inline constexpr std::string_view chat_log_default_directory = "logs/chat";

	// --- fixed costs (not config: these are implementation limits, not policy) -------------------

	// The buffered lines are pushed to the OS this often at the latest.
	inline constexpr double chat_log_flush_interval_seconds = 1.0;
	// ...or as soon as this many lines are waiting, whichever comes first.
	inline constexpr std::size_t chat_log_flush_line_threshold = 64;
	// A hard ceiling on the pending buffer. Only reachable when the file cannot be opened at all; past
	// it the buffer is dropped (with one warning) rather than growing without bound.
	inline constexpr std::size_t chat_log_max_buffer_bytes = 4u * 1024u * 1024u;
	// The most RAW text bytes one record may carry. Accepted text is capped far below this by the
	// protocol, but a REJECTED line is whatever a modified client sent, so the record is truncated
	// rather than allowed to be arbitrarily large.
	inline constexpr std::size_t chat_log_max_text_bytes = 512;
	// A finished day file larger than this is left uncompressed - the compressor works on a whole-file
	// buffer, so this bounds its peak memory.
	inline constexpr std::size_t chat_log_max_compress_bytes = 256u * 1024u * 1024u;

	// Why a line was refused. accepted is the non-rejection value; every other value lands in the
	// record's "reason" field verbatim (the strings are the moderation contract - never rename one
	// without saying so, whatever reads these files keys off them).
	enum class chat_reject_reason : std::uint8_t
	{
		accepted = 0,
		rate_limited,
		too_long,
		not_printable,
		empty,
		traveler_faction,
		bad_channel,
		// A dead player speaks on NEITHER channel (.claude/design/plans/completed/chat_system.md). Appended rather than
		// slotted beside traveler_faction so no existing value renumbers - the numbers never reach the
		// file (the strings do), but a stable enum is cheaper than checking that every time.
		dead,
	};

	struct chat_log_config
	{
		bool enabled = true;                                     // the disable switch
		std::string directory{chat_log_default_directory};
		int retention_days = chat_log_default_retention_days;    // <= 0 keeps every file forever
		bool compress_rotated = true;                            // gzip a day file the moment it is retired
	};

	// Parses the "chat_log" block of worldserver.json. Missing keys keep the defaults above; never
	// throws (a malformed block yields pure defaults).
	[[nodiscard]] chat_log_config parse_chat_log_config(const nlohmann::json& block);

	// One line's worth of record. Filled at the chat call site, which is the only place that has all of
	// it to hand - the account id above all, because bans are per account and a character name is the
	// thing a bad actor changes.
	struct chat_log_entry
	{
		std::int64_t account_id = 0;
		std::int64_t character_id = 0;
		std::string character; // the character's name, RAW
		hb::shared::game::faction side = hb::shared::game::faction::traveler;
		// The channel byte exactly as it came off the wire, so an unknown value (the bad_channel
		// rejection) is recorded as "unknown" rather than silently reading as say.
		std::uint8_t channel = 0;
		std::string map; // internal map name
		int x = 0;
		int y = 0;
		std::string text;                                        // RAW, shortcodes unresolved
		chat_reject_reason reason = chat_reject_reason::accepted; // accepted == the line went out
		int recipients = 0;                                      // players it reached; 0 when rejected
	};

	class chat_log
	{
	public:
		// Creates the directory, retires (gzips) any day file left behind by an earlier run, and runs
		// the retention sweep once. A failure here disables writing rather than throwing - a moderation
		// log must never be able to stop the world server from booting.
		explicit chat_log(const chat_log_config& config);
		chat_log(const chat_log&) = delete;
		chat_log& operator=(const chat_log&) = delete;
		~chat_log();

		// Records one line. Cheap: it formats into the pending buffer and returns. Never throws, never
		// blocks on the disk, and its failure is never visible to the caller - a line that cannot be
		// logged is still delivered to the players.
		void write(const chat_log_entry& entry);

		// Drives the flush timer and the UTC-midnight roll. now_seconds is the runtime's monotonic
		// clock. Call it every tick; it does real work about once a second.
		void update(double now_seconds);

		// Pushes the pending buffer to the OS (a stream flush, never an fsync).
		void flush();

		[[nodiscard]] bool enabled() const { return m_config.enabled; }

	private:
		// Opens (creating or appending to) the file for a "YYYY-MM-DD" day. The existing file is NEVER
		// parsed - a truncated final line from a crash is left exactly as it is, and appending simply
		// continues after it. Returns false when the file cannot be opened.
		bool open_day(const std::string& day);
		// Flushes and closes the open stream without retiring it (shutdown: the day is not over).
		void close_stream();
		// Closes the open day and hands it to the compressor, then sweeps retention. This is the
		// UTC-midnight roll.
		void retire_day();
		// Deletes day files older than the retention window. No-op when retention_days <= 0.
		void sweep_retention();
		// Compresses the listed finished day files on the worker thread (one job at a time), deleting
		// each source only once its .gz is written. A failure leaves the plain file untouched.
		void start_compression(std::vector<std::filesystem::path> finished);
		void join_worker();

		chat_log_config m_config;
		std::filesystem::path m_directory;
		std::ofstream m_file;
		std::string m_open_day;   // the day the open stream belongs to ("" = nothing open)
		std::string m_buffer_day; // the day the pending buffer belongs to
		std::string m_buffer;
		std::size_t m_pending_lines = 0;
		double m_last_flush_seconds = 0.0;
		bool m_open_failure_logged = false; // one warning per failure run, not one per line
		std::thread m_worker;               // compresses retired day files off the game loop
	};

} // namespace hb::server
