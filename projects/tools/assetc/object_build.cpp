#include "object_build.h"

#include "shared/game/object_registry.h"
#include "shared/game/pak.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace hb::tools::assetc
{

namespace
{

// One sprite band from the original load order: pak sprite i is reachable at registry slot
// (base + i), so the sprite index within the pak = id - base (same arithmetic the floor path
// uses in map_convert.cpp). This is the COMPLETE map sprite load order from the original
// (Game.cpp MakeTileSpr calls, 3482-3532), restricted to the object paks - a superset of the
// floor tile_bands that adds the tree/object/building paks the floor layer leaves to the object
// layer. No active shadow exclusion is needed: the baked-shadow sprites (TreeShadows at base 150,
// and the objects2 sprite 4 / objects6 sprites 1,3 slots) were a separate draw pass in the
// original and are never placed as an object_id, so no map sidecar references them and they never
// reach the registry (verified). structures1's two loaded slots (51, 55) are FLOOR tiles handled
// by map_convert, not objects. Bands may overlap (objects5 230-238 then objects6 238-241); the
// LAST band covering an id wins, mirroring the original's load-order overwrite.
struct sprite_band
{
	std::uint16_t base;
	std::uint16_t count;
	const char* pak;
};
constexpr sprite_band object_bands[] = {
	{0, 32, "maptiles1"},
	{70, 27, "Sinside1"},
	{100, 46, "Trees1"},
	// TreeShadows (base 150) excluded - shadows.
	{200, 10, "objects1"},
	{211, 5, "objects2"},
	{216, 4, "objects3"},
	{220, 2, "objects4"},
	{223, 3, "Tile223-225"},
	{226, 4, "Tile226-229"},
	{230, 9, "objects5"},
	{238, 4, "objects6"}, // overrides objects5's slot 238 (load-order overwrite)
	{242, 7, "objects7"},
	{300, 15, "maptiles2"},
	{320, 10, "maptiles4"},
	{330, 19, "maptiles5"},
	{349, 4, "maptiles6"},
	{353, 9, "maptiles353-361"},
	{363, 4, "Tile363-366"},
	{367, 1, "Tile367-367"},
	{370, 12, "Tile370-381"}, // buildings (the floor path drops these - non-32x32)
	{382, 6, "Tile382-387"},
	{388, 15, "Tile388-402"},
	{403, 3, "Tile403-405"},
	{406, 16, "Tile406-421"},
	{422, 8, "Tile422-429"}, // buildings
	{430, 14, "Tile430-443"},
	{444, 1, "Tile444-444"},
	{445, 17, "Tile445-461"},
	{462, 12, "Tile462-473"},
	{474, 5, "Tile474-478"},
	{479, 10, "Tile479-488"},
	{489, 34, "Tile489-522"},
	{523, 8, "Tile523-530"},
	{531, 10, "Tile531-540"},
	{541, 5, "Tile541-545"},
};

struct resolved_sprite
{
	const char* pak = nullptr;
	std::uint16_t sprite = 0;
	bool found = false;
};

// Returns the source (pak, sprite) for an object_id, taking the LAST matching band so an id
// loaded by two overlapping paks resolves to the one loaded last (as the original did).
resolved_sprite resolve_object(std::uint16_t object_id)
{
	resolved_sprite result;
	for (const sprite_band& band : object_bands)
	{
		const int end = static_cast<int>(band.base) + band.count;
		if (object_id >= band.base && object_id < end)
		{
			result = {band.pak, static_cast<std::uint16_t>(object_id - band.base), true};
		}
	}
	return result;
}

// A handful of building pak frames store a NEGATIVE width/height (a degenerate placeholder cell,
// e.g. Tile382-387 sprite 0 frame 0 = height -382); read unsigned it rolls over to ~65000. Frames
// whose signed dimensions are non-positive, or larger than this cap, are skipped (drawn as
// nothing, as the original's null-this guard did). Real object sprites top out near 423x400.
constexpr std::int32_t max_object_dim = 1024;

// Coarse class for the registry entry, used later to pick the draw/blend path. The buildings
// are the structure paks the floor band excludes; trees are Trees1; the low floor-band ids are
// ground decals (grass/flowers); everything else is a discrete object.
std::string_view classify(std::uint16_t object_id)
{
	if (object_id < 100) return "decal";
	if (object_id < 200) return "tree";
	if ((object_id >= 370 && object_id < 388) || (object_id >= 422 && object_id < 430)) return "building";
	return "object";
}

// Lazily loads source paks from tiles_dir (build/png_sprites) - the same PNG-payload paks the
// tile build reads.
class source_pak_cache
{
public:
	explicit source_pak_cache(std::filesystem::path dir) : m_dir(std::move(dir)) {}

	const hb::shared::pak::pak_file& load(std::string_view pak)
	{
		const std::string key(pak);
		const auto existing = m_cache.find(key);
		if (existing != m_cache.end())
		{
			return existing->second;
		}
		return m_cache.emplace(key, hb::shared::pak::load(m_dir / (key + ".pak"))).first->second;
	}

private:
	std::filesystem::path m_dir;
	std::map<std::string, hb::shared::pak::pak_file> m_cache;
};

std::vector<std::filesystem::path> sorted_sidecars(const std::filesystem::path& maps_dir)
{
	std::vector<std::filesystem::path> sidecars;
	for (const auto& entry : std::filesystem::directory_iterator(maps_dir))
	{
		const std::string name = entry.path().filename().string();
		if (entry.is_regular_file() && name.size() > std::string_view(".mapobj.json").size() &&
		    name.ends_with(".mapobj.json"))
		{
			sidecars.push_back(entry.path());
		}
	}
	std::ranges::sort(sidecars, {}, [](const std::filesystem::path& p) { return p.filename().string(); });
	return sidecars;
}

} // namespace

object_registry_stats build_object_registry(const std::filesystem::path& registry_path,
                                            const std::filesystem::path& maps_dir,
                                            const std::filesystem::path& tiles_dir)
{
	hb::shared::game::object_registry registry;
	if (!registry.load(registry_path))
	{
		throw std::runtime_error("failed to load object registry: " + registry_path.string());
	}
	source_pak_cache paks(tiles_dir);

	// Track the distinct unresolved ids so the report names them once, not per placement.
	std::map<std::uint16_t, std::size_t> unresolved_ids;

	object_registry_stats stats;
	for (const std::filesystem::path& sidecar : sorted_sidecars(maps_dir))
	{
		std::ifstream file(sidecar);
		const nlohmann::json doc = nlohmann::json::parse(file);
		const auto& objects = doc.at("objects");
		if (objects.empty())
		{
			continue;
		}
		++stats.maps_with_objects;

		for (const auto& placement : objects)
		{
			++stats.total_placements;
			const auto object_id = placement.at("object_id").get<std::uint16_t>();
			const auto frame = placement.at("frame").get<std::uint16_t>();

			const resolved_sprite resolved = resolve_object(object_id);
			bool ok = resolved.found;
			std::uint16_t width = 0, height = 0;
			std::int16_t pivot_x = 0, pivot_y = 0;
			if (ok)
			{
				const hb::shared::pak::pak_file& src = paks.load(resolved.pak);
				if (resolved.sprite >= src.sprites.size() ||
				    frame >= src.sprites[resolved.sprite].frames.size())
				{
					ok = false; // an id/frame the original would have drawn as nothing (null sprite)
				}
				else
				{
					const hb::shared::pak::sprite_frame& cell = src.sprites[resolved.sprite].frames[frame];
					// Read dimensions as signed: a negative width/height (which rolls over to
					// ~65000 unsigned) marks a degenerate placeholder cell that draws nothing.
					const std::int32_t cell_w = static_cast<std::int16_t>(cell.width);
					const std::int32_t cell_h = static_cast<std::int16_t>(cell.height);
					if (cell_w <= 0 || cell_h <= 0 || cell_w > max_object_dim || cell_h > max_object_dim)
					{
						ok = false; // degenerate / corrupt source frame - draw nothing
					}
					else
					{
						width = static_cast<std::uint16_t>(cell_w);
						height = static_cast<std::uint16_t>(cell_h);
						pivot_x = cell.pivot_x;
						pivot_y = cell.pivot_y;
					}
				}
			}

			if (!ok)
			{
				++stats.unresolved_placements;
				++unresolved_ids[object_id];
				continue;
			}

			++stats.resolved_placements;
			static_cast<void>(registry.get_or_add(object_id, frame, resolved.pak, resolved.sprite, width,
			                                       height, pivot_x, pivot_y, classify(object_id)));
		}
	}

	stats.registered = registry.size();
	if (!registry.save(registry_path))
	{
		throw std::runtime_error("failed to save object registry: " + registry_path.string());
	}

	log::info("object registry: {} maps with objects, {} placements ({} resolved, {} unresolved), "
	          "{} distinct objects registered",
	          stats.maps_with_objects, stats.total_placements, stats.resolved_placements,
	          stats.unresolved_placements, stats.registered);
	if (!unresolved_ids.empty())
	{
		std::string ids;
		for (const auto& [id, hits] : unresolved_ids)
		{
			ids += (ids.empty() ? "" : ", ") + std::to_string(id) + "x" + std::to_string(hits);
		}
		log::warning("object registry: {} object id(s) had no registered sprite (drawn as nothing, "
		             "as in the original): {}",
		             unresolved_ids.size(), ids);
	}
	return stats;
}

} // namespace hb::tools::assetc
