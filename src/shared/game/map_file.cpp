#include "shared/game/map_file.h"

#include "shared/util/compression.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <span>
#include <stdexcept>

namespace hb::shared::game
{

	namespace
	{

		// fixed header: magic, version u16, flags u16, name, width u16, height u16, content_hash u64, section_count u16
		constexpr std::size_t header_fixed_size = sizeof(map_magic) + sizeof(std::uint16_t) + sizeof(std::uint16_t) +
		                                          map_internal_name_size + sizeof(std::uint16_t) + sizeof(std::uint16_t) +
		                                          sizeof(std::uint64_t) + sizeof(std::uint16_t);

		// util/hash.h's FNV-1a 64 with the standard offset basis minus its last digit: the basis every .map header's
		// content_hash was baked with, so it stays (HB-0201).
		constexpr std::uint64_t map_hash_offset_basis = 1469598103934665603ull;

		// Bounds-checked little-endian cursor over an immutable byte buffer. Every read is
		// range-validated, so a truncated or corrupt file throws rather than reading OOB.
		class byte_reader
		{
		public:
			byte_reader(std::span<const std::uint8_t> data, std::string description)
				: m_data(data), m_description(std::move(description))
			{
			}

			void seek(std::size_t offset)
			{
				require(offset <= m_data.size(), "seek past end of file");
				m_position = offset;
			}

			template <typename T>
			[[nodiscard]] T read_le()
			{
				require(m_position + sizeof(T) <= m_data.size(), "read past end of file");
				T value = 0;
				for (std::size_t k = 0; k < sizeof(T); ++k)
				{
					value |= static_cast<T>(static_cast<T>(m_data[m_position + k]) << (k * units::bits_per_byte));
				}
				m_position += sizeof(T);
				return value;
			}

			[[nodiscard]] std::span<const std::uint8_t> read_bytes(std::size_t count)
			{
				require(m_position + count <= m_data.size(), "read past end of file");
				auto bytes = m_data.subspan(m_position, count);
				m_position += count;
				return bytes;
			}

			[[nodiscard]] std::string read_fixed_string(std::size_t count)
			{
				const auto bytes = read_bytes(count);
				return std::string(bytes.begin(), std::find(bytes.begin(), bytes.end(), std::uint8_t{0}));
			}

			void require(bool condition, std::string_view what) const
			{
				if (!condition)
				{
					throw std::runtime_error(std::format("{}: {}", m_description, what));
				}
			}

		private:
			std::span<const std::uint8_t> m_data;
			std::string m_description;
			std::size_t m_position = 0;
		};

		std::vector<std::uint8_t> read_whole_file(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file.is_open())
			{
				throw std::runtime_error(std::format("failed to open map: {}", path.string()));
			}
			const std::streamoff raw_size = file.tellg();
			if (raw_size < 0)
			{
				throw std::runtime_error(std::format("failed to size map: {}", path.string()));
			}
			const auto size = static_cast<std::size_t>(raw_size);
			file.seekg(0, std::ios::beg);
			std::vector<std::uint8_t> data(size);
			file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
			if (file.fail())
			{
				throw std::runtime_error(std::format("failed to read map: {}", path.string()));
			}
			return data;
		}

		struct section_entry
		{
			std::uint16_t id = 0;
			std::uint16_t flags = 0;
			std::uint32_t offset = 0;
			std::uint32_t stored_size = 0;
			std::uint32_t raw_size = 0;
		};

		// Validates the fixed header and returns the parsed values plus the section table.
		struct parsed_header
		{
			map_header_info info;
			std::uint16_t section_count = 0;
		};

		parsed_header parse_header(byte_reader& reader, const std::filesystem::path& path)
		{
			auto magic = reader.read_bytes(sizeof(map_magic));
			if (std::memcmp(magic.data(), map_magic.data(), sizeof(map_magic)) != 0)
			{
				throw std::runtime_error(std::format("{}: not an HBM1 map", path.filename().string()));
			}

			const std::uint16_t version = reader.read_le<std::uint16_t>();
			if (version != map_format_version)
			{
				throw std::runtime_error(std::format("{}: unsupported map version {}",
				                                     path.filename().string(), version));
			}
			static_cast<void>(reader.read_le<std::uint16_t>()); // flags (reserved)

			parsed_header parsed;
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
		byte_reader reader(data, path.filename().string());
		reader.require(data.size() >= header_fixed_size, "truncated header");
		return parse_header(reader, path).info;
	}

	map_data load_map(const std::filesystem::path& path)
	{
		auto data = read_whole_file(path);
		byte_reader reader(data, path.filename().string());
		reader.require(data.size() >= header_fixed_size, "truncated header");

		const parsed_header parsed = parse_header(reader, path);

		std::vector<section_entry> sections(parsed.section_count);
		for (section_entry& entry : sections)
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

		for (const section_entry& entry : sections)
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
