#include "shared/game/version.h"
#include "shared/util/log.h"

#include <exception>

int main()
{
	hb::log::initialize("server");
	try
	{
		hb::log::info("Helbreath Game Server {}", hb::shared::build_description());
		return 0;
	}
	catch (const std::exception& error)
	{
		hb::log::report_crash(error.what());
		return 1;
	}
}
