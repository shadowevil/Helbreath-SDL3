#pragma once

#include "server/scripts/script_strings.h"

#include "shared/util/claude_testing.h"
#include "shared/util/config.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// THE SCRIPT SETTINGS FILES (HB-0395, plan creature_scripting sect. 5): bin/server/scripts/<stem>.json, one per
// registered script, read with comments allowed. A missing file is written from the script's code defaults; each
// file is polled on the config reload's cadence and applied all or nothing - its tunables through the entry's
// read_settings, its `localization` block into the script strings table. A top-level key that is neither one of the
// script's settings nor `localization` is warned about once per read, naming the script, and ignored.
//
// A bad file AT BOOT is set aside as <stem>.json.bad (one per script, overwritten), warned about once, and the script
// runs on its code defaults from a fresh default file; the server keeps starting. A file that goes bad WHILE
// RUNNING disables the script with one line naming it and the fault; the file stays, and the next good save
// applies and re-enables it.

namespace hb::server::scripts
{

	class script_entry;

	class script_settings_files
	{
	public:
		// The world config reload's cadence: a save is acted on once it has held still for one poll (2 to 4 s).
		static constexpr double poll_interval_seconds = 2.0;
		// The scripts folder, inside the server's assets folder (beside worldserver.json by default).
		static constexpr std::string_view directory_name = "scripts";
		static constexpr std::string_view settings_extension = ".json";
		static constexpr std::string_view bad_extension = ".bad";
		static constexpr std::string_view localization_key = "localization";

		// What one poll did.
		struct poll_result
		{
			std::size_t applied = 0;          // files whose new content was applied
			bool creature_filters_moved = false; // an applied file belongs to a script with a creature filter
		};

		explicit script_settings_files(script_strings& strings) : m_strings(strings) {}

		// What the boot read does with a missing or bad file. in_memory (the offline demo, HB-0568) writes nothing:
		// the folder is not created, nothing is set aside, and the script runs on its code defaults.
		enum class missing_file_mode : std::uint8_t
		{
			write_default,
			in_memory,
		};
		// The boot read: every entry's file in `directory` (created when missing) written, set aside or applied.
		void open(const std::filesystem::path& directory, std::span<script_entry* const> entries,
		          missing_file_mode mode = missing_file_mode::write_default);
		[[nodiscard]] bool is_open() const { return m_open; }
		[[nodiscard]] const std::filesystem::path& directory() const { return m_directory; }
		// The live read: each changed, settled file applied or refused.
		[[nodiscard]] poll_result poll();

		// A settings document's `localization` block (absent = empty): an object of locales, each an object of
		// string keys to string texts. False with `fault` set on anything else.
		[[nodiscard]] static bool parse_localization(const nlohmann::json& document, localization_block& block,
		                                             std::string& fault);
		// The file a missing settings file is written as: a comment naming the script, then its code defaults.
		[[nodiscard]] static std::string default_file_text(const script_entry& entry);
		// The document's top-level keys the entry does not read, `localization` aside, in the document's order.
		[[nodiscard]] static std::vector<std::string> unknown_keys(const nlohmann::json& document,
		                                                           const script_entry& entry);
		[[nodiscard]] static std::filesystem::path file_of(const std::filesystem::path& directory,
		                                                   const script_entry& entry);

	private:
		struct watched
		{
			script_entry* entry = nullptr;
			std::filesystem::path file;
			hb::shared::config::file_watch watch;
			std::uint64_t content_hash = 0;
		};

		// Parses `bytes` and applies them to the entry and its strings, all or nothing.
		[[nodiscard]] bool apply(script_entry& entry, const std::string& bytes, std::string& fault);
		// The boot path for one entry: the file's hash once it is settled.
		[[nodiscard]] std::uint64_t open_one(script_entry& entry, const std::filesystem::path& file);
		// Writes the default file; false when the write failed (logged).
		static bool write_default(const script_entry& entry, const std::filesystem::path& file);

		script_strings& m_strings;
		std::filesystem::path m_directory;
		std::vector<watched> m_files;
		bool m_open = false;
		missing_file_mode m_missing_mode = missing_file_mode::write_default;
	};

#ifdef DEF_CLAUDE_TESTING
	// The settings, strings, text and state layers on files in `scratch_dir` (script_settings_self_test.cpp).
	[[nodiscard]] bool self_test_script_files(const std::filesystem::path& scratch_dir);
#endif

} // namespace hb::server::scripts
