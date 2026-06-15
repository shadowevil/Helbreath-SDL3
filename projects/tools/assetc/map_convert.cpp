#include "map_convert.h"

#include "amd_reader.h"

#include "shared/game/map_file.h"
#include "shared/game/pak.h"
#include "shared/game/tile_registry.h"
#include "shared/util/compression.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <fstream>
#include <format>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace hb::tools::assetc
{

namespace
{

// One ground tile is 32x32 pixels. Anything in a map's floor layer whose source frame is
// not exactly this size is a building/object part (user rule) - ignored for now.
constexpr std::uint16_t tile_pixels = 32;

// The original engine derives "water" purely from the floor sprite id (Map.cpp water check);
// there is no stored water bit. The converter bakes it into a real flag so the magic number
// lives here once and never in the runtime (docs/decisions.md, quirk note).
constexpr std::uint16_t water_floor_id = 19;

// The ground-tile bands from the original client load order (Game.cpp MakeTileSpr, 3482-3532).
// Only the ground-tile paks are listed: the tree/object/building paks (Trees1, objects1-7,
// TreeShadows, Tile370-381 / 382-387 / 422-429, ...) are absent because they are drawn as OBJECTS
// in a separate layer and handled by the object pipeline (object_build) - they are omitted by
// ROLE, not by pixel size, so a 32x32 object frame still does not belong here. A cross-map scan
// confirms the only floor-layer ids that ever fall outside these bands are structures1's two slots
// (51 and 55, both 32x32 ground tile-sheets the original loaded by hand), matched explicitly in
// resolve_floor. Any
// floor id outside the bands resolves to "no tile" and is dropped; the is_tile_cell guard then
// also drops any in-band frame that is not exactly 32x32. Sprite index within a pak = floor_id - base.
struct tile_band
{
	std::uint16_t base;
	std::uint16_t count;
	const char* pak;
};
constexpr tile_band tile_bands[] = {
	{0, 32, "maptiles1"},      {70, 27, "Sinside1"},       {300, 15, "maptiles2"},
	{320, 10, "maptiles4"},    {330, 19, "maptiles5"},     {349, 4, "maptiles6"},
	{353, 9, "maptiles353-361"}, {363, 4, "Tile363-366"},  {367, 1, "Tile367-367"},
	{388, 15, "Tile388-402"},  {403, 3, "Tile403-405"},    {406, 16, "Tile406-421"},
	{430, 14, "Tile430-443"},  {444, 1, "Tile444-444"},    {445, 17, "Tile445-461"},
	{462, 12, "Tile462-473"},  {474, 5, "Tile474-478"},    {479, 10, "Tile479-488"},
	{489, 34, "Tile489-522"},  {523, 8, "Tile523-530"},    {531, 10, "Tile531-540"},
	{541, 5, "Tile541-545"},
};

struct floor_source
{
	const char* pak = nullptr;
	std::uint16_t sprite = 0;
	bool found = false;
};

// The original loaded structures1 into two tile slots by hand (Game.cpp 3485-3486): m_pTileSpr[1+50]
// = structures1 sprite 1 (floor_id 51) and m_pTileSpr[5+50] = structures1 sprite 5 (floor_id 55), so
// the sprite index is floor_id - 50. Both are 32x32 ground tile-sheets (user-verified); sprite 5
// also carries some all-black filler frames, which register as harmless opaque-black tiles (the
// build_tiles force_opaque pass normalizes them, and the is_tile_cell guard still drops any frame
// that is not exactly 32x32). These two slots sit in a gap the tile_bands table does not cover, so
// they are matched explicitly.
constexpr std::uint16_t structures1_slot_a = 51;
constexpr std::uint16_t structures1_slot_b = 55;
constexpr std::uint16_t structures1_slot_offset = 50;

floor_source resolve_floor(std::uint16_t floor_id)
{
	if (floor_id == structures1_slot_a || floor_id == structures1_slot_b)
	{
		return {"structures1", static_cast<std::uint16_t>(floor_id - structures1_slot_offset), true};
	}
	for (const tile_band& band : tile_bands)
	{
		const int end = static_cast<int>(band.base) + band.count;
		if (floor_id >= band.base && floor_id < end)
		{
			return {band.pak, static_cast<std::uint16_t>(floor_id - band.base), true};
		}
	}
	return {};
}

// The COMPLETE original sprite load order (Game.cpp MakeTileSpr, 3482-3532) - every tile/object/
// tree/shadow/building pak, not just the ground-tile subset in tile_bands. Used only by the void
// diagnostic to name the source (pak, sprite) any floor_id was loaded from, so a dropped cell can
// be traced to its original art. The LAST band covering an id wins (load-order overwrite).
struct full_band
{
	std::uint16_t base;
	std::uint16_t count;
	const char* pak;
};
constexpr full_band full_load_order[] = {
	{0, 32, "maptiles1"},      {70, 27, "Sinside1"},        {100, 46, "Trees1"},
	{150, 46, "TreeShadows"},  {200, 10, "objects1"},       {211, 5, "objects2"},
	{216, 4, "objects3"},      {220, 2, "objects4"},        {223, 3, "Tile223-225"},
	{226, 4, "Tile226-229"},   {230, 9, "objects5"},        {238, 4, "objects6"},
	{242, 7, "objects7"},      {300, 15, "maptiles2"},      {320, 10, "maptiles4"},
	{330, 19, "maptiles5"},    {349, 4, "maptiles6"},       {353, 9, "maptiles353-361"},
	{363, 4, "Tile363-366"},   {367, 1, "Tile367-367"},     {370, 12, "Tile370-381"},
	{382, 6, "Tile382-387"},   {388, 15, "Tile388-402"},    {403, 3, "Tile403-405"},
	{406, 16, "Tile406-421"},  {422, 8, "Tile422-429"},     {430, 14, "Tile430-443"},
	{444, 1, "Tile444-444"},   {445, 17, "Tile445-461"},    {462, 12, "Tile462-473"},
	{474, 5, "Tile474-478"},   {479, 10, "Tile479-488"},    {489, 34, "Tile489-522"},
	{523, 8, "Tile523-530"},   {531, 10, "Tile531-540"},    {541, 5, "Tile541-545"},
};

// Resolves a floor_id to the (pak, sprite) the original loaded it from, or found=false for a slot
// the original never loaded (the engine drew nothing there). structures1's two hand-placed slots
// (Game.cpp 3485-3486) are outside the contiguous bands, so they are matched first.
floor_source full_resolve(std::uint16_t floor_id)
{
	if (floor_id == structures1_slot_a)
	{
		return {"structures1", static_cast<std::uint16_t>(structures1_slot_a - structures1_slot_offset), true};
	}
	if (floor_id == structures1_slot_b)
	{
		return {"structures1", static_cast<std::uint16_t>(structures1_slot_b - structures1_slot_offset), true};
	}
	floor_source result;
	for (const full_band& band : full_load_order)
	{
		const int end = static_cast<int>(band.base) + band.count;
		if (floor_id >= band.base && floor_id < end)
		{
			result = {band.pak, static_cast<std::uint16_t>(floor_id - band.base), true};
		}
	}
	return result;
}

// Lazily loads tile paks from a directory and answers whether a (pak, sprite, frame) cell is
// a real 32x32 tile.
class tile_pak_cache
{
public:
	explicit tile_pak_cache(std::filesystem::path dir) : m_dir(std::move(dir)) {}

	[[nodiscard]] bool is_tile_cell(std::string_view pak, std::uint16_t sprite, std::uint16_t frame)
	{
		const hb::shared::pak::pak_file& loaded = load(pak);
		if (sprite >= loaded.sprites.size()) return false;
		const hb::shared::pak::sprite& spr = loaded.sprites[sprite];
		if (frame >= spr.frames.size()) return false;
		const hb::shared::pak::sprite_frame& cell = spr.frames[frame];
		return cell.width == tile_pixels && cell.height == tile_pixels;
	}

private:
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

	std::filesystem::path m_dir;
	std::map<std::string, hb::shared::pak::pak_file> m_cache;
};

void validate_internal_name(const std::string& name)
{
	if (name.empty() || name.size() > hb::shared::game::map_internal_name_max)
	{
		throw std::runtime_error(std::format("internal map name '{}' must be 1..{} chars", name,
		                                     hb::shared::game::map_internal_name_max));
	}
	for (const char character : name)
	{
		const bool is_lower = character >= 'a' && character <= 'z';
		const bool is_digit = character >= '0' && character <= '9';
		if (!is_lower && !is_digit && character != '_')
		{
			throw std::runtime_error(std::format("internal map name '{}' has illegal char '{}' "
			                                     "(allowed: a-z 0-9 _)", name, character));
		}
	}
}

void append_u16(std::vector<std::uint8_t>& buffer, std::uint16_t value)
{
	buffer.push_back(static_cast<std::uint8_t>(value & 0xff));
	buffer.push_back(static_cast<std::uint8_t>(value >> 8));
}

void append_u32(std::vector<std::uint8_t>& buffer, std::uint32_t value)
{
	buffer.push_back(static_cast<std::uint8_t>(value & 0xff));
	buffer.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
	buffer.push_back(static_cast<std::uint8_t>((value >> 16) & 0xff));
	buffer.push_back(static_cast<std::uint8_t>((value >> 24) & 0xff));
}

void append_u64(std::vector<std::uint8_t>& buffer, std::uint64_t value)
{
	append_u32(buffer, static_cast<std::uint32_t>(value & 0xffffffffull));
	append_u32(buffer, static_cast<std::uint32_t>(value >> 32));
}

void append_fixed_string(std::vector<std::uint8_t>& buffer, const std::string& text, std::size_t field_size)
{
	for (std::size_t i = 0; i < field_size; ++i)
	{
		buffer.push_back(i < text.size() ? static_cast<std::uint8_t>(text[i]) : std::uint8_t{0});
	}
}

// Bakes the per-tile attribute byte for the .map from the raw .amd attribute + floor id.
std::uint8_t bake_flags(std::uint8_t amd_attr, std::uint16_t floor_id)
{
	std::uint8_t flags = hb::shared::game::map_flags::none;
	if ((amd_attr & amd_attribute::blocked) != 0) flags |= hb::shared::game::map_flags::blocked;
	if ((amd_attr & amd_attribute::farm) != 0) flags |= hb::shared::game::map_flags::farm;
	if (floor_id == water_floor_id) flags |= hb::shared::game::map_flags::water;
	return flags;
}

std::vector<std::uint8_t> pack_u16_plane(const std::vector<std::uint16_t>& plane)
{
	std::vector<std::uint8_t> bytes;
	bytes.reserve(plane.size() * 2);
	for (const std::uint16_t value : plane)
	{
		bytes.push_back(static_cast<std::uint8_t>(value & 0xff));
		bytes.push_back(static_cast<std::uint8_t>(value >> 8));
	}
	return bytes;
}

std::uint64_t hash_file_bytes(const std::vector<std::uint8_t>& bytes)
{
	constexpr std::uint64_t fnv_offset_basis = 1469598103934665603ull;
	constexpr std::uint64_t fnv_prime = 1099511628211ull;
	std::uint64_t hash = fnv_offset_basis;
	for (const std::uint8_t byte : bytes)
	{
		hash ^= byte;
		hash *= fnv_prime;
	}
	return hash;
}

std::filesystem::path sidecar_path(const std::filesystem::path& output_map, std::string_view suffix)
{
	std::filesystem::path result = output_map;
	result.replace_extension();
	result += suffix;
	return result;
}

void write_file(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if (!file.is_open())
	{
		throw std::runtime_error(std::format("failed to open for writing: {}", path.string()));
	}
	file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	if (file.fail())
	{
		throw std::runtime_error(std::format("failed to write: {}", path.string()));
	}
}

void write_text_file(const std::filesystem::path& path, const std::string& text)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path, std::ios::trunc);
	file << text;
	if (file.fail())
	{
		throw std::runtime_error(std::format("failed to write: {}", path.string()));
	}
}

