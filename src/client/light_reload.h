#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// LIVE LIGHT RELOAD (testing builds, plans/completed/tile_lighting.md 5.6): a loose light_emitters.json at
	// <asset root>/dev/light_emitters.json overrides the archive's copy while it exists. It is polled like the pivot
	// reload; a parse goes into a fresh store that is swapped in only on success, and the in-world screen rescans its
	// tile lights when it sees the store's generation move. Deleting the file goes back to the archive's copy.
	class light_reload
	{
	public:
		// The runtime root the override path derives from, and how to read the archive's own copy.
		void configure(const std::filesystem::path& asset_root,
		               std::function<std::vector<std::uint8_t>()> read_archive_copy);

		// THE reload, now: the override when it exists, else the archive's copy. The reply is the bridge's JSON.
		[[nodiscard]] std::string reload_json();

		// A cheap existence / mtime / size check on its own timer; a change runs the same reload as the bridge.
		void poll();

	private:
		// The FROZEN override file (the light painter writes it), in dev_directory under the runtime root.
		static constexpr std::string_view override_file = "light_emitters.json";
		// Half a second, as the pivot reload: below the "did that do anything?" threshold, and one stat per poll.
		static constexpr std::chrono::milliseconds light_watch_interval{500};

		// What the poll compares; a same-second save is told apart by its size.
		struct stamp
		{
			bool exists = false;
			std::filesystem::file_time_type written{};
			std::uintmax_t size = 0;

			bool operator==(const stamp&) const = default;
		};

		// nlohmann::json::dump's defaults, named, for the one call that passes the error handler after them
		static constexpr int no_indent = -1;
		static constexpr char indent_char = ' ';
		static constexpr bool ensure_ascii_off = false;
		// The reply as text; bytes that are not UTF-8 are replaced, so a reply can never throw.
		[[nodiscard]] static std::string dump_reply(const nlohmann::json& reply);

		[[nodiscard]] stamp read_stamp() const;
		// The override's bytes, or empty when it is missing or unreadable.
		[[nodiscard]] std::vector<std::uint8_t> read_override() const;

		std::filesystem::path m_override_path;
		std::function<std::vector<std::uint8_t>()> m_read_archive_copy;
		std::optional<stamp> m_seen; // empty until the first poll baselines it
		std::chrono::steady_clock::time_point m_next_poll{};
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
