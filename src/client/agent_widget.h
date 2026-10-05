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

	// Widget discovery for the bridge's `widgets` command, so a test clicks a NAMED control rather than a
	// remembered pixel (plans/completed/agent_bridge_streaming.md, phase 2).

	// Reported widget values - a wire contract with the MCP bridge.
	constexpr char masked_field_char = '*';
	constexpr std::string_view checkbox_on_value = "on";
	constexpr std::string_view checkbox_off_value = "off";

	// A CLOSED set, so callers can filter; anything that fits none is reported as a `button`.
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

	// One reported widget. `id` is CONTRACT once shipped: stable, dotted snake_case, surface first
	// (`char_select.slot0`). `bounds` is in the LOGICAL click space - dialogs map their local rects forward.
	struct agent_widget
	{
		std::string id;
		widget_kind kind = widget_kind::button;
		std::string label; // localized exactly as drawn; empty when the widget draws no text
		std::string owner; // "screen:<name>" or "dialog:<name>"
		rect bounds{};
		bool enabled = true; // false = drawn but inert; still reported, since "dead" and "missing" differ
		std::optional<std::string> value; // only where the widget carries one, so "" never means "none"
		// the owner of what a click at the widget's centre reaches first when that is NOT this widget's own surface
		// (another window over it, a modal, the action bar); empty = the click lands on it (HB-0122)
		std::string covered_by;
	};

	// What a point on screen reaches first, for the probe's `front` and the click reply's `consumed_by`.
	// `kind` is a CLOSED set; `owner` names the surface ("screen:in_game", "dialog:<id>").
	namespace front_kind
	{
		constexpr std::string_view world = "world";           // nothing in front: the click reaches the play field
		constexpr std::string_view screen = "screen";         // a menu screen: its own controls take it
		constexpr std::string_view window = "window";         // a normal-tier window
		constexpr std::string_view modal = "modal";           // a modal, which swallows everything
		constexpr std::string_view minimap = "minimap";       // the corner minimap window
		constexpr std::string_view big_map = "big_map";       // the full-screen map (swallows world clicks)
		constexpr std::string_view action_bar = "action_bar"; // the HUD bar
		constexpr std::string_view npc_bar = "npc_bar";       // an open NPC conversation eats world clicks
		constexpr std::string_view shop_lock = "shop_lock";   // an open shop pins the player and eats world clicks
		constexpr std::string_view dead = "dead";             // a dead player's world clicks are swallowed
		constexpr std::string_view widget = "widget";         // widget_click: the named control itself
	}

	struct agent_front
	{
		std::string kind{front_kind::world};
		std::string owner;
	};

	// Appends one widget, so a report site reads as a list of widgets rather than struct fills.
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

	// A MASKED field (every password box) reports stars of the same length: the length is what a test needs,
	// and a password does not belong in a tool result.
	[[nodiscard]] inline std::string field_value(std::string_view text, bool masked)
	{
		return masked ? std::string(text.size(), masked_field_char) : std::string(text);
	}

	// One spelling for every surface's checkbox / toggle value.
	[[nodiscard]] inline std::string_view checkbox_value(bool on)
	{
		return on ? checkbox_on_value : checkbox_off_value;
	}

	// Stamps `owner` onto every widget appended since `first`, so a surface names itself once.
	inline void set_widget_owner(std::vector<agent_widget>& out, std::size_t first, std::string_view owner)
	{
		for (std::size_t i = first; i < out.size(); ++i)
		{
			out[i].owner.assign(owner);
		}
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
