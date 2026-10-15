#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace hb::server
{
	class world_runtime;
}

namespace hb::shared::db
{
	class database;
	struct database_config;
}

namespace hb::demo
{

	// Where the booted world takes its players, and who the demo enters as.
	struct world_entry
	{
		std::string host;
		std::uint16_t game_port = 0;
		std::uint16_t interserver_port = 0;
		std::int64_t account_id = 0;
		std::int64_t character_id = 0;
		std::string character_name;
	};

	// The real world server inside the demo (HB-0568): app.cpp's boot over the snapshot database, the character made by
	// the shared character_creation, and world_runtime::run on a thread of its own, listening on loopback only.
	// ENTER ONCE: persistence is volatile (its saves never reach the snapshot), so the character is entered once per
	// run; a second preload would read it as it was created. The menu ends the run when the player leaves the world.
	class world_host
	{
	public:
		world_host() = default;
		world_host(const world_host&) = delete;
		world_host& operator=(const world_host&) = delete;
		~world_host();

		// Starts the boot thread; the entry is published once the world is about to run.
		void start();
		// The entry once the boot reached the run loop; nullopt while booting, or for good after a failed boot.
		[[nodiscard]] std::optional<world_entry> entry() const;
		[[nodiscard]] bool failed() const
		{
			return m_failed.load();
		}
		// Asks the run loop to stop and joins the thread.
		void stop();

		// The process's one host, set by main() for the menu screen; null before.
		[[nodiscard]] static world_host* current();
		static void set_current(world_host* host);

	private:
		static constexpr std::string_view config_file = "server/worldserver.json";
		static constexpr std::string_view demo_config_entry = "demo_config.json"; // in the vault's content.hba
		// demo_config known_spells: the whole spell book, or a new character's empty one (trim_snapshot.py reads the
		// same field and follows "all" only)
		static constexpr std::string_view every_spell = "all";
		static constexpr std::string_view no_spell = "none";

		// The snapshot connection's settings: the live schema names alone.
		[[nodiscard]] static std::optional<hb::shared::db::database_config> snapshot_settings();
		// The boot thread's body: app.cpp's run() from the config on, and then the run loop. Its exit code.
		int boot_and_run();
		// The demo's account and character, created as the login server would; false after logging.
		[[nodiscard]] bool create_demo_character(hb::shared::db::database& player,
		                                         hb::shared::db::database& world, world_entry& made) const;

		mutable std::mutex m_mutex;
		std::optional<world_entry> m_entry;
		hb::server::world_runtime* m_runtime = nullptr; // guarded by m_mutex; the run loop's, while it runs
		std::atomic<bool> m_failed = false;
		std::atomic<bool> m_stop_requested = false;
		std::thread m_thread;
	};

} // namespace hb::demo
