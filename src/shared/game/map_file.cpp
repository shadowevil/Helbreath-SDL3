#include "shared/game/map_file.h"

#include "shared/util/compression.h"
#include "shared/util/log.h"

#include <cstring>
#include <format>
#include <fstream>
#include <span>
#include <stdexcept>

namespace hb::shared::game
{

	namespace
	{

		// Fixed header: magic(4) + version(2) + flags(2) + name(32) + width(2) + height(2) +
		// content_hash(8) + section_count(2).
		constexpr std::size_t header_fixed_size =
			sizeof(map_magic) + 2 + 2 + map_internal_name_size + 2 + 2 + 8 + 2;

		// FNV-1a 64-bit.
		constexpr std::uint64_t fnv_offset_basis = 1469598103934665603ull;
		constexpr std::uint64_t fnv_prime = 1099511628211ull;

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

			[[nodiscard]] std::uint16_t read_u16()
			{
				require(m_position + 2 <= m_data.size(), "read past end of file");
				const std::uint16_t value = static_cast<std::uint16_t>(m_data[m_position]) |
				                            static_cast<std::uint16_t>(m_data[m_position + 1] << 8);
				m_position += 2;
				return value;
			}

			[[nodiscard]] std::uint32_t read_u32()
			{
				require(m_position + 4 <= m_data.size(), "read past end of file");
				const std::uint32_t value = static_cast<std::uint32_t>(m_data[m_position]) |
				                            (static_cast<std::uint32_t>(m_data[m_position + 1]) << 8) |
				                            (static_cast<std::uint32_t>(m_data[m_position + 2]) << 16) |
				                            (static_cast<std::uint32_t>(m_data[m_position + 3]) << 24);
				m_position += 4;
				return value;
			}

			[[nodiscard]] std::uint64_t read_u64()
			{
				const std::uint64_t low = read_u32();
				const std::uint64_t high = read_u32();
				return low | (high << 32);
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
				auto bytes = read_bytes(count);
				std::size_t length = 0;
				while (length < bytes.size() && bytes[length] != 0)
				{
					++length;
				}
				return std::string(reinterpret_cast<const char*>(bytes.data()), length);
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

			const std::uint16_t version = reader.read_u16();
			if (version != map_format_version)
			{
				throw std::runtime_error(std::format("{}: unsupported map version {}",
				                                     path.filename().string(), version));
			}
			static_cast<void>(reader.read_u16()); // flags (reserved)

			parsed_header parsed;
			parsed.info.internal_name = reader.read_fixed_string(map_internal_name_size);
			parsed.info.width = reader.read_u16();
			parsed.info.height = reader.read_u16();
			parsed.info.content_hash = reader.read_u64();
			parsed.section_count = reader.read_u16();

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
				plane[i] = static_cast<std::uint16_t>(raw[i * 2]) |
				           static_cast<std::uint16_t>(raw[i * 2 + 1] << 8);
			}
			return plane;
		}

	} // namespace

	std::uint64_t compute_map_content_hash(const std::vector<std::uint16_t>& tile_id,
	                                       const std::vector<std::uint8_t>& attributes)
	{
		std::uint64_t hash = fnv_offset_basis;
		const auto feed = [&hash](std::uint8_t byte)
		{
			hash ^= byte;
			hash *= fnv_prime;
		};
		for (const std::uint16_t value : tile_id)
		{
			feed(static_cast<std::uint8_t>(value & 0xff));
			feed(static_cast<std::uint8_t>(value >> 8));
		}
		for (const std::uint8_t value : attributes)
		{
			feed(value);
		}
		return hash;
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
			entry.id = reader.read_u16();
			entry.flags = reader.read_u16();
			entry.offset = reader.read_u32();
			entry.stored_size = reader.read_u32();
			entry.raw_size = reader.read_u32();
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
				reader.require(raw.size() == tile_count * 2, "tile_id section wrong size");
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
