#include "server/scripts/script_strings.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <utility>

namespace hb::server::scripts
{

	void script_strings::set_localization(const std::string& stem, localization_block block)
	{
		for (const auto& [locale, texts] : block)
		{
			for (const auto& [key, text] : texts)
			{
				if (m_key_ids.contains({stem, key}))
				{
					continue;
				}
				const std::optional<std::uint16_t> id = assign({.stem = stem, .text = key, .raw = false});
				if (id.has_value())
				{
					m_key_ids.emplace(std::make_pair(stem, key), *id);
				}
			}
		}
		localization_block& held = m_blocks[stem];
		if (held != block)
		{
			held = std::move(block);
			m_dirty = true;
		}
	}

	std::optional<std::uint16_t> script_strings::resolve(const std::string& stem, std::string_view key_or_text)
	{
		const std::string text(key_or_text);
		if (block_holds(stem, text))
		{
			return key_id(stem, text);
		}
		if (const auto known = m_raw_ids.find(text); known != m_raw_ids.end())
		{
			return known->second;
		}
		std::size_t& interned = m_raw_counts[stem];
		if (interned >= raw_cap_per_script)
		{
			if (m_raw_cap_reported.insert(stem).second)
			{
				log::warning("script {}: past {} raw text strings - further new raw text is dropped (use keys from its "
				             "localization block, which never count)",
				             stem, raw_cap_per_script);
			}
			return std::nullopt;
		}
		const std::optional<std::uint16_t> id = assign({.stem = stem, .text = text, .raw = true});
		if (id.has_value())
		{
			++interned;
			m_raw_ids.emplace(text, *id);
		}
		return id;
	}

	std::optional<std::uint16_t> script_strings::key_id(const std::string& stem, const std::string& key) const
	{
		const auto found = m_key_ids.find({stem, key});
		if (found == m_key_ids.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	std::string script_strings::text_of(std::uint16_t id, const std::string& locale) const
	{
		if (id == no_string || id > m_entries.size())
		{
			return {};
		}
		const entry& item = m_entries[id - 1];
		if (item.raw)
		{
			return item.text;
		}
		const auto block = m_blocks.find(item.stem);
		if (block == m_blocks.end())
		{
			return item.text;
		}
		const auto texts = block->second.find(locale);
		if (texts == block->second.end())
		{
			return item.text;
		}
		const auto text = texts->second.find(item.text);
		return text != texts->second.end() ? text->second : item.text;
	}

	std::vector<std::uint8_t> script_strings::blob(const std::string& locale) const
	{
		std::vector<hb::shared::net::script_string_row> rows;
		rows.reserve(m_entries.size());
		for (std::size_t index = 0; index < m_entries.size(); ++index)
		{
			const auto id = static_cast<std::uint16_t>(index + 1);
			rows.push_back({.id = id, .text = text_of(id, locale)});
		}
		return hb::shared::net::serialize_script_strings_blob(rows);
	}

	void script_strings::mark_published()
	{
		m_published_through = static_cast<std::uint16_t>(m_entries.size());
		m_dirty = false;
	}

	std::optional<std::uint16_t> script_strings::assign(entry item)
	{
		if (m_entries.size() >= max_strings)
		{
			if (!m_full_reported)
			{
				m_full_reported = true;
				log::error("script strings: all {} ids are in use - no new script text can be shown until a restart",
				           max_strings);
			}
			return std::nullopt;
		}
		m_entries.push_back(std::move(item));
		m_dirty = true;
		return static_cast<std::uint16_t>(m_entries.size());
	}

	bool script_strings::block_holds(const std::string& stem, std::string_view key) const
	{
		const auto block = m_blocks.find(stem);
		if (block == m_blocks.end())
		{
			return false;
		}
		for (const auto& [locale, texts] : block->second)
		{
			if (texts.contains(std::string(key)))
			{
				return true;
			}
		}
		return false;
	}

} // namespace hb::server::scripts
