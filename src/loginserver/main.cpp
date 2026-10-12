#include "app.h"

#include "shared/util/log.h"

#include <exception>
#include <string_view>
#include <vector>

int main(int argc, char** argv)
{
	hb::log::initialize("loginserver", hb::shared::component::server);
	hb::log::set_console_level(hb::log::level::info);
	try
	{
		// argv's char** stops at the C runtime boundary; run() takes views of it
		const std::vector<std::string_view> arguments(argv, argv + argc);
		return hb::server::login::run(arguments);
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
