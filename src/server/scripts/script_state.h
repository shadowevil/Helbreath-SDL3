#pragma once

#include "server/scripts/script_layers.h"

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// THE SCRIPT STATE FILES (HB-0395, plan creature_scripting sect. 5a and 2c): bin/server/scripts/metadata/
// <stem>.state.json, one per script with something to keep through a reboot - its instances' saved state keyed by
// durable id (a world script's one instance under "shared"), and for an entity modifier every persisted
// creature it is on. Read once at boot into the saved_state / saved_modifier lookups the host asks; written
// periodically, soon after a modifier lands on a persisted creature, and at a clean shutdown. The sim thread only
// serializes; a writer thread writes each file to a temporary file renamed over the old one, so a crash mid-write
// leaves the last good file.

namespace hb::server::scripts
{

	class script;
	class script_entry;

	class script_state_store final : public script_state_source
	{
	public:
		// The state folder, inside the scripts folder.
		static constexpr std::string_view directory_name = "metadata";
		static constexpr std::string_view state_extension = ".state.json";
		static constexpr std::string_view temporary_extension = ".tmp";
		static constexpr std::string_view instances_key = "instances";
		static constexpr std::string_view shared_key = "shared";
		// A modifier landing on a persisted creature is written this soon after, gathering the spawns around it.
		static constexpr double modifier_write_debounce_seconds = 1.0;

		// The two walks a write reads (script_host::for_each_saved_state / for_each_instance, or a test's own).
		using state_visitor = std::function<void(const script_entry&, const instance_key&, const nlohmann::json&)>;
		using instance_visitor = std::function<void(const script_entry&, const instance_key&, const script&)>;
		struct instance_walks
		{
			// Every persisted instance's non-null saved state, taken inside the framework's guard.
			std::function<void(const state_visitor&)> saved_states;
			// Every built instance: the modifiers' persisted creatures are read from it, state or none.
			std::function<void(const instance_visitor&)> instances;
		};

		script_state_store();
		~script_state_store() override;
		script_state_store(const script_state_store&) = delete;
		script_state_store& operator=(const script_state_store&) = delete;
		script_state_store(script_state_store&&) = delete;
		script_state_store& operator=(script_state_store&&) = delete;

		// The boot read of `directory` (created when missing) for every registered entry; a file naming no
		// registered script is deleted, silently. The store prunes the rest by itself: see prune_unmatched.
		void open(const std::filesystem::path& directory, std::span<script_entry* const> entries);
		[[nodiscard]] bool is_open() const { return m_open; }
		// What every write walks; set once by the owner (the world: its script host).
		void set_walks(instance_walks walks) { m_walks = std::move(walks); }

		// --- script_state_source ---
		[[nodiscard]] const nlohmann::json* saved_state(const script_entry& entry,
		                                                std::uint64_t durable_id) const override;
		[[nodiscard]] std::optional<entity_modifier_id> saved_modifier(std::uint32_t creature_guid) const override;
		void modifier_assigned(const script_entry& modifier, std::uint32_t creature_guid) override;

		// --- writes (sim thread) ---
		// The periodic and the debounced write, when due: serializes, and hands the changed files to the writer.
		void step(double now, double interval_seconds);
		// Serializes every script now; returns how many files changed and were handed to the writer.
		std::size_t serialize();
		// The clean shutdown: serialize, then wait until the writer has landed every file.
		void save_and_drain();
		// Blocks until the writer's queue is empty.
		void drain();

	private:
		struct pending_write
		{
			std::filesystem::path file;
			std::string content;
			bool remove = false; // delete `file` instead of writing it (a file with nothing left to keep)
		};

		// One script's file as a document; empty when it has nothing to keep.
		struct stem_document
		{
			nlohmann::json instances = nlohmann::json::object();
			nlohmann::json shared;
		};

		void read_file(const script_entry& entry, const std::filesystem::path& file);
		void remove_orphans(std::span<script_entry* const> entries) const;
		// The first write after boot knows which creatures exist (the walks): what was read for any other
		// creature-keyed id is dropped from memory, and the write leaves it out of the file.
		void prune_unmatched(const std::unordered_map<const script_entry*, stem_document>& documents);
		[[nodiscard]] std::filesystem::path file_of(const script_entry& entry) const;
		void writer_loop(std::stop_token stop);
		static void write_one(const pending_write& write);

		std::filesystem::path m_directory;
		std::vector<script_entry*> m_entries;
		instance_walks m_walks;
		// stem -> durable id -> saved state, and stem -> shared state, as read at boot.
		std::unordered_map<std::string, std::unordered_map<std::uint64_t, nlohmann::json>> m_saved;
		std::unordered_map<std::string, nlohmann::json> m_saved_shared;
		std::unordered_map<std::uint32_t, entity_modifier_id> m_saved_modifiers;
		// stem -> hash of the content last read or handed over: an unchanged file is not written again.
		std::unordered_map<std::string, std::uint64_t> m_written;
		double m_last_write_seconds = 0.0;
		bool m_modifier_pending = false;
		double m_modifier_due_seconds = 0.0;
		bool m_open = false;
		bool m_pruned = false; // the boot prune is done: it runs once, on the first write

		std::mutex m_mutex;
		std::condition_variable_any m_wake;
		std::condition_variable m_idle;
		std::vector<pending_write> m_queue;
		bool m_writing = false;
		std::jthread m_writer; // last: started after the state it reads, stopped first
	};

} // namespace hb::server::scripts
