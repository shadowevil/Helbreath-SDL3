#include "application.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "helbreath_game.h"
#include "sound_settings.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <exception>
#include <filesystem>

// Entry point only: build the configuration, compose the game and application, run.
// Everything else belongs in the application, window, or game layers.
int main(int argc, char** argv)
{
	hb::log::initialize("client");
	try
	{
		hb::client::application_config config = hb::client::parse_arguments(argc, argv);
		// graphics settings come from client.json in the working directory (self-provisioned on
		// first run); these are the single source of truth for the window + renderer. The path is
		// retained so in-game setting changes (e.g. the camera-zoom toggle) can be persisted back.
		config.config_path = std::filesystem::current_path() / "client.json";
		config.graphics = hb::client::load_graphics_settings(config.config_path);
		config.game = hb::client::load_game_settings(config.config_path);
		config.sound = hb::client::load_sound_settings(config.config_path);
#ifdef DEF_CLAUDE_TESTING
		if (config.forced_output_width > 0 && config.forced_output_height > 0)
		{
			config.graphics.output_width = config.forced_output_width;
			config.graphics.output_height = config.forced_output_height;
			// run the override through the same clamp the config file gets (no sub-logical / absurd window)
			hb::client::clamp_output_resolution(config.graphics.output_width, config.graphics.output_height);
		}
#endif
		hb::client::helbreath_game game;
		hb::client::application app(config, game);
		return app.run();
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