std::vector<std::uint8_t> read_whole_file(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file.is_open())
	{
		throw std::runtime_error(std::format("failed to open: {}", path.string()));
	}
	const std::streamoff raw_size = file.tellg();
	if (raw_size < 0)
	{
		throw std::runtime_error(std::format("failed to size: {}", path.string()));
	}
	const auto size = static_cast<std::size_t>(raw_size);
	file.seekg(0, std::ios::beg);
	std::vector<std::uint8_t> data(size);
	file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
	return data;
}

// Emits the two server-owned sidecars and reports how many tiles each captured.
void write_sidecars(const amd_map& source, const std::filesystem::path& output_map,
                    std::size_t& out_object_tiles, std::size_t& out_teleport_tiles)
{
	nlohmann::ordered_json objects = nlohmann::ordered_json::array();
	nlohmann::ordered_json teleports = nlohmann::ordered_json::array();
	std::size_t object_count = 0;
	std::size_t teleport_count = 0;

	for (int y = 0; y < source.height; ++y)
	{
		for (int x = 0; x < source.width; ++x)
		{
			const std::size_t i = source.index(x, y);
			if (source.object_id[i] != 0)
			{
				objects.push_back({{"object_id", source.object_id[i]},
				                   {"frame", source.object_frame[i]},
				                   {"x", x},
				                   {"y", y}});
				++object_count;
			}
			if ((source.attributes[i] & amd_attribute::teleport) != 0)
			{
				teleports.push_back({{"x", x}, {"y", y}});
				++teleport_count;
			}
		}
	}

	nlohmann::ordered_json object_doc;
	object_doc["map"] = source.name;
	object_doc["objects"] = std::move(objects);
	write_text_file(sidecar_path(output_map, ".mapobj.json"), object_doc.dump(2) + "\n");

	nlohmann::ordered_json teleport_doc;
	teleport_doc["map"] = source.name;
	teleport_doc["teleports"] = std::move(teleports);
	write_text_file(sidecar_path(output_map, ".maptele.json"), teleport_doc.dump(2) + "\n");

	out_object_tiles = object_count;
	out_teleport_tiles = teleport_count;
}

} // namespace

