#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/game/tile_flags.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0753 / HB-0754: the client-side tile overrides, a DEF_CLAUDE_TESTING authoring tool. The user fixes teleport
// pads (remove, add, move, change a destination) and blocked tiles (add / remove a block) here; the client then
// shows, hovers and paths by the overrides while the server stays untouched. The file data/tile_overrides.local.json
// is what the PM turns into migrations by hand, then clears. Every op carries map name AND id.
namespace hb::client
{

	// the loose authoring file beside the client archives; never inside one
	inline constexpr std::string_view tile_overrides_directory = "data";
	inline constexpr std::string_view tile_overrides_local_file = "tile_overrides.local.json";

	// Where a teleport leads. x and y of spawn_coord = the destination map's spawn point.
	struct teleport_destination
	{
		std::string map_name;
		std::uint32_t map_id = 0;
		int x = hb::shared::net::debug_teleport_spawn_coord;
		int y = hb::shared::net::debug_teleport_spawn_coord;

		[[nodiscard]] bool to_spawn() const
		{
			return x == hb::shared::net::debug_teleport_spawn_coord || y == hb::shared::net::debug_teleport_spawn_coord;
		}
	};

	struct teleport_override_op
	{
		enum class kind : std::uint8_t
		{
			remove, // a real teleport tile the client ignores
			add,    // a tile the client treats as a teleport (on a real teleport tile: its destination is replaced)
		};

		kind what = kind::remove;
		std::string map_name;
		std::uint32_t map_id = 0;
		int x = 0;
		int y = 0;
		std::optional<teleport_destination> dest; // always set for an add; a remove carries the destination it had, if known
	};

	// One blocked-tile edit of the client's grid: add = the tile reads blocked, remove = a map-blocked tile reads open.
	struct blocked_override_op
	{
		enum class kind : std::uint8_t
		{
			remove,
			add,
		};

		kind what = kind::add;
		std::string map_name;
		std::uint32_t map_id = 0;
		int x = 0;
		int y = 0;
	};

	// One server-owned tile-flag edit (HB-0757): add = the tile reads flagged, remove = a server-flagged tile reads clear.
	struct flag_override_op
	{
		enum class kind : std::uint8_t
		{
			remove,
			add,
		};

		kind what = kind::add;
		std::string map_name;
		std::uint32_t map_id = 0;
		int x = 0;
		int y = 0;
		hb::shared::game::tile_flag flag = hb::shared::game::tile_flag::no_damage;
	};

	// Why a tile is blocked now, from the client's grid: the terrain bit (map bit with the overrides laid on) and a
	// placed object's footprint.
	struct tile_block_report
	{
		bool terrain_blocked = false;
		bool object_blocked = false;
		bool forced_on = false;  // an add override is in force: it set the terrain bit
		bool forced_off = false; // a remove override is in force: it cleared the terrain bit
	};

	// A tile's server-owned flags as the client grid now reads them, and as the server alone gives them (HB-0757).
	struct tile_flag_report
	{
		bool no_damage = false;
		bool farm = false;
		bool server_no_damage = false;
		bool server_farm = false;
	};

	class tile_overrides
	{
	public:
		// Reads the file (a missing file is an empty set). A file that exists but does not parse, or holds an entry the
		// editor did not write, is kept untouched: save() then refuses, so the file is never destroyed.
		void load(const std::filesystem::path& file);
		// Writes the file (scratch beside it, then rename). False with `error` set on failure.
		[[nodiscard]] bool save(std::string& error) const;

		[[nodiscard]] bool empty() const { return m_ops.empty() && m_blocked.empty() && m_flags.empty(); }
		[[nodiscard]] std::size_t count() const { return m_ops.size() + m_blocked.size() + m_flags.size(); }
		[[nodiscard]] const std::vector<teleport_override_op>& ops() const { return m_ops; }
		[[nodiscard]] const std::vector<blocked_override_op>& blocked_ops() const { return m_blocked; }
		[[nodiscard]] const std::vector<flag_override_op>& flag_ops() const { return m_flags; }

		[[nodiscard]] bool is_removed(std::string_view map_name, int x, int y) const;
		[[nodiscard]] const teleport_override_op* added_at(std::string_view map_name, int x, int y) const;
		[[nodiscard]] std::vector<const teleport_override_op*> added_on(std::string_view map_name) const;

		// Removing an override-added tile drops that add; a tile the server has is also recorded as removed.
		void record_remove(std::string_view map_name, std::uint32_t map_id, int x, int y,
		                   std::optional<teleport_destination> known_dest, bool on_server);
		// An add on a tile that already has one is updated in place (a changed destination keeps its place).
		void record_add(std::string_view map_name, std::uint32_t map_id, int x, int y, teleport_destination dest);

		[[nodiscard]] const blocked_override_op* block_added_at(std::string_view map_name, int x, int y) const;
		[[nodiscard]] const blocked_override_op* block_removed_at(std::string_view map_name, int x, int y) const;
		// `opened_in_force`: a remove override is in force on the tile. Then blocking just drops that remove; otherwise
		// any stale remove goes and the add is recorded.
		void record_block(std::string_view map_name, std::uint32_t map_id, int x, int y, bool opened_in_force);
		// `blocked_in_force`: an add override is in force. Then unblocking just drops that add; otherwise any stale add
		// goes and the map's block is recorded as removed.
		void record_unblock(std::string_view map_name, std::uint32_t map_id, int x, int y, bool blocked_in_force);

		// The edit that makes the tile's `flag` read `want_on`, given whether the server has it (`server_has`): any
		// earlier edit of that tile and flag goes; an op is recorded only when the wish differs from the server.
		void record_flag(std::string_view map_name, std::uint32_t map_id, int x, int y, hb::shared::game::tile_flag flag,
		                 bool want_on, bool server_has);

		void clear()
		{
			m_ops.clear();
			m_blocked.clear();
			m_flags.clear();
		}

	private:
		std::filesystem::path m_file;
		bool m_load_failed = false;
		std::vector<teleport_override_op> m_ops;
		std::vector<blocked_override_op> m_blocked;
		std::vector<flag_override_op> m_flags;
	};

	// The server's answer to debug_teleport_query for the map the player stands on.
	struct teleport_table
	{
		bool received = false;
		std::uint32_t map_id = 0;
		std::vector<hb::shared::net::debug_teleport_row> rows;
		std::vector<hb::shared::net::debug_map_entry> maps;

		[[nodiscard]] const hb::shared::net::debug_map_entry* find_map(std::uint32_t id) const;
		[[nodiscard]] const hb::shared::net::debug_map_entry* find_map(std::string_view name) const;
		[[nodiscard]] bool has_row_at(int x, int y) const;
	};

	// One teleport of the current map as the client now sees it (the server's rows with the overrides laid on).
	struct effective_teleport
	{
		int x = 0;
		int y = 0;
		std::uint32_t dest_map_id = 0;
		int dest_x = 0;
		int dest_y = 0;
	};

	[[nodiscard]] std::vector<effective_teleport> effective_teleports(const teleport_table& table,
	                                                                  const tile_overrides& overrides,
	                                                                  std::string_view map_name);

} // namespace hb::client

#endif
