#pragma once

namespace hb::server::login
{

	// Login server entry: config, databases, then (soon) the accept/tick loop.
	int run(int argc, char** argv);

} // namespace hb::server::login