map_convert_stats convert_amd_to_map(const std::filesystem::path& input_amd,
                                     const std::string& internal_name,
                                     const std::filesystem::path& output_map,
                                     const std::filesystem::path& registry_path,
                                     const std::filesystem::path& tiles_dir)
{
	validate_internal_name(internal_name);

	const std::vector<std::uint8_t> source_bytes = read_whole_file(input_amd);
	const amd_map source = load_amd(input_amd);
	const std::size_t tile_count = static_cast<std::size_t>(source.width) * source.height;

	map_convert_stats stats;
	stats.width = source.width;
	stats.height = source.height;
	stats.tile_count = tile_count;

	// Grow the persisted, append-only registry as this map introduces new tiles.
	hb::shared::game::tile_registry registry;
	if (!registry.load(registry_path))
	{
		throw std::runtime_error(std::format("failed to load tile registry: {}", registry_path.string()));
	}
	tile_pak_cache paks(tiles_dir);

	std::vector<std::uint16_t> tile_id_plane(tile_count);
	std::vector<std::uint8_t> attributes(tile_count);
	for (std::size_t i = 0; i < tile_count; ++i)
	{
		const std::uint16_t floor_id = source.floor_id[i];
		const std::uint16_t frame = source.floor_frame[i];

		attributes[i] = bake_flags(source.attributes[i], floor_id);
		if ((attributes[i] & hb::shared::game::map_flags::blocked) != 0) ++stats.blocked_tiles;
		if ((attributes[i] & hb::shared::game::map_flags::water) != 0) ++stats.water_tiles;
		if ((attributes[i] & hb::shared::game::map_flags::farm) != 0) ++stats.farm_tiles;

		const floor_source resolved = resolve_floor(floor_id);
		if (resolved.found && paks.is_tile_cell(resolved.pak, resolved.sprite, frame))
		{
			tile_id_plane[i] = registry.get_or_add(floor_id, frame, resolved.pak, resolved.sprite);
		}
		else
		{
			tile_id_plane[i] = hb::shared::game::tile_registry::none; // not a 32x32 tile - ignored
			++stats.ignored_tiles;
		}
	}
	stats.registered_tiles = registry.size();
	stats.content_hash = hb::shared::game::compute_map_content_hash(tile_id_plane, attributes);

	// Provenance section (JSON text).
	nlohmann::ordered_json provenance;
	provenance["source_file"] = input_amd.filename().string();
	provenance["source_bytes"] = source_bytes.size();
	provenance["source_hash_fnv1a64"] = std::format("{:016x}", hash_file_bytes(source_bytes));
	provenance["generator"] = "assetc";
	provenance["width"] = source.width;
	provenance["height"] = source.height;
	provenance["ignored_tiles"] = stats.ignored_tiles;
	const std::string provenance_text = provenance.dump(2);

	// Compress every section.
	const std::vector<std::uint8_t> tile_id_raw = pack_u16_plane(tile_id_plane);
	const std::vector<std::uint8_t> provenance_raw(provenance_text.begin(), provenance_text.end());

	struct section
	{
		std::uint16_t id;
		const std::vector<std::uint8_t>* raw;
		std::vector<std::uint8_t> stored;
	};
	std::array<section, 3> sections = {{
		{hb::shared::game::map_section::tile_id, &tile_id_raw, {}},
		{hb::shared::game::map_section::attributes, &attributes, {}},
		{hb::shared::game::map_section::provenance, &provenance_raw, {}},
	}};
	for (section& current : sections)
	{
		current.stored = hb::shared::util::deflate(*current.raw);
	}

	// Header + section table, then section data. Offsets are absolute.
	std::vector<std::uint8_t> buffer;
	buffer.insert(buffer.end(), std::begin(hb::shared::game::map_magic),
	              std::end(hb::shared::game::map_magic));
	append_u16(buffer, hb::shared::game::map_format_version);
	append_u16(buffer, 0); // header flags (reserved)
	append_fixed_string(buffer, internal_name, hb::shared::game::map_internal_name_size);
	append_u16(buffer, static_cast<std::uint16_t>(source.width));
	append_u16(buffer, static_cast<std::uint16_t>(source.height));
	append_u64(buffer, stats.content_hash);
	append_u16(buffer, static_cast<std::uint16_t>(sections.size()));

	const std::size_t table_size = sections.size() * hb::shared::game::map_section_entry_size;
	std::uint32_t running_offset = static_cast<std::uint32_t>(buffer.size() + table_size);
	for (const section& current : sections)
	{
		append_u16(buffer, current.id);
		append_u16(buffer, hb::shared::game::map_section_flags::deflate);
		append_u32(buffer, running_offset);
		append_u32(buffer, static_cast<std::uint32_t>(current.stored.size()));
		append_u32(buffer, static_cast<std::uint32_t>(current.raw->size()));
		running_offset += static_cast<std::uint32_t>(current.stored.size());
	}
	for (const section& current : sections)
	{
		buffer.insert(buffer.end(), current.stored.begin(), current.stored.end());
	}

	write_file(output_map, buffer);
	write_sidecars(source, output_map, stats.object_tiles, stats.teleport_tiles);

	if (!registry.save(registry_path))
	{
		throw std::runtime_error(std::format("failed to save tile registry: {}", registry_path.string()));
	}

	log::info("converted {} -> {} ({}x{}, {} tiles, {} registered, {} ignored, {} blocked, {} water, "
	          "{} objects, {} teleports)",
	          input_amd.filename().string(), output_map.filename().string(), source.width, source.height,
	          tile_count, stats.registered_tiles, stats.ignored_tiles, stats.blocked_tiles,
	          stats.water_tiles, stats.object_tiles, stats.teleport_tiles);
	return stats;
}

