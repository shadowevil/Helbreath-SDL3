#include "world_host.h"

#include "db/snapshot_store.h"
#include "demo_commands.h"
#include "vault/vault.h"

#include "server/chat_log.h"
#include "server/content_reload.h"
#include "server/persistence.h"
#include "server/persistence_backend.h"
#include "server/persistence_worker.h"
#include "server/server_services.h"
#include "server/world_config.h"
#include "server/world_runtime.h"

#include "server/scripts/script_settings.h"

#include "shared/db/cell_readers.h"
#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/character_creation.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unordered_map>
#include <vector>

namespace hb::demo
{

	namespace
	{
		namespace sdb = hb::shared::db;
		namespace srv = hb::server;

		world_host* current_host = nullptr;

		// The world's run loop runs until stopped: no run_seconds expiry.
		constexpr double run_until_stopped = 0.0;
		// app.cpp's failure exit code.
		constexpr int boot_failed = 1;

		[[nodiscard]] std::int64_t now_seconds()
		{
			return std::chrono::duration_cast<std::chrono::seconds>(
				std::chrono::system_clock::now().time_since_epoch()).count();
		}
	}

	std::optional<sdb::database_config> world_host::snapshot_settings()
	{
		sdb::database_config settings;
		const auto live = [](sdb::schema_kind kind)
		{
			return std::string(sdb::live_prefix) + std::string(sdb::database_key(kind));
		};
		settings.schemas = {live(sdb::schema_kind::world), live(sdb::schema_kind::player),
		                    live(sdb::schema_kind::gamedata)};
		return settings;
	}

	world_host::~world_host()
	{
		stop();
	}

	world_host* world_host::current()
	{
		return current_host;
	}

	void world_host::set_current(world_host* host)
	{
		current_host = host;
	}

	void world_host::start()
	{
		m_thread = std::thread([this]
		{
			try
			{
				if (boot_and_run() != 0)
				{
					m_failed = true;
				}
			}
			catch (const std::exception& error)
			{
				hb::log::error("demo world: {}", error.what());
				m_failed = true;
			}
		});
	}

	std::optional<world_entry> world_host::entry() const
	{
		std::lock_guard lock(m_mutex);
		return m_entry;
	}

	void world_host::stop()
	{
		m_stop_requested = true;
		{
			std::lock_guard lock(m_mutex);
			if (m_runtime != nullptr)
			{
				m_runtime->request_stop();
			}
		}
		if (m_thread.joinable())
		{
			m_thread.join();
		}
	}

	bool world_host::create_demo_character(sdb::database& player, sdb::database& world, world_entry& made) const
	{
		const std::optional<std::vector<std::uint8_t>> bytes = hb::demo::vault::read_content(demo_config_entry);
		if (!bytes)
		{
			return false;
		}
		const nlohmann::json config = nlohmann::json::parse(*bytes);
		const nlohmann::json& character = config.at("character");

		// The account row the login server writes for a new account (accounts.cpp); the demo has no password.
		const std::string account = config.at("account").get<std::string>();
		made.account_id = player.insert("accounts", {{"name", account},
		                                             {"password_hash", std::string{}},
		                                             {"password_salt", std::string{}},
		                                             {"email", std::string{}},
		                                             {"created_at", now_seconds()}});
		if (made.account_id <= 0)
		{
			hb::log::error("demo world: the account '{}' could not be created", account);
			return false;
		}

		hb::shared::net::character_create_request request;
		request.account = account;
		request.name = character.at("name").get<std::string>();
		request.look.sex = character.at("sex").get<std::uint8_t>();
		request.look.skin = character.at("skin").get<std::uint8_t>();
		request.look.hair_style = character.at("hair_style").get<std::uint8_t>();
		request.look.hair_color = character.at("hair_color").get<std::uint8_t>();
		request.look.underwear_color = character.at("underwear_color").get<std::uint8_t>();
		const nlohmann::json& stats = character.at("stats");
		for (std::size_t at = 0; at < request.stats.size() && at < stats.size(); ++at)
		{
			request.stats[at] = stats.at(at).get<std::uint8_t>();
		}
		const hb::shared::game::created_character created =
			hb::shared::game::create_character(player, world, made.account_id, request, now_seconds());
		if (created.result != hb::shared::net::character_create_result::ok)
		{
			hb::log::error("demo world: character creation refused ({})", static_cast<int>(created.result));
			return false;
		}
		made.character_id = created.character_id;
		made.character_name = request.name;

		// "known_spells": "all" - the character's book holds every spell, as a spell shop's learn writes it; "none" -
		// a new character's empty book
		const std::string known_spells = config.at("known_spells").get<std::string>();
		if (known_spells != every_spell && known_spells != no_spell)
		{
			hb::log::error("demo world: known_spells '{}' is neither '{}' nor '{}'", known_spells, every_spell, no_spell);
			return false;
		}
		if (known_spells == every_spell)
		{
			const sdb::row_set spells = world.select_rows("spells", {"id"}, {});
			if (spells.size() == 0)
			{
				hb::log::error("demo world: the snapshot holds no spells to grant");
				return false;
			}
			const std::optional<sdb::column_index> id_column = spells.find_column("id");
			for (const sdb::row_set::row_view spell : spells)
			{
				if (player.insert("character_spells", {{"account_id", made.account_id},
				                                       {"character_id", made.character_id},
				                                       {"spell_id", sdb::cell_int(spell, id_column)}}) <= 0)
				{
					hb::log::error("demo world: spell {} could not be granted", sdb::cell_int(spell, id_column));
					return false;
				}
			}
		}
		return true;
	}

