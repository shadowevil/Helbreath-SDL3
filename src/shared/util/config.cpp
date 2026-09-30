#include "shared/util/config.h"

#include "shared/util/log.h"

#include <fstream>

namespace hb::shared::config
{

	nlohmann::json load_or_create(const std::filesystem::path& config_file, const nlohmann::json& defaults)
	{
		if (!std::filesystem::exists(config_file))
		{
			std::ofstream out(config_file);
			out << defaults.dump(json_indent_spaces) << '\n';
			if (out.fail())
			{
				log::error("could not write default config: {}", config_file.string());
			}
			else
			{
				log::info("default config written: {}", config_file.string());
			}
			return defaults;
		}

		std::ifstream in(config_file);
		try
		{
			// allow_exceptions=true, ignore_comments=true
			nlohmann::json loaded = nlohmann::json::parse(in, nullptr, true, true);

			// fill any missing keys from defaults so new options arrive without breakage
			nlohmann::json merged = defaults;
			merged.merge_patch(loaded);
			log::info("config loaded: {}", config_file.filename().string());
			return merged;
		}
		catch (const std::exception& error)
		{
			log::error("config parse failed ({}): {} - using defaults", config_file.string(), error.what());
			return defaults;
		}
	}

} // namespace hb::shared::config