bool verify_round_trip(const std::filesystem::path& input_amd, const std::string& internal_name,
                       const std::filesystem::path& output_map,
                       const std::filesystem::path& registry_path)
{
	const amd_map source = load_amd(input_amd);
	const hb::shared::game::map_data loaded = hb::shared::game::load_map(output_map);
	hb::shared::game::tile_registry registry;
	if (!registry.load(registry_path))
	{
		log::error("round-trip: cannot load registry {}", registry_path.string());
		return false;
	}

	bool ok = true;
	const auto fail = [&ok](std::string_view what)
	{
		log::error("round-trip mismatch: {}", what);
		ok = false;
	};

	if (loaded.internal_name != internal_name) fail("internal name");
	if (loaded.width != source.width || loaded.height != source.height) fail("dimensions");

	if (ok)
	{
		const std::size_t tile_count = static_cast<std::size_t>(source.width) * source.height;
		std::size_t tile_mismatches = 0;
		std::size_t attribute_mismatches = 0;
		for (std::size_t i = 0; i < tile_count; ++i)
		{
			const std::uint16_t tid = loaded.tile_id[i];
			if (tid != hb::shared::game::tile_registry::none)
			{
				const hb::shared::game::tile_entry* entry = registry.entry_of(tid);
				if (entry == nullptr || entry->floor_id != source.floor_id[i] ||
				    entry->frame != source.floor_frame[i])
				{
					++tile_mismatches;
				}
			}
			// tile_id 0 = an ignored (non-32x32) cell; not reproduced by design.
			if (loaded.attributes[i] != bake_flags(source.attributes[i], source.floor_id[i]))
			{
				++attribute_mismatches;
			}
		}
		if (tile_mismatches != 0) fail(std::format("{} tile_id->source tiles", tile_mismatches));
		if (attribute_mismatches != 0) fail(std::format("{} attribute tiles", attribute_mismatches));

		const std::uint64_t recomputed =
			hb::shared::game::compute_map_content_hash(loaded.tile_id, loaded.attributes);
		if (recomputed != loaded.content_hash) fail("content hash");
	}

	// Sidecars must capture exactly the object and teleport tiles in the source, in the same
	// row-major order the converter emits them - compared entry-by-entry, not just by count.
	std::vector<std::array<int, 4>> expected_objects;  // object_id, frame, x, y
	std::vector<std::array<int, 2>> expected_teleports; // x, y
	for (int y = 0; y < source.height; ++y)
	{
		for (int x = 0; x < source.width; ++x)
		{
			const std::size_t i = source.index(x, y);
			if (source.object_id[i] != 0)
			{
				expected_objects.push_back({source.object_id[i], source.object_frame[i], x, y});
			}
			if ((source.attributes[i] & amd_attribute::teleport) != 0)
			{
				expected_teleports.push_back({x, y});
			}
		}
	}

	try
	{
		const auto obj_doc = nlohmann::json::parse(read_whole_file(sidecar_path(output_map, ".mapobj.json")));
		const auto tele_doc = nlohmann::json::parse(read_whole_file(sidecar_path(output_map, ".maptele.json")));
		const auto& objects = obj_doc.at("objects");
		const auto& teleports = tele_doc.at("teleports");

		if (objects.size() != expected_objects.size())
		{
			fail(std::format("object sidecar count {} != {}", objects.size(), expected_objects.size()));
		}
		else
		{
			for (std::size_t i = 0; i < expected_objects.size(); ++i)
			{
				const auto& [object_id, frame, x, y] = expected_objects[i];
				if (objects[i].at("object_id").get<int>() != object_id ||
				    objects[i].at("frame").get<int>() != frame || objects[i].at("x").get<int>() != x ||
				    objects[i].at("y").get<int>() != y)
				{
					fail(std::format("object sidecar entry {} mismatch", i));
					break;
				}
			}
		}

		if (teleports.size() != expected_teleports.size())
		{
			fail(std::format("teleport sidecar count {} != {}", teleports.size(), expected_teleports.size()));
		}
		else
		{
			for (std::size_t i = 0; i < expected_teleports.size(); ++i)
			{
				const auto& [x, y] = expected_teleports[i];
				if (teleports[i].at("x").get<int>() != x || teleports[i].at("y").get<int>() != y)
				{
					fail(std::format("teleport sidecar entry {} mismatch", i));
					break;
				}
			}
		}
	}
	catch (const std::exception& error)
	{
		fail(std::format("sidecar read/parse: {}", error.what()));
	}

	if (ok)
	{
		log::info("round-trip verify PASS: {} ({}x{}, {} registered tiles, {} objects, {} teleports)",
		          output_map.filename().string(), source.width, source.height, registry.size(),
		          expected_objects.size(), expected_teleports.size());
	}
	return ok;
}

