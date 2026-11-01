#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_widget.h"
#include "ui_controls.h"

#include <string>
#include <string_view>
#include <vector>

// The bridge's report of a kit value control (HB-0823, lifted from the Settings window): one widget per control, its
// value as the player reads it, marked not visible when its centre is outside the viewport that clips it. Every
// window with toggles, dropdowns, sliders or segmented controls reports them through these.
namespace hb::client
{

	// a checkbox, valued on / off
	void report_toggle(std::vector<agent_widget>& out, std::string id, std::string_view label, const toggle& control,
	                   const rect& viewport);
	// a dropdown, valued by its pick, with every option and, while open, the rows the list shows
	void report_dropdown(std::vector<agent_widget>& out, std::string id, std::string_view label, const dropdown& control,
	                     const rect& viewport);
	// a slider, valued by its read-out, with its track and thumb
	void report_slider(std::vector<agent_widget>& out, std::string id, std::string_view label, const slider& control,
	                   const rect& viewport);
	// each segment a button of its own, "<id>.<index>", valued on / off by whether it is the pick
	void report_segmented(std::vector<agent_widget>& out, const std::string& id, const segmented_control& control,
	                      const rect& viewport);

} // namespace hb::client

#endif
