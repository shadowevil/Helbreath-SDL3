#include "lang.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <string>
#include <unordered_set>

namespace hb::client::lang
{
	// A free-function API (lang.h), so the table and its parse helper have no class to belong to.
	namespace
	{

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

	bool load(std::span<const std::uint8_t> bytes)
	{
		if (bytes.empty())
		{
			log::error("language file: no lang.json data in the archive set");
			return false;
		}
		try
		{
			return populate(client_config::parse_with_comments(bytes.begin(), bytes.end()),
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

	std::string localized(std::string_view id)
	{
		return std::string(get(id));
	}

	void inject(std::string& text, std::string_view key, std::string_view value)
	{
		for (std::size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size()))
		{
			text.replace(at, key.size(), value);
		}
	}

	std::string fill(std::string_view pattern, std::span<const std::string_view> arguments)
	{
		std::string out;
		out.reserve(pattern.size());
		constexpr std::size_t decimal_base = 10; // "{12}" names argument twelve
		std::size_t next = 0; // the argument the next "{}" takes
		for (std::size_t at = 0; at < pattern.size(); ++at)
		{
			const char character = pattern[at];
			const bool doubled = at + 1 < pattern.size() && pattern[at + 1] == character;
			if ((character == '{' || character == '}') && doubled)
			{
				out += character; // "{{" / "}}": one literal brace
				++at;
				continue;
			}
			const std::size_t close = character == '{' ? pattern.find('}', at) : std::string_view::npos;
			if (close == std::string_view::npos)
			{
				out += character;
				continue;
			}
			const std::string_view inside = pattern.substr(at + 1, close - at - 1);
			std::size_t index = next;
			bool numbered = !inside.empty();
			if (numbered)
			{
				index = 0;
				for (const char digit : inside)
				{
					if (digit < '0' || digit > '9')
					{
						numbered = false;
						break;
					}
					index = index * decimal_base + static_cast<std::size_t>(digit - '0');
				}
				if (!numbered)
				{
					out += character; // not a placeholder ("{text}" belongs to inject callers)
					continue;
				}
			}
			else
			{
				++next;
			}
			if (index >= arguments.size())
			{
				out.append(pattern.substr(at, close - at + 1)); // no such argument: left as written
			}
			else
			{
				out.append(arguments[index]);
			}
			at = close;
		}
		return out;
	}

	std::string format(std::string_view id, std::initializer_list<std::string_view> arguments)
	{
		return fill(get(id), std::span<const std::string_view>(arguments.begin(), arguments.size()));
	}

	std::string fraction(std::int64_t numerator, std::int64_t denominator)
	{
		return format("world.fraction", {std::to_string(numerator), std::to_string(denominator)});
	}

} // namespace hb::client::lang
