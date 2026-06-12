#include "lang.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace hb::client::lang
{
namespace
{

constexpr std::string_view default_locale = "enUS";

std::unordered_map<std::string, std::string>& get_table()
{
	static std::unordered_map<std::string, std::string> table;
	return table;
}

std::unordered_set<std::string>& get_reported()
{
	static std::unordered_set<std::string> reported;
	return reported;
}

} // namespace

bool load(const std::filesystem::path& lang_file)
{
	std::ifstream file(lang_file);
	if (!file.is_open())
	{
		log::error("language file not found: {}", lang_file.string());
		return false;
	}
	try
	{
		const nlohmann::json document = nlohmann::json::parse(file);
		auto& table = get_table();
		table.clear();
		for (const auto& [id, locales] : document.items())
		{
			if (locales.contains(default_locale))
			{
				table[id] = locales.at(default_locale).get<std::string>();
			}
		}
		log::info("language loaded: {} string(s) from {}", table.size(), lang_file.filename().string());
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("language file parse failed: {}", error.what());
		return false;
	}
}

std::string_view get(std::string_view id)
{
	const auto& table = get_table();
	const auto found = table.find(std::string{id});
	if (found != table.end())
	{
		return found->second;
	}
	if (get_reported().insert(std::string{id}).second)
	{
		log::warning("missing language id: {} (showing the id itself)", id);
	}
	return id;
}

} // namespace hb::client::lang
