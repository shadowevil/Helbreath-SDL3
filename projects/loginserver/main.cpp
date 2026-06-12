#include "app.h"

#include "shared/util/log.h"

#include <exception>

int main(int argc, char** argv)
{
	hb::log::initialize("loginserver");
	try
	{
		return hb::server::login::run(argc, argv);
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
