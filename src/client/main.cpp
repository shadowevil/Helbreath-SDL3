#include "application.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "helbreath_game.h"
#include "sound_settings.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string_view>

// Entry point only: build the configuration, compose the game and application, run.
// Everything else belongs in the application, window, or game layers.
int main(int argc, char** argv)
{
	hb::log::initialize("client", hb::shared::component::client);
	try
	{
		// self-provisioned in the working directory; the path is kept so in-game changes persist back
		constexpr std::string_view config_file_name = "client.json";

		hb::client::application_config config = hb::client::parse_arguments(argc, argv);
		config.config_path = std::filesystem::current_path() / config_file_name;
		config.graphics = hb::client::load_graphics_settings(config.config_path);
		config.game = hb::client::load_game_settings(config.config_path);
		config.sound = hb::client::load_sound_settings(config.config_path);
		hb::client::helbreath_game game;
		hb::client::application app(config, game);
		return app.run();
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return EXIT_FAILURE;
	}
}
