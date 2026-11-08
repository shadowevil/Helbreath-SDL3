#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The chat history on disk (HB-0561, HB-0614): a write-only record for the player to look back on. Each session (a
// character entering the world) appends to its own new JSON-lines file under the asset root; the game never reads one
// back. Files not touched for the retention window are deleted when a session starts. Nothing here throws: a failed
// write reports false.
namespace hb::client::chat_history_file
{

	// the retention window: 3 days (user ruling, 2026-10-15)
	inline constexpr std::int64_t retention_seconds = 3LL * 24 * 60 * 60;

	// which channel a stored line belongs to (the dialog's filter chips)
	enum class line_channel : std::uint8_t
	{
		say,
		faction,
		system,
		whisper, // HB-0562: a private line to or from one character
	};
	inline constexpr std::size_t line_channel_count = 4;

	// One stored line: the fields needed to write it, never its layout.
	struct entry
	{
		std::int64_t arrived_at = 0; // wall clock, unix seconds
		line_channel channel = line_channel::faction;
		std::string speaker_name; // a whisper's correspondent
		std::uint8_t side = 0; // game::faction as sent
		std::string text;
		bool own = false; // a whisper: the echo of one we sent
		bool gm = false;
	};

	// seconds since the unix epoch on the local system clock
	[[nodiscard]] std::int64_t now_seconds();

	// "HH:MM" on the local clock (UTC when the machine has no time-zone database); a line caches it once
	[[nodiscard]] std::string clock_text(std::int64_t unix_seconds);
	// "YYYY-MM-DD HH:MM" on the same local clock (HB-0886: a ban's end)
	[[nodiscard]] std::string date_time_text(std::int64_t unix_seconds);

	// <root>/chat_history/character_<name>_<YYYYMMDD-HHMMSS>.jsonl, the stamp being the session start in UTC (no
	// daylight-saving repeat); an existing file of that name gets a _2, _3 ... suffix so two sessions never share one.
	// Every name byte but [a-z0-9] is written as _XX (so two names never share a file, on a case-blind disk too) and
	// the fixed prefix keeps a name from being a Windows device name.
	[[nodiscard]] std::filesystem::path session_path(const std::filesystem::path& root, std::string_view character,
	                                                 std::int64_t session_start);

	// appends the entries to the session file, one line each, in a single write; false = nothing was written (a
	// partial write is cut back to the earlier size). The caller reports a failure once, not on every retry.
	[[nodiscard]] bool append(const std::filesystem::path& file, const std::vector<entry>& entries);

	// deletes the history files (character_*.jsonl and the old saver's character_*.jsonl.tmp inside chat_history/,
	// nothing else) whose last write is older than the retention window; returns how many went
	std::size_t sweep_expired(const std::filesystem::path& root, std::int64_t now);

} // namespace hb::client::chat_history_file
