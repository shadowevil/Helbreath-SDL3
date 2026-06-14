#include "amd_map.h"

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace hb::tools::mapedit
{

namespace
{

constexpr std::size_t header_size = 256;
constexpr std::size_t tile_record_size = 10;
// every shipped map uses 10-byte records; anything else would desync the 1999 readers
constexpr int expected_tile_size = 10;

struct amd_header
{
	int width = 0;
	int height = 0;
	int tile_size = expected_tile_size;
};

std::string lowercase(std::string text)
{
	std::ranges::transform(text, text.begin(),
	                       [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
	return text;
}

// Mirrors the 1999 parser: NULs become spaces, then "KEY = value" token pairs.
amd_header parse_header(std::array<char, header_size>& raw, const std::filesystem::path& path)
{
	for (char& byte : raw)
	{
		if (byte == '\0') byte = ' ';
	}

	amd_header header;
	std::istringstream stream(std::string(raw.data(), raw.size()));
	std::string token;
	std::string pending_key;
	while (stream >> token)
	{
		if (token == "=") continue;
		if (token == "MAPSIZEX" || token == "MAPSIZEY" || token == "TILESIZE")
		{
			pending_key = token;
			continue;
		}
		if (pending_key.empty()) continue;

		// values may arrive glued to '=' ("=100"); strip any leading '='
		if (token.front() == '=') token.erase(token.begin());
		if (token.empty()) continue;
		const int value = std::atoi(token.c_str());
		if (pending_key == "MAPSIZEX") header.width = value;
		else if (pending_key == "MAPSIZEY") header.height = value;
		else header.tile_size = value;
		pending_key.clear();
	}

	if (header.width <= 0 || header.height <= 0)
	{
		throw std::runtime_error(std::format("{}: invalid map dimensions {}x{}",
		                                     path.filename().string(), header.width, header.height));
	}
	if (header.tile_size != expected_tile_size)
	{
		throw std::runtime_error(std::format("{}: unexpected TILESIZE {}",
		                                     path.filename().string(), header.tile_size));
	}
	return header;
}

} // namespace

amd_map load_amd(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary);
	if (!file.is_open())
	{
		throw std::runtime_error(std::format("cannot open map: {}", path.string()));
	}

	std::array<char, header_size> raw_header{};
	file.read(raw_header.data(), raw_header.size());
	if (file.gcount() != static_cast<std::streamsize>(header_size))
	{
		throw std::runtime_error(std::format("{}: truncated header", path.filename().string()));
	}
	const amd_header header = parse_header(raw_header, path);

	const std::size_t tile_count = static_cast<std::size_t>(header.width) * header.height;
	std::vector<char> payload(tile_count * tile_record_size);
	file.read(payload.data(), static_cast<std::streamsize>(payload.size()));
	if (file.gcount() != static_cast<std::streamsize>(payload.size()))
	{
		throw std::runtime_error(std::format("{}: truncated tile data", path.filename().string()));
	}

	amd_map map;
	map.name = lowercase(path.stem().string());
	map.path = path;
	map.width = header.width;
	map.height = header.height;
	map.floor_id.resize(tile_count);
	map.floor_frame.resize(tile_count);
	map.object_id.resize(tile_count);
	map.object_frame.resize(tile_count);
	map.attributes.resize(tile_count);

	const auto* bytes = reinterpret_cast<const std::uint8_t*>(payload.data());
	for (std::size_t i = 0; i < tile_count; ++i)
	{
		const std::uint8_t* record = bytes + i * tile_record_size;
		map.floor_id[i] = static_cast<std::uint16_t>(record[0] | (record[1] << 8));
		map.floor_frame[i] = static_cast<std::uint16_t>(record[2] | (record[3] << 8));
		map.object_id[i] = static_cast<std::uint16_t>(record[4] | (record[5] << 8));
		map.object_frame[i] = static_cast<std::uint16_t>(record[6] | (record[7] << 8));
		map.attributes[i] = record[8];
	}

	log::info("loaded {} ({}x{} tiles) from {}", map.name, map.width, map.height,
	          path.filename().string());
	return map;
}

std::vector<amd_entry> scan_mapdata(const std::filesystem::path& directory)
{
	std::vector<amd_entry> entries;
	if (!std::filesystem::is_directory(directory))
	{
		log::warning("map data directory not found: {}", directory.string());
		return entries;
	}

	for (const auto& dir_entry : std::filesystem::directory_iterator(directory))
	{
		if (!dir_entry.is_regular_file()) continue;
		if (lowercase(dir_entry.path().extension().string()) != ".amd") continue;

		std::ifstream file(dir_entry.path(), std::ios::binary);
		std::array<char, header_size> raw_header{};
		file.read(raw_header.data(), raw_header.size());
		if (file.gcount() != static_cast<std::streamsize>(header_size))
		{
			log::warning("skipping truncated map file: {}", dir_entry.path().filename().string());
			continue;
		}

		try
		{
			const amd_header header = parse_header(raw_header, dir_entry.path());
			amd_entry entry;
			entry.name = lowercase(dir_entry.path().stem().string());
			entry.path = dir_entry.path();
			entry.width = header.width;
			entry.height = header.height;
			entries.push_back(std::move(entry));
		}
		catch (const std::exception& error)
		{
			log::warning("skipping map file: {}", error.what());
		}
	}

	std::ranges::sort(entries, {}, &amd_entry::name);
	log::info("map data scan: {} maps in {}", entries.size(), directory.string());
	return entries;
}

} // namespace hb::tools::mapedit