void diagnose_unresolved_floors(const std::filesystem::path& input_amd, const std::filesystem::path& tiles_dir)
{
	const amd_map source = load_amd(input_amd);
	tile_pak_cache paks(tiles_dir);
	std::map<std::uint32_t, std::size_t> tally; // key = (floor_id << 16) | frame -> count, void cells only
	std::size_t total = 0;
	for (std::size_t i = 0; i < source.floor_id.size(); ++i)
	{
		const std::uint16_t fid = source.floor_id[i];
		const std::uint16_t frame = source.floor_frame[i];
		const floor_source resolved = resolve_floor(fid);
		// The EXACT condition convert_amd_to_map uses to store a real tile vs "no tile" (tile_id 0).
		if (resolved.found && paks.is_tile_cell(resolved.pak, resolved.sprite, frame)) continue;
		++total;
		++tally[(static_cast<std::uint32_t>(fid) << 16) | frame];
	}
	log::info("{}: {} void cell(s) ({}x{}) from {} distinct (floor_id, frame) pair(s)",
	          input_amd.filename().string(), total, source.width, source.height, tally.size());
	// One machine-parseable line per distinct void source so a batch run can aggregate across maps:
	// VOID|pak|sprite|frame|floor_id|reason|count
	for (const auto& [key, count] : tally)
	{
		const std::uint16_t fid = static_cast<std::uint16_t>(key >> 16);
		const std::uint16_t frame = static_cast<std::uint16_t>(key & 0xffffu);
		const floor_source origin = full_resolve(fid);
		const char* pak = origin.found ? origin.pak : "(unloaded-slot)";
		const int sprite = origin.found ? static_cast<int>(origin.sprite) : -1;
		// Why the converter dropped it: floor_id outside the ground tile_bands, or in a band but the
		// frame is not a 32x32 cell.
		const char* reason = resolve_floor(fid).found ? "frame-not-32x32" : "not-in-tile-bands";
		log::info("VOID|{}|{}|{}|{}|{}|{}", pak, sprite, frame, fid, reason, count);
	}
}

} // namespace hb::tools::assetc
