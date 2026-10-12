#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// THE SCRIPT STRINGS TABLE (HB-0395, plan creature_scripting sect. 2b): every text a script shows a client, by id.
// A key from a script's settings `localization` block gets its id once per (script, key), and raw text a script
// sets instead of a key gets one the first time it is seen; an id is never reused for the server's lifetime, so a
// reload can never point a line already on screen at other text. Clients receive it as the script_strings cache
// resource, one blob per locale; the wire carries only ids.

namespace hb::server::scripts
{

	// A settings file's `localization` block: locale -> key -> text.
	using localization_block = std::map<std::string, std::map<std::string, std::string>>;

	class script_strings
	{
	public:
		// What one script may intern as raw text (user condition, 2026-10-07): a script building text per event would
		// otherwise spend ids forever. Past it the call is dropped, with one warning per script. Keys never count.
		static constexpr std::size_t raw_cap_per_script = 256;
		// The wire's "no line"; real ids start above it.
		static constexpr std::uint16_t no_string = 0;
		// The most ids a u16 can name.
		static constexpr std::size_t max_strings = 0xffff;

		// A script's localization as its settings now hold it: every key in any locale gets its id. Marks the table
		// dirty when a new id was assigned or any text moved.
		void set_localization(const std::string& stem, localization_block block);
		// The id a script's call names: its key when the script's block holds that key in any locale, else the text
		// interned raw. nullopt: the script is past its raw cap, or the table is full (each logged once).
		[[nodiscard]] std::optional<std::uint16_t> resolve(const std::string& stem, std::string_view key_or_text);
		// A key's id, without assigning one.
		[[nodiscard]] std::optional<std::uint16_t> key_id(const std::string& stem, const std::string& key) const;

		// One id's text for a locale: the locale's text, the key itself when the locale has none, or the raw text.
		[[nodiscard]] std::string text_of(std::uint16_t id, const std::string& locale) const;
		// The script_strings cache blob for one locale: every id, sorted.
		[[nodiscard]] std::vector<std::uint8_t> blob(const std::string& locale) const;
		[[nodiscard]] std::size_t size() const { return m_entries.size(); }

		// --- publishing: an id is safe on the wire once the blob that holds it was pushed ---
		// Ids were assigned or text moved since the last publish.
		[[nodiscard]] bool dirty() const { return m_dirty; }
		[[nodiscard]] bool published(std::uint16_t id) const { return id != no_string && id <= m_published_through; }
		// Every id assigned so far is now in the clients' cache.
		void mark_published();

	private:
		struct entry
		{
			std::string stem; // the script that named it (raw text: the first that interned it)
			std::string text; // the key, or the raw text itself
			bool raw = false;
		};

		// The next id for `item`, or nullopt when the table is full.
		[[nodiscard]] std::optional<std::uint16_t> assign(entry item);
		[[nodiscard]] bool block_holds(const std::string& stem, std::string_view key) const;

		std::vector<entry> m_entries; // id - 1
		std::map<std::pair<std::string, std::string>, std::uint16_t> m_key_ids;
		std::unordered_map<std::string, std::uint16_t> m_raw_ids;
		std::unordered_map<std::string, std::size_t> m_raw_counts; // per script stem
		std::unordered_set<std::string> m_raw_cap_reported;
		std::unordered_map<std::string, localization_block> m_blocks; // per script stem
		std::uint16_t m_published_through = 0;
		bool m_dirty = false;
		bool m_full_reported = false;
	};

} // namespace hb::server::scripts
