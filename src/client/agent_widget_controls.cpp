#include "agent_widget_controls.h"

#ifdef DEF_CLAUDE_TESTING

#include <format>
#include <utility>

namespace hb::client
{

	void report_toggle(std::vector<agent_widget>& out, std::string id, std::string_view label, const toggle& control,
	                   const rect& viewport)
	{
		add_widget_value(out, std::move(id), widget_kind::checkbox, label, control.bounds(),
		                 std::string(checkbox_value(control.value())), control.enabled());
		clip_widget_to(out.back(), viewport);
	}

	void report_dropdown(std::vector<agent_widget>& out, std::string id, std::string_view label, const dropdown& control,
	                     const rect& viewport)
	{
		add_widget_value(out, std::move(id), widget_kind::dropdown, label, control.bounds(),
		                 std::string(control.selected_text()), control.enabled());
		agent_widget& widget = out.back();
		widget.options = control.options();
		widget.selected = control.selected();
		if (control.is_open())
		{
			// the open list takes the next click, so its rows are what a test aims at
			const auto [first, count] = control.visible_option_span();
			widget.option_first = first;
			for (int i = first; i < first + count; ++i)
			{
				widget.option_rects.push_back(control.option_bounds(static_cast<std::size_t>(i)));
			}
		}
		clip_widget_to(widget, viewport);
	}

	void report_slider(std::vector<agent_widget>& out, std::string id, std::string_view label, const slider& control,
	                   const rect& viewport)
	{
		add_widget_value(out, std::move(id), widget_kind::slider, label, control.bounds(), control.readout_text(),
		                 control.enabled());
		agent_widget& widget = out.back();
		widget.track = control.track_rect();
		widget.thumb = control.thumb_rect();
		clip_widget_to(widget, viewport);
	}

	void report_segmented(std::vector<agent_widget>& out, const std::string& id, const segmented_control& control,
	                      const rect& viewport)
	{
		for (std::size_t i = 0; i < control.options().size(); ++i)
		{
			add_widget_value(out, std::format("{}.{}", id, i), widget_kind::button, control.options()[i],
			                 control.segment_rect(i),
			                 std::string(checkbox_value(static_cast<int>(i) == control.selected())));
			clip_widget_to(out.back(), viewport);
		}
	}

} // namespace hb::client

#endif
