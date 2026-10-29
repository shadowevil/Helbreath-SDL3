#pragma once

#include "asset_archives.h"
#include "entity_hitmask.h"
#include "minimap_cache.h"
#include "portrait.h"
#include "renderer.h"
#include "spell_player.h"
#include "sprite_collection.h"
#include "status_overlays.h"
#include "tile_sheet_cache.h"
#include "grass_tiles.h"
#include "water_tiles.h"

#include "shared/game/entity_registry.h"
#include "shared/game/map_repository.h"
#include "shared/util/log.h"

#include <chrono>
#include <filesystem>
#include <optional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// the grass table read is a one-off: say so only when it costs a visible hitch
	inline constexpr double grass_table_report_ms = 50.0;

	// Where a map's .map file sits under the runtime asset root.
	inline constexpr std::string_view map_data_directory = "data";
	inline constexpr std::string_view map_directory = "maps";

	// The in-world night light textures, baked on the first night frame of the session.
	struct light_bakes
	{
		std::unique_ptr<texture> soft_glow;    // the radial falloff: lamp fields, the focus light, halos
		std::unique_ptr<texture> channel_glow; // the strip a path emitter's ribbon is drawn with
		std::vector<std::unique_ptr<texture>> beam_ladder;       // the beam plateau, quantised
		std::map<int, std::unique_ptr<texture>> cone_glows;      // projection cone masks by shape key
	};

	// Session-lived world state every in_game_screen shares: built once, kept across map entries and screen
	// changes, so entering the world does not rebuild it.
	struct world_assets
	{
		// the main tile sheet group every map's atlas is packed from
		static constexpr std::string_view tile_group = "sprites/tiles";

		world_assets(const asset_archives& archives, const hb::shared::game::entity_registry& registry)
			: tiles(archives, tile_group), minimaps(archives), hitmask(archives, registry)
		{
		}

		// Indexes every data/maps/*.map by the name in its header (the file names never matter). A duplicate name throws.
		void scan_maps(const std::filesystem::path& asset_root)
		{
			maps.scan(asset_root / map_data_directory / map_directory);
		}

		// The file of the map whose header carries `internal_name`; nullopt (logged) if no scanned map has it.
		[[nodiscard]] std::optional<std::filesystem::path> map_path(std::string_view internal_name, bool report = true) const
		{
			if (const std::filesystem::path* found = maps.path_of(internal_name))
			{
				return *found;
			}
			if (report)
			{
				hb::log::warning("no map file carries the name '{}'", internal_name);
			}
			return std::nullopt;
		}

		// Reads data/water_tiles.json once per session (the loading screen asks; a map load is the fallback). A bad
		// table stays bad and is logged once, by the reader.
		void ensure_water_table(const asset_archives& from)
		{
			if (water_table_read)
			{
				return;
			}
			water_table_read = true;
			static_cast<void>(water_table.load(from.read_data(water_tiles::data_entry)));
		}

		// Reads data/grass_tiles.json once per session; reports its cost only when it is a visible hitch.
		void ensure_grass_table(const asset_archives& from)
		{
			if (grass_table_read)
			{
				return;
			}
			grass_table_read = true;
			const auto start = std::chrono::steady_clock::now();
			static_cast<void>(grass_table.load(from.read_data(grass_tiles::data_entry)));
			const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			if (spent >= grass_table_report_ms)
			{
				hb::log::info("grass: tile table read {:.1f} ms", spent);
			}
		}

		world_assets(const world_assets&) = delete;
		world_assets& operator=(const world_assets&) = delete;

		hb::shared::game::map_repository maps;           // map files by header name (scan_maps)
		tile_sheet_cache tiles;                           // decoded tile sheets, and the pool that decodes them
		minimap_cache minimaps;                           // per-map minimap pyramids on the GPU
		entity_hitmask hitmask;                           // body silhouettes for cursor picks, per kind
		portrait_compositor portrait;                     // the HUD head portrait's doll sheets
		spell_player::catalog spells;                     // data/spells.json, parsed once
		status_overlays statuses;                         // data/statuses.json
		bool statuses_loaded = false;                     // attempted once, whatever the outcome
		sprite_collection status_icon_sheet{"status_icons"}; // the status row's icon sheet
		sprite_collection mastery_icon_sheet{"mastery_icons"}; // the Skills and Mastery window's icons
		bool mastery_icons_tried = false; // attempted once, whatever the outcome
		light_bakes lights;
		water_tiles water_table;                          // which tiles show water (data/water_tiles.json)
		bool water_table_read = false;                    // attempted once, whatever the outcome
		grass_tiles grass_table;                          // which tiles grow grass and the look (data/grass_tiles.json)
		bool grass_table_read = false;                    // attempted once, whatever the outcome
	};

} // namespace hb::client
