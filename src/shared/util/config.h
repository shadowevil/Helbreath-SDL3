#pragma once

#include "shared/util/claude_testing.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::config
{

	// Every JSON we author indents with one tab per level (user rule 2026-10-22): hand-editable, one style everywhere.
	inline constexpr int json_indent_width = 1;
	inline constexpr char json_indent_char = '\t';

	// Pretty-prints a document in the authored style (tab indent, no blank lines); callers add the final newline.
	// A template so an ordered_json keeps its key order.
	template <typename json_type>
	[[nodiscard]] std::string dump_authored_json(const json_type& document)
	{
		return document.dump(json_indent_width, json_indent_char);
	}

	// the scratch file's suffix: `<file>.tmp`, unless a writer that shares the file with another names its own
	inline constexpr std::string_view default_scratch_suffix = ".tmp";

	// Writes `text` to a scratch file beside `file` (`file` + `scratch_suffix`), then renames it over `file`, so a failed
	// write never leaves a half file; the scratch is removed on failure. False with `error` set. HB-0823: two programs
	// writing one file pass suffixes of their own, so their scratch files never collide.
	[[nodiscard]] bool write_text_atomic(const std::filesystem::path& file, std::string_view text, std::string& error,
	                                     std::string_view scratch_suffix = default_scratch_suffix);

	// A document in the authored style, plus the final newline, written through write_text_atomic.
	template <typename json_type>
	[[nodiscard]] bool write_authored_json_atomic(const std::filesystem::path& file, const json_type& document,
	                                              std::string& error,
	                                              std::string_view scratch_suffix = default_scratch_suffix)
	{
		return write_text_atomic(file, dump_authored_json(document) + '\n', error, scratch_suffix);
	}

	// Loads <app>.json from the working directory (// comments allowed). A missing file writes and returns the
	// defaults; a parse error logs and returns them, leaving the broken file for inspection.
	[[nodiscard]] nlohmann::json load_or_create(const std::filesystem::path& config_file,
	                                            const nlohmann::json& defaults);

	// What a server's process exits with when it refuses its config files at boot (sysexits' EX_CONFIG), so a
	// supervisor can tell "fix the file" from a crash and not restart into it (dev_servers.py).
	inline constexpr int config_refused_exit_code = 78;

	// --- the key table: one row per config key, the source of defaults, checks, comments and the reload diff ---

	// What a key's value must be.
	enum class value_kind : std::uint8_t
	{
		boolean,
		integer,
		number,      // an integer is accepted
		text,
		number_map,  // {term: number}; an override replaces the whole map
		number_list, // a fixed-length array of numbers
		block,       // an object another parser owns (the database block); overrides merge into it
	};

	// What a change to a key does on a running server.
	enum class reload_class : std::uint8_t
	{
		live,     // applied at the next reload
		new_only, // applied at the next reload to things made after it
		restart,  // read once at boot
	};

	// No lower or upper limit on a key.
	inline constexpr double no_bound = 1.0e300;

	struct key_spec
	{
		std::string path; // dotted, from the file's root ("combat.regen.mp.amount_min")
		value_kind kind = value_kind::number;
		nlohmann::json fallback; // the default
		double low = -no_bound;  // inclusive, for a number, a map's values and a list's elements
		double high = no_bound;
		bool low_exclusive = false;
		std::string unit;  // "ms", "tiles"; empty when the description says it
		reload_class reload = reload_class::live;
		std::string new_scope;   // new_only: what "new" names ("new drops")
		std::string description; // one line
		std::size_t list_size = 0;          // number_list: the exact length
		std::vector<std::string> map_terms; // number_map: the keys allowed (empty = any)
		bool in_template = true;            // false keeps a key out of the written file
		bool secret = false;                // a credential: its value is never logged (shown_value)
	};

	// A one-line comment above an object in the written file.
	struct block_note
	{
		std::string path;
		std::string text;
	};

	// One key whose value differs between two documents.
	struct key_change
	{
		const key_spec* spec = nullptr;
		nlohmann::json before;
		nlohmann::json after;
	};

	class key_table
	{
	public:
		key_table(std::vector<key_spec> keys, std::vector<block_note> notes);
		// The tree points into the key list, so a table is built once and never copied.
		key_table(const key_table&) = delete;
		key_table& operator=(const key_table&) = delete;

		[[nodiscard]] const std::vector<key_spec>& keys() const
		{
			return m_keys;
		}
		[[nodiscard]] const key_spec* find(std::string_view path) const;

		// Every key at its default, nested.
		[[nodiscard]] nlohmann::json defaults() const;
		// The defaults as a file: `header` lines first, then each key under a // comment saying what it is, its
		// unit and range, and how it reloads.
		[[nodiscard]] std::string commented_template(std::span<const std::string> header) const;

		// Checks one file's content: a fault per wrong type or out-of-range value, a note per key nothing reads.
		void check(const nlohmann::json& document, std::string_view source, std::vector<std::string>& faults,
		           std::vector<std::string>& unknown) const;
		// Lays `patch` over `base`: objects merge, a table key's value replaces (a block merges).
		void overlay(nlohmann::json& base, const nlohmann::json& patch) const;

		// The table keys whose value differs, in table order.
		[[nodiscard]] std::vector<key_change> diff(const nlohmann::json& before, const nlohmann::json& after) const;

		// The value at a dotted path; nullptr when absent.
		[[nodiscard]] static const nlohmann::json* value_at(const nlohmann::json& document, std::string_view path);
		static void set_value(nlohmann::json& document, std::string_view path, const nlohmann::json& value);
		// A value as a log line may show it: secret_placeholder for a secret key, unset_text for none, else its JSON.
		[[nodiscard]] static std::string shown_value(const key_spec& spec, const nlohmann::json& value);
		static constexpr std::string_view secret_placeholder = "<redacted>";
		static constexpr std::string_view unset_text = "(unset)"; // a key with no value
		// "[live]", "[applies to new only: new drops]", ...: the tag a comment and a diff line end with.
		[[nodiscard]] static std::string reload_tag(const key_spec& spec);

	private:
		struct node
		{
			std::string name;
			std::string path;
			const key_spec* spec = nullptr;
			std::vector<node> children;
		};

		[[nodiscard]] bool is_block_prefix(std::string_view path) const;
		void check_value(const key_spec& spec, const nlohmann::json& value, std::string_view source,
		                 std::vector<std::string>& faults) const;
		void check_object(const nlohmann::json& object, const std::string& prefix, std::string_view source,
		                  std::vector<std::string>& faults, std::vector<std::string>& unknown) const;
		void overlay_object(nlohmann::json& base, const nlohmann::json& patch, const std::string& prefix) const;
		[[nodiscard]] const std::string* note_of(std::string_view path) const;
		[[nodiscard]] static std::string comment_of(const key_spec& spec);
		static void write_node(const node& item, const key_table& table, int depth, bool last, std::string& out);

		static constexpr char path_separator = '.';

		std::vector<key_spec> m_keys;
		std::vector<block_note> m_notes;
		node m_root; // the keys as the file nests them, in table order
	};

	// --- the layered load: defaults, then each file in order, checked whole ---

	// One load of a server's config files. `faults` empty means the document is safe to use.
	struct candidate
	{
		nlohmann::json document;          // defaults overlaid by every file read
		std::uint64_t content_hash = 0;   // of the files' bytes: an unchanged save reloads nothing
		std::vector<std::string> faults;  // any one refuses the whole candidate
		std::vector<std::string> unknown; // keys nothing reads, named with their file
		std::vector<std::string> files;   // the files that were read, in order
	};

	// Reads `files` in order over the table's defaults. The first is the base file and must exist; a later one
	// (a local override) is skipped when missing. Never writes, never falls back to defaults on a fault.
	[[nodiscard]] candidate load_candidate(const key_table& table, std::span<const std::filesystem::path> files);

	// Writes the commented defaults to `file`. False when the write failed (logged).
	bool write_template(const key_table& table, const std::filesystem::path& file,
	                    std::span<const std::string> header);

	// The boot load both servers share: writes the commented template when the base file is missing, then loads
	// base + local override. nullopt after logging every fault (and the first to stderr): the server must not start.
	[[nodiscard]] std::optional<candidate> load_at_boot(const key_table& table, const std::filesystem::path& base,
	                                                    const std::filesystem::path& local,
	                                                    std::span<const std::string> header);

	// One line per key the override changes over the base document, a secret key's values redacted.
	[[nodiscard]] std::vector<std::string> override_lines(const key_table& table, const nlohmann::json& base_document,
	                                                      const nlohmann::json& merged_document,
	                                                      std::string_view override_name);

	// "worldserver.json" -> "worldserver.local.json": the untracked override beside a base file.
	[[nodiscard]] std::filesystem::path local_override_of(const std::filesystem::path& base);

	// --- the change watch: file stamps, with a debounce ---

	// Says when a set of files has changed and then held still for one poll, so a half-written save is not read.
	class file_watch
	{
	public:
		explicit file_watch(std::vector<std::filesystem::path> files);

		// True once per change: the stamp differs from the last one acted on and equals the previous poll's.
		[[nodiscard]] bool poll();

	private:
		struct stamp
		{
			bool exists = false;
			std::int64_t write_ticks = 0;
			std::uintmax_t size = 0;

			[[nodiscard]] bool operator==(const stamp&) const = default;
		};

		[[nodiscard]] std::vector<stamp> read_stamps() const;

		std::vector<std::filesystem::path> m_files;
		std::vector<stamp> m_acted;   // what the last reload (or the boot) saw
		std::vector<stamp> m_pending; // a changed stamp waiting to hold for one more poll
		bool m_has_pending = false;
	};

#ifdef DEF_CLAUDE_TESTING
	// The table machinery on a small table of its own: types, ranges, unknown keys, layering, comments, the watch.
	// Writes and removes its files in `scratch_dir`.
	[[nodiscard]] bool self_test_key_table(const std::filesystem::path& scratch_dir);
#endif

} // namespace hb::shared::config
