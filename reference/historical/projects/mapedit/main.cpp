#include "app.h"

#include "shared/util/log.h"

#include <exception>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
	hb::log::initialize("mapedit");
	try
	{
		std::vector<std::string> arguments;
		for (int i = 1; i < argc; ++i) arguments.emplace_back(argv[i]);
		hb::tools::mapedit::app application(arguments);
		return application.run();
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
