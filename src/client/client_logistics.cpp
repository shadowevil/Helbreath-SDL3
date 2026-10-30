#include "client_logistics.h"

#include "character_profile.h" // move_aside_as_bad
#include "client_config.h" // parse_with_comments
#include "emoji_store.h"
#include "rich_text.h"     // emoji_delimiter, is_shortcode_char

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace hb::client::client_logistics
{

	namespace
	{
		constexpr std::string_view emoji_section = "emoji_usage";
		constexpr std::string_view key_last_used = "last_used";
		constexpr std::string_view key_counts = "counts";
		constexpr std::string_view key_count = "count";
		constexpr std::string_view key_stamp = "stamp";
		// a counter never wraps: a loaded value is clamped into [0, this]
		constexpr std::int64_t max_count = std::numeric_limits<std::int32_t>::max();
		constexpr std::size_t max_shortcode_length = 64; // longer is not a shortcode, so a hand-edit is dropped

		struct emoji_use
		{
			std::int64_t count = 0;
			std::int64_t stamp = 0; // the use order: higher = more recent
		};

		struct logistics_state
		{
			std::filesystem::path path;
			std::filesystem::path directory; // the client data folder, for the files beside favorite_emoji.json
			std::unordered_map<std::string, emoji_use> emoji;
			std::string last_used;
			std::int64_t next_stamp = 1;
			std::vector<std::string> pending_picks; // picked, counted, not yet sent
		};

		logistics_state& state()
		{
			static logistics_state instance;
			return instance;
		}

		bool valid_shortcode(std::string_view text)
		{
			return !text.empty() && text.size() <= max_shortcode_length &&
			       std::all_of(text.begin(), text.end(), [](char c) { return rich_text::is_shortcode_char(c); });
		}

		std::int64_t clamped_int(const nlohmann::json& node, std::string_view key)
		{
			const auto found = node.find(std::string(key));
			if (found == node.end() || !found->is_number_integer())
			{
				return 0;
			}
			return std::clamp(found->get<std::int64_t>(), std::int64_t{0}, max_count);
		}

		void read_emoji(const nlohmann::json& section)
		{
			logistics_state& s = state();
			if (!section.is_object())
			{
				return;
			}
			if (const auto counts = section.find(std::string(key_counts)); counts != section.end() && counts->is_object())
			{
				for (const auto& [shortcode, entry] : counts->items())
				{
					if (!valid_shortcode(shortcode) || !entry.is_object())
					{
						hb::log::warning("favorite_emoji.json: skipped emoji entry '{}'", shortcode);
						continue;
					}
					const emoji_use use{clamped_int(entry, key_count), clamped_int(entry, key_stamp)};
					if (use.count <= 0)
					{
						continue;
					}
					s.emoji[shortcode] = use;
					s.next_stamp = std::max(s.next_stamp, use.stamp + 1);
				}
			}
			if (const auto last = section.find(std::string(key_last_used)); last != section.end() && last->is_string())
			{
				const std::string text = last->get<std::string>();
				if (valid_shortcode(text))
				{
					s.last_used = text;
				}
			}
		}

		void save()
		{
			logistics_state& s = state();
			if (s.path.empty())
			{
				return;
			}
			nlohmann::json counts = nlohmann::json::object();
			for (const auto& [shortcode, use] : s.emoji)
			{
				counts[shortcode] = {{std::string(key_count), use.count}, {std::string(key_stamp), use.stamp}};
			}
			nlohmann::json document = nlohmann::json::object();
			document[std::string(emoji_section)] = {{std::string(key_last_used), s.last_used},
			                                        {std::string(key_counts), std::move(counts)}};
			std::string error;
			if (!hb::shared::config::write_authored_json_atomic(s.path, document, error))
			{
				hb::log::warning("could not write {}: {}", s.path.string(), error);
			}
		}

		void count_use(std::string_view shortcode)
		{
			logistics_state& s = state();
			emoji_use& use = s.emoji[std::string(shortcode)];
			use.count = std::min(use.count + 1, max_count);
			use.stamp = s.next_stamp++;
			s.last_used = std::string(shortcode);
		}
	} // namespace

	void load(const std::filesystem::path& data_directory)
	{
		logistics_state& s = state();
		s = logistics_state{};
		s.directory = data_directory;
		s.path = data_directory / file_name;
		std::ifstream file(s.path);
		if (!file.is_open())
		{
			return; // no bookkeeping yet
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(file);
			if (const auto emoji = document.find(std::string(emoji_section)); emoji != document.end())
			{
				read_emoji(*emoji);
			}
		}
		catch (const std::exception& error)
		{
			file.close(); // Windows will not rename an open file
			// kept aside, never overwritten by the next save, so its counts can be recovered by hand
			std::error_code move_failure;
			const std::filesystem::path kept = character_profile::move_aside_as_bad(s.path, move_failure);
			hb::log::warning("favorite_emoji.json unreadable ({}); kept as {}, starting empty", error.what(),
			                 move_failure ? s.path.string() + " (could not move: " + move_failure.message() + ")"
			                              : kept.string());
			if (move_failure)
			{
				s.path.clear(); // a file we could not move aside is never overwritten: saves are off this session
			}
		}
	}

	void emoji_picked(std::string_view shortcode, bool chat_line)
	{
		if (!valid_shortcode(shortcode))
		{
			return;
		}
		count_use(shortcode);
		if (chat_line)
		{
			state().pending_picks.emplace_back(shortcode);
		}
		save();
	}

	void emoji_line_sent(std::string_view line)
	{
		logistics_state& s = state();
		bool changed = false;
		// every declared ":code:" in the line, left to right
		std::size_t open = line.find(rich_text::emoji_delimiter);
		while (open != std::string_view::npos)
		{
			const std::size_t close = line.find(rich_text::emoji_delimiter, open + 1);
			if (close == std::string_view::npos)
			{
				break;
			}
			const std::string_view code = line.substr(open + 1, close - open - 1);
			if (!valid_shortcode(code) || emoji_store::codepoint_for(code) == 0)
			{
				open = close; // that colon may open the next code
				continue;
			}
			const auto picked = std::find(s.pending_picks.begin(), s.pending_picks.end(), code);
			if (picked != s.pending_picks.end())
			{
				s.pending_picks.erase(picked); // counted when it was picked
			}
			else
			{
				count_use(code);
				changed = true;
			}
			open = line.find(rich_text::emoji_delimiter, close + 1);
		}
		s.pending_picks.clear(); // a pick deleted before the send stays counted once, never again
		if (changed)
		{
			save();
		}
	}

	void forget_emoji_picks()
	{
		state().pending_picks.clear(); // a pick into a command line never discounts a later chat line
	}

	std::vector<std::string> pinned_emoji(std::size_t top_count)
	{
		const logistics_state& s = state();
		std::vector<std::string> pins;
		if (!s.last_used.empty() && emoji_store::codepoint_for(s.last_used) != 0)
		{
			pins.push_back(s.last_used);
		}
		std::vector<std::pair<std::string, emoji_use>> ranked;
		for (const auto& [shortcode, use] : s.emoji)
		{
			if (shortcode != s.last_used && emoji_store::codepoint_for(shortcode) != 0)
			{
				ranked.emplace_back(shortcode, use);
			}
		}
		std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b)
		{
			return a.second.count != b.second.count ? a.second.count > b.second.count : a.second.stamp > b.second.stamp;
		});
		for (std::size_t i = 0; i < ranked.size() && i < top_count; ++i)
		{
			pins.push_back(ranked[i].first);
		}
		return pins;
	}

	const std::filesystem::path& client_data_directory()
	{
		return state().directory;
	}

} // namespace hb::client::client_logistics
