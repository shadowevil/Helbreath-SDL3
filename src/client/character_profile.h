#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>

// HB-0787 phase 1: a per-character client profile, data/profiles/<name>.json in the client data folder. What a
// character remembers on this machine (its spell slots and window layout) lives here. Read with a type-checked, clamped loader, written atomically as authored (tab) JSON.
//
//   { "version": 1, "character_name": "Bob", "spell_slots": [a, b, c],
//     "layout": { "windows": { "inventory": { "open": true, "x": 400, "y": 60, "width": 0, "height": 0 } },
//                 "chat_log": { "width": 248, "height": 129 } } }
//
// layout (phase 2) is optional: a file without it simply has no remembered windows.
//
// One setup per character; a setups list can wrap these keys later by raising the version.
namespace hb::client::character_profile
{

	inline constexpr std::string_view directory_name = "profiles";
	inline constexpr std::string_view file_extension = ".json";
	inline constexpr std::uint32_t current_version = 1;

	inline constexpr std::size_t spell_slot_count = 3;
	using spell_slots = std::array<std::uint16_t, spell_slot_count>;

	// One window as the character left it: open or closed, its top-left and (resizable windows only, else 0) its size,
	// logical px.
	struct window_layout
	{
		bool open = false;
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;

		bool operator==(const window_layout&) const = default;
	};

	// The chat block's log size as the grip left it (0 = never set).
	struct chat_log_layout
	{
		int width = 0;
		int height = 0;

		bool operator==(const chat_log_layout&) const = default;
	};

	struct profile_layout
	{
		std::map<std::string, window_layout> windows; // by dialog name
		chat_log_layout chat_log;
	};

	// The file stem for a character name: ASCII letters folded to lower case (a case-insensitive file system treats
	// "Bob" and "bob" as one file, as the server does one character), digits, '-', '_' and '.'. A name that needed
	// any other change (a reserved character or device name such as "con", a trailing dot or space, non-ASCII, empty,
	// over-long) keeps its sanitised form plus "-<8 hex of a hash of the case-folded name>", so two names that sanitise
	// alike never share a file.
	[[nodiscard]] std::string safe_file_stem(std::string_view character_name);

	// Renames an unreadable `file` to <file>.bad, or .bad1, .bad2 ... when that exists: a kept copy is never replaced.
	// Returns the new path; `failure` is set when no move was made.
	std::filesystem::path move_aside_as_bad(const std::filesystem::path& file, std::error_code& failure);

	class profile_store
	{
	public:
		// Opens the profile of `character_name` under `data_directory`. Character id 0 or an empty name keeps the
		// profile in memory only (nothing is read or written). A missing file starts empty and is written at once; a corrupt one is moved
		// to <file>.bad (numbered if one exists) and starts empty; a file of a higher version is read but never overwritten this session.
		void open(const std::filesystem::path& data_directory, std::uint32_t character_id,
		          std::string_view character_name);

		[[nodiscard]] const spell_slots& slots() const noexcept
		{
			return m_slots;
		}
		// Stores the slots and saves the file (when it has one).
		void set_slots(const spell_slots& slots);

		[[nodiscard]] const profile_layout& layout() const noexcept
		{
			return m_layout;
		}
		// Each stores and saves the file only when the value changed (a repeated report costs no write).
		void set_window(std::string_view name, const window_layout& window);
		void set_chat_log(const chat_log_layout& chat_log);

	private:
		void save();

		std::filesystem::path m_path; // empty = memory only, or saves switched off for this session
		std::string m_character_name;
		spell_slots m_slots{};
		profile_layout m_layout;
	};

} // namespace hb::client::character_profile
