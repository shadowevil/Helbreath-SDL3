#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::tools::mapedit
{

// One static gate from the server-side per-map .txt config (teleport-loc records).
struct teleport_link
{
	std::string source_map;
	int source_x = 0;
	int source_y = 0;
	std::string destination_map;
	int destination_x = 0;
	int destination_y = 0;
};

// How connected a map is in the original world graph - drives the island badges.
struct map_connectivity
{
	int inbound = 0;
	int outbound = 0;
};

struct teleport_data
{
	std::vector<teleport_link> links;
	std::unordered_map<std::string, map_connectivity> connectivity;

	// no static teleport in OR out: events/GM only - a genuine island in the original
	bool is_isolated(const std::string& map_name) const
	{
		const auto it = connectivity.find(map_name);
		return it == connectivity.end() || (it->second.inbound == 0 && it->second.outbound == 0);
	}
};

// Parses teleport-loc records from every per-map .txt in the server map directory
// (field order verified: srcX srcY destMap destX destY dir; docs/analysis/refined/
// asset-formats.md, section 1.4).
teleport_data parse_teleports(const std::filesystem::path& mapdata_directory);

} // namespace hb::tools::mapedit
