#include "server/scripts/script_state.h"

#include "server/scripts/script_entry.h"

#include "shared/util/config.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <algorithm>
#include <charconv>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace hb::server::scripts
{

	namespace
	{

		// A durable id as a state file keys it (JSON keys are text); nullopt for anything but a whole number.
		[[nodiscard]] std::optional<std::uint64_t> durable_id_of(std::string_view key)
		{
			std::uint64_t value = 0;
			const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), value);
			if (error != std::errc{} || end != key.data() + key.size())
			{
				return std::nullopt;
			}
			return value;
		}

		[[nodiscard]] bool is_shared_instance(const script_entry& entry, const instance_key& key)
		{
			return entry.type() == script_type::world && key.durable_id == 0;
		}

		// The kinds whose instances are keyed by a creature's durable id; map, item and world state is left as it is.
		[[nodiscard]] bool is_creature_keyed(const script_entry& entry)
		{
			return entry.type() == script_type::entity || entry.type() == script_type::behavior ||
			       entry.type() == script_type::entity_modifier;
		}

	} // namespace

	script_state_store::script_state_store() : m_writer([this](std::stop_token stop) { writer_loop(stop); })
	{
	}

	script_state_store::~script_state_store()
	{
		m_writer.request_stop();
		m_wake.notify_all();
		if (m_writer.joinable())
		{
			m_writer.join();
		}
	}

	std::filesystem::path script_state_store::file_of(const script_entry& entry) const
	{
		return m_directory / (entry.file_stem() + std::string(state_extension));
	}

	void script_state_store::open(const std::filesystem::path& directory, std::span<script_entry* const> entries)
	{
		m_directory = directory;
		m_entries.assign(entries.begin(), entries.end());
		std::error_code code;
		std::filesystem::create_directories(directory, code);
		if (code)
		{
			log::error("scripts: cannot create the state folder {} ({}) - no script state is kept through a reboot",
			           directory.string(), code.message());
		}
		for (const script_entry* entry : m_entries)
		{
			const std::filesystem::path file = file_of(*entry);
			if (std::filesystem::exists(file, code))
			{
				read_file(*entry, file);
			}
		}
		remove_orphans(entries);
		m_open = true;
	}

	void script_state_store::read_file(const script_entry& entry, const std::filesystem::path& file)
	{
		std::ifstream in(file, std::ios::binary);
		const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		// The file exists, so the next write replaces it even when it has nothing left to keep.
		m_written[entry.file_stem()] = hb::shared::util::fnv1a_64(bytes);
		std::string fault;
		nlohmann::json document;
		try
		{
			document = nlohmann::json::parse(bytes, nullptr, true, true);
		}
		catch (const std::exception& error)
		{
			fault = std::format("not valid JSON - {}", error.what());
		}
		const auto instances = document.is_object() ? document.find(instances_key) : document.end();
		if (fault.empty() && !document.is_object())
		{
			fault = "the file must hold one JSON object";
		}
		else if (fault.empty() && instances != document.end() && !instances->is_object())
		{
			fault = std::format("'{}' must be an object keyed by durable id", instances_key);
		}
		std::unordered_map<std::uint64_t, nlohmann::json> saved;
		if (fault.empty() && instances != document.end())
		{
			for (const auto& [key, state] : instances->items())
			{
				const std::optional<std::uint64_t> id = durable_id_of(key);
				if (!id.has_value())
				{
					fault = std::format("'{}' holds '{}', which is not a durable id", instances_key, key);
					break;
				}
				saved.emplace(*id, state);
			}
		}
		if (!fault.empty())
		{
			log::warning("script {}: its state file {} is broken ({}) - its instances start fresh",
			             entry.file_stem(), file.filename().string(), fault);
			return;
		}
		if (const auto shared = document.find(shared_key); shared != document.end())
		{
			m_saved_shared[entry.file_stem()] = *shared;
		}
		if (entry.type() == script_type::entity_modifier)
		{
			std::size_t contested = 0;
			for (const auto& [id, state] : saved)
			{
				if (id > std::numeric_limits<std::uint32_t>::max())
				{
					continue;
				}
				const bool taken = !m_saved_modifiers
					                    .emplace(static_cast<std::uint32_t>(id), static_cast<entity_modifier_id>(entry.id()))
					                    .second;
				contested += taken ? 1 : 0;
			}
			if (contested != 0)
			{
				log::warning("script {}: {} creature(s) in its state file already carry another modifier's - each keeps "
				             "the first",
				             entry.file_stem(), contested);
			}
		}
		m_saved[entry.file_stem()] = std::move(saved);
	}

	void script_state_store::remove_orphans(std::span<script_entry* const> entries) const
	{
		std::error_code code;
		std::vector<std::filesystem::path> orphans;
		for (const std::filesystem::directory_entry& item : std::filesystem::directory_iterator(m_directory, code))
		{
			const std::string name = item.path().filename().string();
			if (!item.is_regular_file(code) || !name.ends_with(state_extension))
			{
				continue;
			}
			const std::string stem = name.substr(0, name.size() - state_extension.size());
			const bool owned = std::any_of(entries.begin(), entries.end(), [&stem](const script_entry* entry)
			                               { return entry->file_stem() == stem; });
			if (!owned)
			{
				orphans.push_back(item.path());
			}
		}
		for (const std::filesystem::path& orphan : orphans)
		{
			std::filesystem::remove(orphan, code);
			if (code)
			{
				log::warning("scripts: could not delete the stale state file {} ({})", orphan.string(), code.message());
			}
		}
	}

	void script_state_store::prune_unmatched(const std::unordered_map<const script_entry*, stem_document>& documents)
	{
		std::unordered_set<std::uint64_t> live_modifier_ids;
		for (const script_entry* entry : m_entries)
		{
			if (!is_creature_keyed(*entry))
			{
				continue;
			}
			const auto document = documents.find(entry);
			if (entry->type() == script_type::entity_modifier && document != documents.end())
			{
				for (const auto& item : document->second.instances.items())
				{
					const std::optional<std::uint64_t> id = durable_id_of(item.key());
					if (id.has_value())
					{
						live_modifier_ids.insert(*id);
					}
				}
			}
			const auto saved = m_saved.find(entry->file_stem());
			if (saved == m_saved.end())
			{
				continue;
			}
			std::erase_if(saved->second,
			              [&document, &documents](const auto& item)
			              {
				              return document == documents.end() ||
				                     !document->second.instances.contains(std::to_string(item.first));
			              });
		}
		std::erase_if(m_saved_modifiers, [&live_modifier_ids](const auto& item)
		              { return !live_modifier_ids.contains(item.first); });
	}

	const nlohmann::json* script_state_store::saved_state(const script_entry& entry, std::uint64_t durable_id) const
	{
		if (is_shared_instance(entry, {.durable_id = durable_id, .persisted = true}))
		{
			const auto shared = m_saved_shared.find(entry.file_stem());
			return shared != m_saved_shared.end() ? &shared->second : nullptr;
		}
		const auto stem = m_saved.find(entry.file_stem());
		if (stem == m_saved.end())
		{
			return nullptr;
		}
		const auto found = stem->second.find(durable_id);
		// A modifier's empty entry only records the creature it is on: no state to hand over.
		if (found == stem->second.end() || (found->second.is_object() && found->second.empty()))
		{
			return nullptr;
		}
		return &found->second;
	}

	std::optional<entity_modifier_id> script_state_store::saved_modifier(std::uint32_t creature_guid) const
	{
		const auto found = m_saved_modifiers.find(creature_guid);
		if (found == m_saved_modifiers.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	void script_state_store::modifier_assigned([[maybe_unused]] const script_entry& modifier,
	                                           [[maybe_unused]] std::uint32_t creature_guid)
	{
		m_modifier_pending = true;
	}

	void script_state_store::step(double now, double interval_seconds)
	{
		if (!m_open)
		{
			return;
		}
		if (m_last_write_seconds == 0.0)
		{
			m_last_write_seconds = now; // the first write is one interval in
		}
		if (m_modifier_pending)
		{
			m_modifier_pending = false;
			if (m_modifier_due_seconds == 0.0)
			{
				m_modifier_due_seconds = now + modifier_write_debounce_seconds;
			}
		}
		const bool periodic = now - m_last_write_seconds >= interval_seconds;
		const bool modifier_due = m_modifier_due_seconds != 0.0 && now >= m_modifier_due_seconds;
		if (!periodic && !modifier_due)
		{
			return;
		}
		m_last_write_seconds = now;
		m_modifier_due_seconds = 0.0;
		static_cast<void>(serialize());
	}

	std::size_t script_state_store::serialize()
	{
		if (!m_open)
		{
			return 0;
		}
		std::unordered_map<const script_entry*, stem_document> documents;
		if (m_walks.saved_states)
		{
			m_walks.saved_states(
				[&documents](const script_entry& entry, const instance_key& key, const nlohmann::json& state)
			{
				stem_document& document = documents[&entry];
				if (is_shared_instance(entry, key))
				{
					document.shared = state;
					return;
				}
				document.instances[std::to_string(key.durable_id)] = state;
			});
		}
		if (m_walks.instances)
		{
			// A modifier is kept for every persisted creature it is on, whether or not it saves any state.
			m_walks.instances(
				[&documents](const script_entry& entry, const instance_key& key, [[maybe_unused]] const script& instance)
			{
				if (entry.type() != script_type::entity_modifier || !key.persisted)
				{
					return;
				}
				nlohmann::json& instances = documents[&entry].instances;
				const std::string id = std::to_string(key.durable_id);
				if (!instances.contains(id))
				{
					instances[id] = nlohmann::json::object();
				}
			});
		}

		if (!m_pruned)
		{
			m_pruned = true;
			prune_unmatched(documents);
		}

		std::vector<pending_write> writes;
		for (const script_entry* entry : m_entries)
		{
			const auto document = documents.find(entry);
			const bool keeps = document != documents.end() &&
			                   (!document->second.instances.empty() || !document->second.shared.is_null());
			const auto written = m_written.find(entry->file_stem());
			if (!keeps && written == m_written.end())
			{
				continue; // never had a file and nothing to keep: none is made
			}
			if (!keeps)
			{
				// It had a file and keeps nothing now: the file goes, rather than an empty one staying.
				m_written.erase(entry->file_stem());
				writes.push_back({.file = file_of(*entry), .content = {}, .remove = true});
				continue;
			}
			nlohmann::json out = nlohmann::json::object();
			if (keeps && !document->second.shared.is_null())
			{
				out[std::string(shared_key)] = document->second.shared;
			}
			out[std::string(instances_key)] = keeps ? document->second.instances : nlohmann::json::object();
			std::string content = out.dump(hb::shared::config::json_indent_spaces) + "\n";
			const std::uint64_t hash = hb::shared::util::fnv1a_64(content);
			if (written != m_written.end() && written->second == hash)
			{
				continue;
			}
			m_written[entry->file_stem()] = hash;
			writes.push_back({.file = file_of(*entry), .content = std::move(content)});
		}
		const std::size_t count = writes.size();
		if (count != 0)
		{
			{
				const std::scoped_lock lock(m_mutex);
				for (pending_write& write : writes)
				{
					m_queue.push_back(std::move(write));
				}
			}
			m_wake.notify_all();
		}
		return count;
	}

	void script_state_store::save_and_drain()
	{
		static_cast<void>(serialize());
		drain();
	}

	void script_state_store::drain()
	{
		std::unique_lock lock(m_mutex);
		m_idle.wait(lock, [this] { return m_queue.empty() && !m_writing; });
	}

	void script_state_store::writer_loop(std::stop_token stop)
	{
		while (true)
		{
			std::vector<pending_write> batch;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, stop, [this] { return !m_queue.empty(); });
				if (m_queue.empty())
				{
					return; // stopped, and nothing left to land
				}
				batch.swap(m_queue);
				m_writing = true;
			}
			for (const pending_write& write : batch)
			{
				write_one(write);
			}
			{
				const std::scoped_lock lock(m_mutex);
				m_writing = false;
			}
			m_idle.notify_all();
		}
	}

	void script_state_store::write_one(const pending_write& write)
	{
		if (write.remove)
		{
			std::error_code removed;
			std::filesystem::remove(write.file, removed);
			if (removed)
			{
				log::warning("scripts: could not delete the empty state file {} ({})", write.file.string(),
				             removed.message());
			}
			return;
		}
		std::filesystem::path temporary = write.file;
		temporary += temporary_extension;
		{
			std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
			out << write.content;
			out.flush();
			if (out.fail())
			{
				log::error("scripts: could not write {} - the last good state file stays", temporary.string());
				return;
			}
		}
		std::error_code code;
		std::filesystem::rename(temporary, write.file, code);
		if (code)
		{
			log::error("scripts: could not replace {} ({}) - the last good state file stays", write.file.string(),
			           code.message());
		}
	}

} // namespace hb::server::scripts
