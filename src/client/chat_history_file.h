#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <string>
#include <vector>

// The chat history on disk (HB-0561): one JSON-lines file per character, client-side, under the asset root. Lines
// older than the retention window are dropped on load and on save. Nothing here throws: a missing or corrupt file
// loads as far as it parses, and a failed save reports false.
namespace hb::client::chat_history_file
{

	// the retention window: 3 days (user ruling, 2026-10-15)
	inline constexpr std::int64_t retention_seconds = 3LL * 24 * 60 * 60;

	// Bounds on what a load will read, so a huge or hostile file costs a fixed amount: the tail of the file, short
	// lines, a capped count.
	inline constexpr std::uintmax_t max_file_bytes = 4u * 1024u * 1024u;
	inline constexpr std::size_t max_line_bytes = 8u * 1024u;
	inline constexpr std::size_t max_loaded_entries = 5000;

	// which channel a stored line belongs to (the dialog's filter chips)
	enum class line_channel : std::uint8_t
	{
		say,
		faction,
		system,
	};
	inline constexpr std::size_t line_channel_count = 3;

	// One stored line: the fields needed to rebuild it, never its layout.
	struct entry
	{
		std::int64_t arrived_at = 0; // wall clock, unix seconds
		line_channel channel = line_channel::faction;
		std::string speaker_name;
		std::uint8_t side = 0; // game::faction as sent
		std::string text;
		bool own = false;
		bool gm = false;
	};

	// seconds since the unix epoch on the local system clock
	[[nodiscard]] std::int64_t now_seconds();

	// "HH:MM" on the local clock (UTC when the machine has no time-zone database); a line caches it once
	[[nodiscard]] std::string clock_text(std::int64_t unix_seconds);

	// <root>/chat_history/character_<name>.jsonl. Every byte but [a-z0-9] is written as _XX (so two names never share
	// a file, on a case-blind disk too) and the fixed prefix keeps a name from being a Windows device name.
	[[nodiscard]] std::filesystem::path path_for(const std::filesystem::path& root, std::string_view character);

	// every parseable line younger than the window, oldest first; bad lines are skipped
	[[nodiscard]] std::vector<entry> load(const std::filesystem::path& file, std::int64_t now);

	// writes the entries younger than the window (temp file, then rename); false = nothing was written. The caller
	// reports a failure once, not on every retry.
	[[nodiscard]] bool save(const std::filesystem::path& file, const std::vector<entry>& entries, std::int64_t now);

} // namespace hb::client::chat_history_file
