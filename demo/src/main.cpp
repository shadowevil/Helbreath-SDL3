#include "application.h"
#include "content_cache.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "helbreath_game.h"
#include "sound_settings.h"
#include "world_host.h"

#include "vault/vault.h"

#include "shared/util/log.h"

#include <SDL3/SDL_filesystem.h>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string_view>

// The demo's entry point (HB-0568): the client's own composition, run from the folder the exe sits in so a
// double-click finds data/, server/ and content/ beside it; the world server boots beside the client.
int main(int argc, char** argv)
{
	hb::log::initialize("demo", hb::shared::component::client);
	try
	{
		constexpr std::string_view config_file_name = "client.json";

		if (const char* base = SDL_GetBasePath())
		{
			std::filesystem::current_path(std::filesystem::path(base));
		}
		// every shipped data file is read from the vault (content.hba and the sealed archives)
		if (!hb::demo::vault::install())
		{
			// nothing can be read without it (the window's own text lives in the vault): the log says why
			hb::log::error("demo: {} could not be opened beside the exe - reinstall the demo",
			               hb::demo::vault::content_archive);
			return EXIT_FAILURE;
		}
		// the demo saves nothing: server-sent cache blobs stay in memory, never in cache/
		hb::client::content_cache::set_memory_only(true);
		hb::client::application_config config = hb::client::parse_arguments(argc, argv);
		config.config_path = std::filesystem::current_path() / config_file_name;
		config.graphics = hb::client::load_graphics_settings(config.config_path);
		config.game = hb::client::load_game_settings(config.config_path);
		config.sound = hb::client::load_sound_settings(config.config_path);
		// the real world server, booting on its own thread while the client starts
		hb::demo::world_host world;
		hb::demo::world_host::set_current(&world);
		world.start();
		hb::client::helbreath_game game;
		hb::client::application app(config, game);
		const int code = app.run();
		world.stop();
		hb::demo::world_host::set_current(nullptr);
		return code;
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return EXIT_FAILURE;
	}
}
