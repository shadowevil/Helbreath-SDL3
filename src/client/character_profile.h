#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

// HB-0787 phase 1: a per-character client profile, data/profiles/<name>.json in the client data folder. What a
// character remembers on this machine (today its spell slots; layout is meant to join it) lives here. Read with a type-checked, clamped loader, written atomically as authored (tab) JSON.
//
//   { "version": 1, "character_name": "Bob", "spell_slots": [a, b, c] }
//
// One setup per character; a setups list can wrap these keys later by raising the version.
namespace hb::client::character_profile
{

	inline constexpr std::string_view directory_name = "profiles";
	inline constexpr std::string_view file_extension = ".json";
	inline constexpr std::uint32_t current_version = 1;

	inline constexpr std::size_t spell_slot_count = 3;
	using spell_slots = std::array<std::uint16_t, spell_slot_count>;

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

	private:
		void save();

		std::filesystem::path m_path; // empty = memory only, or saves switched off for this session
		std::string m_character_name;
		spell_slots m_slots{};
	};

} // namespace hb::client::character_profile