	// app.cpp's run() from the config on (src/server/app.cpp), with the demo's two differences: the database is the
	// snapshot, and the persistence workers keep their writes in memory (volatile_persistence_backend).
	int world_host::boot_and_run()
	{
		const std::filesystem::path base_file{config_file};
		const std::filesystem::path local_file = hb::shared::config::local_override_of(base_file);
		const std::optional<hb::shared::config::candidate> loaded_config = hb::shared::config::load_at_boot(
			srv::world_key_table(), base_file, local_file, srv::world_config_header());
		if (!loaded_config.has_value())
		{
			return boot_failed;
		}
		const nlohmann::json& config = loaded_config->document;
		const std::vector<std::string> faults = srv::cross_check_world_config(config);
		for (const std::string& fault : faults)
		{
			hb::log::error("demo world: config REFUSED: {}", fault);
		}
		if (!faults.empty())
		{
			return boot_failed;
		}
		const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));
		// the snapshot is the database: the live schema names, and no server or credentials (the shipped config has no
		// database block)
		const std::optional<sdb::database_config> database_settings = snapshot_settings();

		sdb::connection database_connection;
		if (!database_connection.open(*database_settings))
		{
			return boot_failed;
		}
		sdb::database& world = database_connection.view(sdb::schema_kind::world);
		sdb::database& player = database_connection.view(sdb::schema_kind::player);
		sdb::database& gamedata = database_connection.view(sdb::schema_kind::gamedata);

		// the world-control commands' text joins localization before anything reads it
		demo_commands commands;
		if (!commands.load(world))
		{
			return boot_failed;
		}
		srv::content_fingerprints loaded_at{};
		for (const srv::content_group group : srv::all_content_groups)
		{
			loaded_at[srv::content_group_index(group)] = srv::content_reload::fingerprint(world, group);
		}
		srv::map_service maps;
		srv::creature_service creatures;
		srv::item_service items;
		srv::dialogue_service dialogue;
		srv::shop_service shops;
		srv::spell_service spells;
		srv::spell_shop_service spell_shops;
		if (!maps.load(assets_dir / "maps", world) || !creatures.load(world) || !items.load(world) ||
		    !dialogue.load(world) || !shops.load(world) || !spells.load(world) || !spell_shops.load(world, spells))
		{
			return boot_failed;
		}

		world_entry made;
		if (!create_demo_character(player, world, made))
		{
			return boot_failed;
		}

		// The two workers' reads run on connections of their own, as the MySQL backend's do; their writes stay in memory.
		sdb::connection writer_reads;
		sdb::connection reader_reads;
		if (!writer_reads.open(*database_settings, srv::persistence_writer_name) ||
		    !reader_reads.open(*database_settings, srv::persistence_reader_name))
		{
			return boot_failed;
		}
		srv::persistence_settings worker_settings{};
		srv::persistence_settings reader_settings{};
		reader_settings.name = std::string(srv::persistence_reader_name);
		reader_settings.flush_linger = std::chrono::milliseconds::zero();
		srv::persistence_worker persistence(std::make_unique<srv::volatile_persistence_backend>(&writer_reads),
		                                    worker_settings);
		srv::persistence_worker cache_reader(std::make_unique<srv::volatile_persistence_backend>(&reader_reads),
		                                     reader_settings);
		if (!persistence.start() || !cache_reader.start())
		{
			return boot_failed;
		}

		if (!hb::shared::net::tcp_socket::startup())
		{
			hb::log::error("demo world: socket startup failed");
			return boot_failed;
		}
		made.interserver_port = config.value("interserver_port", hb::shared::net::world_interserver_port);
		made.game_port = config.at("port").get<std::uint16_t>();
		made.host = config.at("bind_address").get<std::string>();
		const srv::world_config tuning = srv::build_world_config(config);

		srv::sky_service sky(tuning.sky);
		const std::vector<srv::map_identity> loaded_maps = maps.loaded_maps();
		std::unordered_map<std::int64_t, std::int64_t> references;
		for (const srv::map_identity& map : loaded_maps)
		{
			const std::vector<std::int64_t> dests = maps.dest_maps_of(map.id);
			if (dests.size() == 1)
			{
				references.emplace(map.id, dests.front());
			}
		}
		sky.load(gamedata, loaded_maps, references);
		srv::chat_log chat(tuning.chat_log);

		srv::world_runtime runtime(world, maps, creatures, items, dialogue, shops, spells, spell_shops, sky, chat,
		                           persistence, cache_reader, tuning, made.interserver_port, made.game_port, made.host,
		                           commands.extension(items, creatures),
		                           srv::scripts::absent_reference_policy::skip_quietly);
		runtime.set_content_fingerprints(loaded_at);
		runtime.set_assets_dir(assets_dir);
		srv::config_reloader reloader(base_file, local_file, *loaded_config);
		runtime.set_config_reloader(&reloader);
		// the shipped settings files are read; script state stays in memory (the demo saves nothing)
		runtime.open_script_files(assets_dir / srv::scripts::script_settings_files::directory_name,
		                          srv::world_runtime::script_state_mode::memory_only);
		{
			std::lock_guard lock(m_mutex);
			m_runtime = &runtime;
			m_entry = made;
			if (m_stop_requested)
			{
				runtime.request_stop();
			}
		}
		const int code = runtime.run(player, gamedata, run_until_stopped);
		{
			std::lock_guard lock(m_mutex);
			m_runtime = nullptr;
		}
		hb::shared::net::tcp_socket::shutdown();
		return code;
	}

} // namespace hb::demo
