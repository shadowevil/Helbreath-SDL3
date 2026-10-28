#include "shared/game/map_file.h"

#include "shared/util/compression.h"
#include "shared/util/file_source.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>

namespace hb::shared::game
{

	// load_map's file-local steps: this file implements free functions only.
	namespace
	{

		std::vector<std::uint8_t> read_whole_file(const std::filesystem::path& path)
		{
			// The host's archive first, then the disk (HB-0568).
			std::optional<std::vector<std::uint8_t>> data = util::file_source::read(path);
			if (!data.has_value())
			{
				throw std::runtime_error(std::format("failed to open map: {}", path.string()));
			}
			return std::move(*data);
		}

		// Validates the fixed header and returns the parsed values plus the section count.
		parsed_map_header parse_header(map_byte_reader& reader, const std::filesystem::path& path)
		{
			auto magic = reader.read_bytes(sizeof(map_magic));
			if (std::memcmp(magic.data(), map_magic.data(), sizeof(map_magic)) != 0)
			{
				throw std::runtime_error(std::format("{}: not an HBM1 map", path.filename().string()));
			}

			const std::uint16_t version = reader.read_le<std::uint16_t>();
			if (version != map_format_version)
			{
				throw std::runtime_error(std::format("{}: unsupported map version {} (this build reads version {} only; "
				                                     "re-author the file)",
				                                     path.filename().string(), version, map_format_version));
			}
			static_cast<void>(reader.read_le<std::uint16_t>()); // flags (reserved)

			parsed_map_header parsed;
			parsed.info.internal_name = reader.read_fixed_string(map_internal_name_size);
			parsed.info.width = reader.read_le<std::uint16_t>();
			parsed.info.height = reader.read_le<std::uint16_t>();
			parsed.info.content_hash = reader.read_le<std::uint64_t>();
			parsed.section_count = reader.read_le<std::uint16_t>();

			if (parsed.info.width <= 0 || parsed.info.height <= 0)
			{
				throw std::runtime_error(std::format("{}: invalid dimensions {}x{}", path.filename().string(),
				                                     parsed.info.width, parsed.info.height));
			}
			return parsed;
		}

		std::vector<std::uint16_t> unpack_u16_plane(std::span<const std::uint8_t> raw, std::size_t tile_count)
		{
			std::vector<std::uint16_t> plane(tile_count);
			for (std::size_t i = 0; i < tile_count; ++i)
			{
				plane[i] = static_cast<std::uint16_t>(raw[i * sizeof(std::uint16_t)]) |
				           static_cast<std::uint16_t>(raw[i * sizeof(std::uint16_t) + 1] << units::bits_per_byte);
			}
			return plane;
		}

	} // namespace

	std::uint64_t compute_map_content_hash(const std::vector<std::uint16_t>& tile_id,
	                                       const std::vector<std::uint8_t>& attributes)
	{
		// util/hash.h's FNV-1a 64 with the standard offset basis minus its last digit: the basis every .map header's
		// content_hash was baked with, so it stays (HB-0201).
		constexpr std::uint64_t map_hash_offset_basis = 1469598103934665603ull;

		// tile ids as little-endian bytes, then the attribute plane chained on the running hash
		std::vector<std::uint8_t> tile_bytes;
		tile_bytes.reserve(tile_id.size() * sizeof(std::uint16_t));
		for (const std::uint16_t value : tile_id)
		{
			tile_bytes.push_back(static_cast<std::uint8_t>(value & 0xff));
			tile_bytes.push_back(static_cast<std::uint8_t>(value >> units::bits_per_byte));
		}
		const std::uint64_t tile_hash = util::fnv1a_64(tile_bytes, map_hash_offset_basis);
		return util::fnv1a_64(attributes, tile_hash);
	}

	map_header_info read_map_header(const std::filesystem::path& path)
	{
		auto data = read_whole_file(path);
		map_byte_reader reader(data, path.filename().string());
		reader.require(data.size() >= map_header_fixed_size, "truncated header");
		return parse_header(reader, path).info;
	}

	map_data load_map(const std::filesystem::path& path)
	{
		return parse_map(read_whole_file(path), path);
	}

	map_data parse_map(std::span<const std::uint8_t> data, const std::filesystem::path& path)
	{
		map_byte_reader reader(data, path.filename().string());
		reader.require(data.size() >= map_header_fixed_size, "truncated header");

		const parsed_map_header parsed = parse_header(reader, path);

		std::vector<map_section_entry> sections(parsed.section_count);
		for (map_section_entry& entry : sections)
		{
			entry.id = reader.read_le<std::uint16_t>();
			entry.flags = reader.read_le<std::uint16_t>();
			entry.offset = reader.read_le<std::uint32_t>();
			entry.stored_size = reader.read_le<std::uint32_t>();
			entry.raw_size = reader.read_le<std::uint32_t>();
		}

		map_data map;
		map.internal_name = parsed.info.internal_name;
		map.width = parsed.info.width;
		map.height = parsed.info.height;
		map.content_hash = parsed.info.content_hash;
		const std::size_t tile_count = static_cast<std::size_t>(map.width) * static_cast<std::size_t>(map.height);

		bool have_tile_id = false;
		bool have_attributes = false;

		for (const map_section_entry& entry : sections)
		{
			reader.require(static_cast<std::size_t>(entry.offset) + entry.stored_size <= data.size(),
			               "section extends past end of file");
			auto stored = std::span<const std::uint8_t>(data).subspan(entry.offset, entry.stored_size);

			std::vector<std::uint8_t> raw;
			if ((entry.flags & map_section_flags::deflate) != 0)
			{
				raw = util::inflate(stored, entry.raw_size);
			}
			else
			{
				reader.require(entry.stored_size == entry.raw_size, "uncompressed section size mismatch");
				raw.assign(stored.begin(), stored.end());
			}

			switch (entry.id)
			{
			case map_section::tile_id:
				reader.require(!have_tile_id, "duplicate tile_id section");
				reader.require(raw.size() == tile_count * sizeof(std::uint16_t), "tile_id section wrong size");
				map.tile_id = unpack_u16_plane(raw, tile_count);
				have_tile_id = true;
				break;
			case map_section::attributes:
				reader.require(!have_attributes, "duplicate attributes section");
				reader.require(raw.size() == tile_count, "attributes section wrong size");
				// v3 (HB-0757): only blocked and water; farm / no-damage are hb_world rows, object blocking is runtime
				if (const auto bad = std::ranges::find_if(raw, [](std::uint8_t flags)
				                                          { return (flags & ~map_flags::file_bits) != 0; });
				    bad != raw.end())
				{
					const std::size_t at = static_cast<std::size_t>(bad - raw.begin());
					reader.require(false, std::format("corrupt attributes: tile ({},{}) carries bits {:#04x} outside "
					                                  "blocked/water",
					                                  at % static_cast<std::size_t>(map.width),
					                                  at / static_cast<std::size_t>(map.width),
					                                  *bad & ~map_flags::file_bits));
				}
				map.attributes = std::move(raw);
				have_attributes = true;
				break;
			case map_section::provenance:
				break; // metadata only, not needed at runtime
			default:
				log::warning("{}: skipping unknown map section id {}", path.filename().string(), entry.id);
				break;
			}
		}

		reader.require(have_tile_id && have_attributes, "map is missing a required plane");
		return map;
	}

} // namespace hb::shared::game
