#include "map_writer.h"

#include "shared/util/compression.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <format>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

namespace
{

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

void append_fixed_string(std::vector<std::uint8_t>& buffer, const std::string& text,
                         std::size_t field_size)
{
	for (std::size_t i = 0; i < field_size; ++i)
	{
		buffer.push_back(i < text.size() ? static_cast<std::uint8_t>(text[i]) : std::uint8_t{0});
	}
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

void write_whole_file(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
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

} // namespace

void write_map(const std::filesystem::path& path, const hb::shared::game::map_data& map)
{
	// A small provenance blob: runtime-ignored metadata, kept for parity with assetc output.
	nlohmann::ordered_json provenance;
	provenance["generator"] = "mapedit";
	provenance["internal_name"] = map.internal_name;
	provenance["width"] = map.width;
	provenance["height"] = map.height;
	const std::string provenance_text = provenance.dump(2);

	const std::uint64_t content_hash =
		hb::shared::game::compute_map_content_hash(map.tile_id, map.attributes);

	const std::vector<std::uint8_t> tile_id_raw = pack_u16_plane(map.tile_id);
	const std::vector<std::uint8_t> provenance_raw(provenance_text.begin(), provenance_text.end());

	struct section
	{
		std::uint16_t id;
		const std::vector<std::uint8_t>* raw;
		std::vector<std::uint8_t> stored;
	};
	std::array<section, 3> sections = {{
		{hb::shared::game::map_section::tile_id, &tile_id_raw, {}},
		{hb::shared::game::map_section::attributes, &map.attributes, {}},
		{hb::shared::game::map_section::provenance, &provenance_raw, {}},
	}};
	for (section& current : sections)
	{
		current.stored = hb::shared::util::deflate(*current.raw);
	}

	// Header, then section table (absolute offsets), then section data in section order.
	std::vector<std::uint8_t> buffer;
	buffer.insert(buffer.end(), std::begin(hb::shared::game::map_magic),
	              std::end(hb::shared::game::map_magic));
	append_u16(buffer, hb::shared::game::map_format_version);
	append_u16(buffer, 0); // header flags (reserved)
	append_fixed_string(buffer, map.internal_name, hb::shared::game::map_internal_name_size);
	append_u16(buffer, static_cast<std::uint16_t>(map.width));
	append_u16(buffer, static_cast<std::uint16_t>(map.height));
	append_u64(buffer, content_hash);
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

	write_whole_file(path, buffer);
	log::info("saved map {} ({}x{}) to {} ({} bytes, hash {:016x})", map.internal_name, map.width,
	          map.height, path.filename().string(), buffer.size(), content_hash);
}

} // namespace hb::tools::mapedit
