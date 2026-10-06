#include "client_config.h"

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <fstream>
#include <string>
#include <utility>

namespace hb::client::client_config
{

	bool save_section(const std::filesystem::path& config_path, std::string_view section_name, nlohmann::json section)
	{
		nlohmann::json document = nlohmann::json::object();
		{
			std::ifstream existing(config_path);
			if (existing.is_open())
			{
				try
				{
					document = parse_with_comments(existing);
				}
				catch (const std::exception&)
				{
					document = nlohmann::json::object(); // a corrupt file is replaced, not appended to
				}
			}
		}
		document[std::string(section_name)] = std::move(section);

		std::ofstream file(config_path);
		if (!file.is_open())
		{
			log::warning("could not write client config to {}", config_path.string());
			return false;
		}
		file << document.dump(hb::shared::config::json_indent_spaces) << '\n';
		return true;
	}

} // namespace hb::client::client_config
