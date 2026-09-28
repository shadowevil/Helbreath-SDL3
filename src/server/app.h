#pragma once

namespace hb::server
{

	// Game server entry: config, databases, then (soon) the world tick loop.
	int run(int argc, char** argv);

} // namespace hb::server
