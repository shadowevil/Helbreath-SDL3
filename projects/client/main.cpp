#include "application.h"
#include "helbreath_game.h"

#include "shared/util/log.h"

#include <exception>

// Entry point only: build the configuration, compose the game and application, run.
// Everything else belongs in the application, window, or game layers.
int main(int argc, char** argv)
{
	hb::log::initialize("client");
	try
	{
		const hb::client::application_config config = hb::client::parse_arguments(argc, argv);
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
