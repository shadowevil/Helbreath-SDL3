#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "renderer.h" // rect

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// WIDGET DISCOVERY (.claude/design/plans/completed/agent_bridge_streaming.md, phase 2). One interactive control, as the
	// agent bridge's `widgets` command reports it, so a test can click a NAMED button instead of a
	// remembered pixel. Every menu coordinate used to be hand-copied into the playbook with a "verify if
	// the UI changes" caveat; a surface reporting the rects it already hit-tests against is what replaces
	// them.
	//
	// Debug/testing builds only - a release build contains none of this.

	// The CLOSED set of widget kinds. Closed so a caller can filter without string archaeology: anything
	// that does not fit one of these is reported as a `button` rather than quietly minting a new kind,
	// because a kind a caller has never heard of is no better than no kind at all.
	enum class widget_kind : std::uint8_t
	{
		button,
		text_field,
		checkbox,
		tab,
		slider,
		dropdown,
		list_item,
		slot,
		grip,
		close,
	};

	[[nodiscard]] constexpr std::string_view widget_kind_name(widget_kind kind)
	{
		switch (kind)
		{
		case widget_kind::button:
			return "button";
		case widget_kind::text_field:
			return "text_field";
		case widget_kind::checkbox:
			return "checkbox";
		case widget_kind::tab:
			return "tab";
		case widget_kind::slider:
			return "slider";
		case widget_kind::dropdown:
			return "dropdown";
		case widget_kind::list_item:
			return "list_item";
		case widget_kind::slot:
			return "slot";
		case widget_kind::grip:
			return "grip";
		case widget_kind::close:
			return "close";
		default:
			return "button";
		}
	}

	// One reported widget.
	//
	// `id` is CONTRACT the moment it ships: renaming one breaks every script that names it, exactly as a
	// moved coordinate does today. Stable, snake_case, dotted, and unique within one report; the first
	// segment names the surface (`login`, `char_select`, `inventory`) so an id read out of a transcript
	// says where it was, and a repeated widget numbers from 0 (`char_select.slot0`).
	//
	// `bounds` is in the LOGICAL space a click takes (the same space `event.x/y` carries). A dialog stores
	// its rects in its own UNSCALED local space, so dialog::agent_widgets maps them FORWARD through the
	// scale-about-panel-centre transform before they leave - a report that leaked local rects would be
	// right at UI scale 1.0 and quietly wrong at every other.
	struct agent_widget
	{
		std::string id;
		widget_kind kind = widget_kind::button;
		// The visible text, LOCALIZED EXACTLY AS DRAWN - read through the same lang.json / content-cache
		// path the render uses, never a hardcoded English string. Empty when the widget draws no text (an
		// icon button, a bag cell); `id` is the handle in that case.
		std::string label;
		std::string owner; // "screen:<name>" or "dialog:<name>"
		rect bounds{};
		// False when the widget is drawn but will not act (a greyed Delete, a close button on a
		// can_close() == false window). A disabled widget is still REPORTED: "the button is there and
		// dead" and "the button is missing" are different findings, and collapsing them hides bugs.
		bool enabled = true;
		// Present ONLY where the widget carries one: a field's text, "on"/"off" for a checkbox, a slider's
		// value, a dropdown's selection. Absent otherwise, so a reader never has to guess whether an empty
		// string means "no value" or "the empty string".
		std::optional<std::string> value;
	};

	// Appends one widget. A small helper only so the report sites read as a list of widgets rather than a
	// list of struct fills - every screen builds its list the same way.
	inline void add_widget(std::vector<agent_widget>& out, std::string id, widget_kind kind,
	                       std::string_view label, const rect& bounds, bool enabled = true)
	{
		agent_widget widget;
		widget.id = std::move(id);
		widget.kind = kind;
		widget.label.assign(label);
		widget.bounds = bounds;
		widget.enabled = enabled;
		out.push_back(std::move(widget));
	}

	// Same, with a value (a field's text, a checkbox's on/off, a slider's reading).
	inline void add_widget_value(std::vector<agent_widget>& out, std::string id, widget_kind kind,
	                             std::string_view label, const rect& bounds, std::string value,
	                             bool enabled = true)
	{
		add_widget(out, std::move(id), kind, label, bounds, enabled);
		out.back().value = std::move(value);
	}

	// The reported text of a text field. A MASKED field (every password box) reports a run of stars of the
	// same length rather than its contents: the length is what a test actually needs ("did my set_text
	// land?"), and a password does not belong in a tool result any more than it belongs on screen. The
	// fixture credentials are written down in the playbook; a live one typed by the user is not.
	[[nodiscard]] inline std::string field_value(std::string_view text, bool masked)
	{
		return masked ? std::string(text.size(), '*') : std::string(text);
	}

	// The reported value of a checkbox / toggle. Spelled out here so every surface answers the same two
	// strings rather than one saying "true" and the next "1".
	[[nodiscard]] inline std::string_view checkbox_value(bool on)
	{
		return on ? "on" : "off";
	}

	// Stamps `owner` onto every widget appended since `first`. A surface names itself ONCE this way
	// instead of repeating the owner on every add - the mistake that repetition invites is one widget in
	// twenty carrying the wrong owner, which is exactly the sort of thing nobody checks.
	inline void set_widget_owner(std::vector<agent_widget>& out, std::size_t first, std::string_view owner)
	{
		for (std::size_t i = first; i < out.size(); ++i)
		{
			out[i].owner.assign(owner);
		}
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
