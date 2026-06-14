#include "teleports.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace hb::tools::mapedit
{

namespace
{

std::string lowercase(std::string text)
{
	std::ranges::transform(text, text.begin(),
	                       [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
	return text;
}

} // namespace

teleport_data parse_teleports(const std::filesystem::path& mapdata_directory)
{
	teleport_data data;
	if (!std::filesystem::is_directory(mapdata_directory))
	{
		log::warning("teleport scan: directory not found: {}", mapdata_directory.string());
		return data;
	}

	for (const auto& dir_entry : std::filesystem::directory_iterator(mapdata_directory))
	{
		if (!dir_entry.is_regular_file()) continue;
		if (lowercase(dir_entry.path().extension().string()) != ".txt") continue;

		const std::string source_map = lowercase(dir_entry.path().stem().string());
		std::ifstream file(dir_entry.path());
		std::string line;
		while (std::getline(file, line))
		{
			// strip comments, then tokenize with the original's separators
			const std::size_t comment = line.find("//");
			if (comment != std::string::npos) line.erase(comment);
			for (char& letter : line)
			{
				if (letter == '=' || letter == ',' || letter == '\t') letter = ' ';
			}

			std::istringstream tokens(line);
			std::string keyword;
			tokens >> keyword;
			if (keyword != "teleport-loc") continue;

			teleport_link link;
			std::string destination;
			if (!(tokens >> link.source_x >> link.source_y >> destination
			             >> link.destination_x >> link.destination_y))
			{
				log::warning("{}: malformed teleport-loc record", dir_entry.path().filename().string());
				continue;
			}
			link.source_map = source_map;
			link.destination_map = lowercase(destination);

			data.connectivity[link.source_map].outbound++;
			data.connectivity[link.destination_map].inbound++;
			data.links.push_back(std::move(link));
		}
	}

	log::info("teleport scan: {} links across {} maps", data.links.size(), data.connectivity.size());
	return data;
}

} // namespace hb::tools::mapedit
