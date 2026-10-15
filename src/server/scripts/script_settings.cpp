#include "server/scripts/script_settings.h"

#include "server/scripts/script_entry.h"

#include "shared/util/file_source.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace hb::server::scripts
{

	namespace
	{

		[[nodiscard]] std::optional<std::string> read_bytes(const std::filesystem::path& file)
		{
			return hb::shared::util::file_source::read_text(file); // the host's archive first, then the disk (HB-0568)
		}

		// Entity, behavior and modifier scripts run a creature filter step; a settings change may move it.
		[[nodiscard]] bool has_creature_filter(script_type type)
		{
			return type == script_type::entity || type == script_type::behavior ||
			       type == script_type::entity_modifier;
		}

	} // namespace

	std::filesystem::path script_settings_files::file_of(const std::filesystem::path& directory,
	                                                     const script_entry& entry)
	{
		return directory / (entry.file_stem() + std::string(settings_extension));
	}

	std::string script_settings_files::default_file_text(const script_entry& entry)
	{
		nlohmann::ordered_json defaults = entry.default_settings();
		if (const localization_block texts = entry.default_localization(); !texts.empty())
		{
			defaults[std::string(localization_key)] = texts;
		}
		return std::format("// {} - the settings of the {} script '{}', written from its code defaults because the "
		                   "file was missing.\n// Delete a key to return it to its code default. The server re-reads "
		                   "this file a few seconds after a save; a bad save disables the script until it is fixed.\n"
		                   "{}\n",
		                   entry.file_stem(), script_type_prefix(entry.type()), entry.name(),
		                   defaults.dump(hb::shared::config::json_indent_spaces));
	}

	std::vector<std::string> script_settings_files::unknown_keys(const nlohmann::json& document,
	                                                             const script_entry& entry)
	{
		std::vector<std::string> unknown;
		for (const auto& [key, value] : document.items())
		{
			if (key != localization_key && !entry.knows_settings_key(key))
			{
				unknown.push_back(key);
			}
		}
		return unknown;
	}

	bool script_settings_files::write_default(const script_entry& entry, const std::filesystem::path& file)
	{
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		out << default_file_text(entry);
		out.flush();
		if (out.fail())
		{
			log::error("script {}: could not write its default settings file {}", entry.file_stem(), file.string());
			return false;
		}
		return true;
	}

	bool script_settings_files::parse_localization(const nlohmann::json& document, localization_block& block,
	                                               std::string& fault)
	{
		block.clear();
		const auto found = document.find(localization_key);
		if (found == document.end())
		{
			return true;
		}
		if (!found->is_object())
		{
			fault = std::format("'{}' must be an object of locales", localization_key);
			return false;
		}
		for (const auto& [locale, texts] : found->items())
		{
			if (!texts.is_object())
			{
				fault = std::format("'{}.{}' must be an object of keys to text", localization_key, locale);
				return false;
			}
			std::map<std::string, std::string>& held = block[locale];
			for (const auto& [key, text] : texts.items())
			{
				if (!text.is_string())
				{
					fault = std::format("'{}.{}.{}' must be text", localization_key, locale, key);
					return false;
				}
				held.emplace(key, text.get<std::string>());
			}
		}
		return true;
	}

	bool script_settings_files::apply(script_entry& entry, const std::string& bytes, std::string& fault)
	{
		nlohmann::json document;
		try
		{
			// allow_exceptions=true, ignore_comments=true: the server config's reader
			document = nlohmann::json::parse(bytes, nullptr, true, true);
		}
		catch (const std::exception& error)
		{
			fault = std::format("not valid JSON - {}", error.what());
			return false;
		}
		if (!document.is_object())
		{
			fault = "the file must hold one JSON object";
			return false;
		}
		localization_block block;
		if (!parse_localization(document, block, fault))
		{
			return false;
		}
		try
		{
			if (!entry.read_settings(document, fault))
			{
				return false;
			}
		}
		catch (const std::exception& error)
		{
			fault = std::format("its settings reader threw: {}", error.what());
			return false;
		}
		m_strings.set_localization(entry.file_stem(), std::move(block));
		const std::vector<std::string> unknown = unknown_keys(document, entry);
		if (!unknown.empty())
		{
			std::string listed;
			for (const std::string& key : unknown)
			{
				if (!listed.empty())
				{
					listed += ", ";
				}
				listed += key;
			}
			log::warning("script {}: unknown settings key(s) {} - ignored", entry.file_stem(), listed);
		}
		return true;
	}

	std::uint64_t script_settings_files::open_one(script_entry& entry, const std::filesystem::path& file)
	{
		const bool in_memory = m_missing_mode == missing_file_mode::in_memory;
		const bool missing = !hb::shared::util::file_source::exists(file);
		if (missing && !in_memory)
		{
			static_cast<void>(write_default(entry, file));
		}
		// In memory, a missing file reads as the default text it would have been written as.
		std::optional<std::string> bytes =
			missing && in_memory ? std::optional<std::string>(default_file_text(entry)) : read_bytes(file);
		std::string fault = "the file cannot be read";
		if (bytes.has_value() && apply(entry, *bytes, fault))
		{
			return hb::shared::util::fnv1a_64(*bytes);
		}
		if (in_memory)
		{
			// Nothing is set aside or rewritten: the script runs on its code defaults.
			entry.reset_settings();
			if (missing)
			{
				// The code's own defaults refused: a script bug, not a file to fix (as the persisted path says).
				log::error("script {}: its own default settings are refused ({}) - running on the code defaults",
				           entry.file_stem(), fault);
			}
			else
			{
				log::warning("script {}: {} is bad ({}) - the script runs on its code defaults", entry.file_stem(),
				             file.filename().string(), fault);
			}
			return 0;
		}
		std::error_code code;
		// AT BOOT a bad file is set aside, one per script, and the script runs on its code defaults.
		std::filesystem::path bad = file;
		bad += bad_extension;
		std::filesystem::remove(bad, code);
		std::filesystem::rename(file, bad, code);
		log::warning("script {}: {} is bad ({}) - set aside as {}, the script runs on its code defaults from a fresh "
		             "default file",
		             entry.file_stem(), file.filename().string(), fault, bad.filename().string());
		entry.reset_settings();
		static_cast<void>(write_default(entry, file));
		bytes = read_bytes(file);
		std::string default_fault;
		if (!bytes.has_value() || !apply(entry, *bytes, default_fault))
		{
			// The code's own defaults refused: a script bug, not a file to fix. It still runs on them.
			entry.reset_settings();
			log::error("script {}: its own default settings are refused ({}) - running on the code defaults",
			           entry.file_stem(), default_fault);
		}
		return bytes.has_value() ? hb::shared::util::fnv1a_64(*bytes) : 0;
	}

	void script_settings_files::open(const std::filesystem::path& directory, std::span<script_entry* const> entries,
	                                 missing_file_mode mode)
	{
		m_directory = directory;
		m_missing_mode = mode;
		m_files.clear();
		std::error_code code;
		if (mode == missing_file_mode::write_default)
		{
			std::filesystem::create_directories(directory, code);
		}
		if (code)
		{
			log::error("scripts: cannot create the settings folder {} ({}) - every script runs on its code defaults",
			           directory.string(), code.message());
		}
		m_files.reserve(entries.size());
		for (script_entry* entry : entries)
		{
			const std::filesystem::path file = file_of(directory, *entry);
			const std::uint64_t hash = open_one(*entry, file);
			entry->set_enabled(true);
			// The watch is made after the boot's own writes, so they are not read again as a save.
			m_files.push_back(watched{.entry = entry,
			                          .file = file,
			                          .watch = hb::shared::config::file_watch({file}),
			                          .content_hash = hash});
		}
		m_open = true;
	}

	script_settings_files::poll_result script_settings_files::poll()
	{
		poll_result result;
		for (watched& item : m_files)
		{
			if (!item.watch.poll())
			{
				continue;
			}
			const std::optional<std::string> bytes = read_bytes(item.file);
			if (!bytes.has_value())
			{
				continue; // gone: the script keeps the settings it runs, until a file is saved again
			}
			const std::uint64_t hash = hb::shared::util::fnv1a_64(*bytes);
			if (hash == item.content_hash)
			{
				continue;
			}
			item.content_hash = hash;
			script_entry& entry = *item.entry;
			std::string fault;
			if (!apply(entry, *bytes, fault))
			{
				entry.set_enabled(false);
				log::error("script {} DISABLED: {}: {} - its creatures fall through to the next script down; the next "
				           "good save re-enables it",
				           entry.file_stem(), item.file.filename().string(), fault);
				continue;
			}
			if (!entry.enabled())
			{
				entry.set_enabled(true);
				log::info("script {} re-enabled: {} applied", entry.file_stem(), item.file.filename().string());
			}
			else
			{
				log::info("script {}: {} applied", entry.file_stem(), item.file.filename().string());
			}
			++result.applied;
			result.creature_filters_moved = result.creature_filters_moved || has_creature_filter(entry.type());
		}
		return result;
	}

} // namespace hb::server::scripts
