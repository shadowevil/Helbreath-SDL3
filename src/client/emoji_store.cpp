#include "emoji_store.h"

#include "asset_archives.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hb::client::emoji_store
{
	// A free-function API (emoji_store.h), not a class, so this storage and these helpers have no class to
	// be private members/methods of; the anonymous namespace is their only encapsulation.
	namespace
	{

		constexpr std::string_view data_entry = "data/emoji.json";
		// Codepoints run to U+10FFFF; anything above is not Unicode at all, whatever the hex says.
		constexpr int max_codepoint = 0x10FFFF;
		// Hex is 1..6 digits: fewer is empty, more cannot be a codepoint even before the range check.
		constexpr std::size_t max_hex_digits = 6;

		// transparent hashing lets codepoint_for look up a string_view without allocating a key string -
		// chat substitution runs it per candidate token in every line
		struct string_hash
		{
			using is_transparent = void;

			[[nodiscard]] std::size_t operator()(std::string_view text) const noexcept
			{
				return std::hash<std::string_view>{}(text);
			}
		};

		struct emoji_table
		{
			std::vector<shortcode_entry> entries;                                                // file order
			std::unordered_map<std::string, int, string_hash, std::equal_to<>> by_shortcode;
			std::vector<int> baked;                                                              // sorted, deduped, capped
		};

		emoji_table& store()
		{
			static emoji_table data;
			return data;
		}

		// The lexical rule the future chat parser relies on to spot ":name:" in a line: lowercase ASCII
		// letters, digits and underscores, nothing else. Anything looser and the parser could not tell a
		// shortcode from an emoticon or a URL.
		[[nodiscard]] bool is_legal_shortcode(std::string_view shortcode)
		{
			if (shortcode.empty())
			{
				return false;
			}
			return std::all_of(shortcode.begin(), shortcode.end(), [](char character)
			{
				return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9')
				       || character == '_';
			});
		}

		// Parses an uppercase (or lowercase - both are accepted, only the authored style is fixed) hex
		// codepoint string. Deliberately hand-rolled rather than std::stoi: this must never throw, and a
		// stray "0x" prefix or trailing text has to be a rejection rather than a silent partial parse.
		[[nodiscard]] bool parse_codepoint(std::string_view text, int& out)
		{
			if (text.empty() || text.size() > max_hex_digits)
			{
				return false;
			}
			int value = 0;
			for (const char character : text)
			{
				int digit = 0;
				if (character >= '0' && character <= '9')
				{
					digit = character - '0';
				}
				else if (character >= 'A' && character <= 'F')
				{
					digit = character - 'A' + 10;
				}
				else if (character >= 'a' && character <= 'f')
				{
					digit = character - 'a' + 10;
				}
				else
				{
					return false;
				}
				value = value * 16 + digit;
			}
			if (value <= 0 || value > max_codepoint)
			{
				return false;
			}
			out = value;
			return true;
		}

		// Fills the table from an already-parsed document. Every rejection logs and is skipped, so one bad
		// line costs exactly that line.
		bool populate(const nlohmann::json& document, emoji_table& data)
		{
			if (!document.is_object())
			{
				log::error("emoji: {} is not a shortcode -> codepoint object", data_entry);
				return false;
			}
			for (const auto& [shortcode, value] : document.items())
			{
				if (!is_legal_shortcode(shortcode))
				{
					log::warning("emoji: shortcode '{}' is not lowercase ascii/digits/underscore - skipped",
					             shortcode);
					continue;
				}
				if (!value.is_string())
				{
					log::warning("emoji: '{}' has a non-string codepoint - skipped (expected a hex string)",
					             shortcode);
					continue;
				}
				const std::string hex = value.get<std::string>();
				int codepoint = 0;
				if (!parse_codepoint(hex, codepoint))
				{
					log::warning("emoji: '{}' has an unusable codepoint '{}' - skipped", shortcode, hex);
					continue;
				}
				if (data.by_shortcode.contains(shortcode))
				{
					log::warning("emoji: duplicate shortcode '{}' - keeping the first", shortcode);
					continue;
				}
				data.by_shortcode.emplace(shortcode, codepoint);
				data.entries.push_back(shortcode_entry{shortcode, codepoint});
			}

			// The bake list: deduplicated (two shortcodes may share a glyph) and sorted, which is also what
			// font's sparse constructor wants. Capping AFTER the sort keeps the kept set stable across
			// re-orderings of the data file rather than dependent on authoring order.
			data.baked.reserve(data.entries.size());
			for (const shortcode_entry& entry : data.entries)
			{
				data.baked.push_back(entry.codepoint);
			}
			std::sort(data.baked.begin(), data.baked.end());
			data.baked.erase(std::unique(data.baked.begin(), data.baked.end()), data.baked.end());
			if (data.baked.size() > max_baked_emoji)
			{
				log::warning("emoji: {} distinct codepoint(s) declared, baking the first {} - a colour atlas "
				             "of the whole set would be enormous", data.baked.size(), max_baked_emoji);
				data.baked.resize(max_baked_emoji);
			}
			log::info("emoji: loaded {} shortcode(s), {} codepoint(s) baked", data.entries.size(),
			          data.baked.size());
			return !data.entries.empty();
		}

	} // namespace

	bool load(const asset_archives& archives)
	{
		emoji_table& data = store();
		data.entries.clear();
		data.by_shortcode.clear();
		data.baked.clear();
		const std::vector<std::uint8_t> bytes = archives.read_data(data_entry);
		if (bytes.empty())
		{
			log::error("emoji: no {} in the archive set - the client runs without emoji", data_entry);
			return false;
		}
		try
		{
			// ignore_comments: emoji.json is authored by hand and groups its entries under // section
			// headings, exactly like lang.json and the sound manifests.
			return populate(nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, true, true), data);
		}
		catch (const std::exception& error)
		{
			log::error("emoji: {} parse failed: {}", data_entry, error.what());
			return false;
		}
	}

	int codepoint_for(std::string_view shortcode)
	{
		const emoji_table& data = store();
		const auto found = data.by_shortcode.find(shortcode);
		return found != data.by_shortcode.end() ? found->second : 0;
	}

	std::span<const shortcode_entry> entries()
	{
		return store().entries;
	}

	std::span<const int> baked_codepoints()
	{
		return store().baked;
	}

	std::size_t size()
	{
		return store().entries.size();
	}

} // namespace hb::client::emoji_store
