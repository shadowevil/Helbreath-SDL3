#pragma once

#include <string>

namespace hb::client::clipboard
{

	// System clipboard access for the textbox system. SDL usage is isolated to the .cpp,
	// same pattern as the window layer.
	[[nodiscard]] std::string get_text();
	void set_text(const std::string& text);

} // namespace hb::client::clipboard
