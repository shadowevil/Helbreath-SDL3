#include "app.h"

#include "shared/util/log.h"

#include <exception>
#include <string>
#include <vector>

// mapedit - interactive world-composition tool (dev-only; docs/decisions.md,
// "map data & world composition"). main composes the app and runs it, nothing more.
int main(int argc, char* argv[])
{
	hb::log::initialize("mapedit");
	try
	{
		const std::vector<std::string> arguments(argv + 1, argv + argc);
		hb::tools::mapedit::app application(arguments);
		return application.run();
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
