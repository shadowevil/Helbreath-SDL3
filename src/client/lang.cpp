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

		// transparent hashing lets get() look up a string_view without allocating a
		// key string - get() runs many times per rendered frame
		struct string_hash
		{
			using is_transparent = void;

			[[nodiscard]] std::size_t operator()(std::string_view text) const noexcept
			{
				return std::hash<std::string_view>{}(text);
			}
		};

		using string_table = std::unordered_map<std::string, std::string, string_hash, std::equal_to<>>;

		string_table& get_table()
		{
			static string_table table;
			return table;
		}

		std::unordered_set<std::string>& get_reported()
		{
			static std::unordered_set<std::string> reported;
			return reported;
		}

		// Fills the string table from an already-parsed document. source_label is only for the summary log.
		bool populate(const nlohmann::json& document, std::string_view source_label)
		{
			auto& table = get_table();
			table.clear();
			for (const auto& [id, locales] : document.items())
			{
				if (locales.contains(default_locale))
				{
					table[id] = locales.at(default_locale).get<std::string>();
				}
			}
			log::info("language loaded: {} string(s) from {}", table.size(), source_label);
			return true;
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
			// ignore_comments: lang.json is authored by hand and groups several hundred ids, so it carries
			// // section headings. Matches how the other authored data files are read (sound_catalog).
			return populate(nlohmann::json::parse(file, nullptr, true, true), lang_file.filename().string());
		}
		catch (const std::exception& error)
		{
			log::error("language file parse failed: {}", error.what());
			return false;
		}
	}

	bool load(std::span<const std::uint8_t> bytes)
	{
		if (bytes.empty())
		{
			log::error("language file: no lang.json data in the archive set");
			return false;
		}
		try
		{
			return populate(nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, true, true),
			                "lang.json (archive)");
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
		const auto found = table.find(id);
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
