#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "renderer.h" // rect

#include "shared/net/message.h" // inject_message's built server messages
#include "shared/net/protocol.h" // the agent_flag_* bits

#include <array>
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
		// false = laid out but scrolled out of the window's viewport: a click at it would not reach it (HB-0158)
		bool visible = true;
		// dropdown: every option's text, and the pick's index; while the list is open, each option's click rect
		std::vector<std::string> options;
		std::optional<int> selected;
		std::optional<int> option_first; // the index of option_rects[0]: only the rows the open list shows are given
		std::vector<rect> option_rects;
		// slider: the rail the thumb runs on and the thumb itself (a click on the rail jumps to that step)
		std::optional<rect> track;
		std::optional<rect> thumb;
		// item slot (HB-0124): its index, the item's definition id (absent = empty slot), its stack size
		std::optional<int> slot;
		std::optional<int> item_id;
		std::optional<int> quantity;
		// slot: a 1x1 rect on a solid pixel of the item's art that a press picks the item at (a press on a transparent
		// pixel of the slot's bounds grabs the window instead); absent when no such pixel is reachable (HB-0718)
		std::optional<rect> aim;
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

	// close_window's two special targets (a window's own registry name is the third)
	namespace close_target
	{
		constexpr std::string_view all = "all";         // every window that can close, the minimap included
		constexpr std::string_view minimap = "minimap"; // the corner minimap, a bridge-only override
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

	// Kit controls record themselves while a window draws (HB-0625), so a control nobody listed by hand still
	// reaches `widgets`. The window that draws opens a capture; draws outside one record nothing. Main thread only.
	struct agent_kit_capture
	{
		std::vector<agent_widget> drawn; // in the drawing window's local space, in draw order
	};

	[[nodiscard]] inline agent_kit_capture*& agent_kit_sink()
	{
		static agent_kit_capture* sink = nullptr;
		return sink;
	}

	// Opens a capture for one window's draw and restores the outer one on exit (a window may draw inside another).
	class agent_kit_scope
	{
	public:
		explicit agent_kit_scope(agent_kit_capture& capture) : m_outer(agent_kit_sink())
		{
			agent_kit_sink() = &capture;
		}
		~agent_kit_scope() { agent_kit_sink() = m_outer; }
		agent_kit_scope(const agent_kit_scope&) = delete;
		agent_kit_scope& operator=(const agent_kit_scope&) = delete;

	private:
		agent_kit_capture* m_outer = nullptr;
	};

	// Called by a kit control as it draws; a no-op with no capture open.
	inline void agent_kit_record(widget_kind kind, std::string_view label, const rect& bounds, bool enabled)
	{
		agent_kit_capture* sink = agent_kit_sink();
		if (sink == nullptr || bounds.width <= 0 || bounds.height <= 0)
		{
			return;
		}
		add_widget(sink->drawn, {}, kind, label, bounds, enabled);
	}

	// One spelling for every surface's checkbox / toggle value.
	[[nodiscard]] inline std::string_view checkbox_value(bool on)
	{
		return on ? checkbox_on_value : checkbox_off_value;
	}

	// The agent_flags an attached agent wants (HB-0723/0724): bot, plus god when asked; none when detached. The server
	// refuses god without bot, so god never rides alone.
	[[nodiscard]] inline std::uint8_t agent_flags_for(bool attached, bool god)
	{
		if (!attached)
		{
			return 0;
		}
		return static_cast<std::uint8_t>(hb::shared::net::agent_flag_bot | (god ? hb::shared::net::agent_flag_god : 0));
	}

	// The bridge's WORLD commands (HB-0103 / HB-0121 / HB-0319): the bridge reads the arguments, the active
	// screen answers. A menu screen answers none of them.
	enum class agent_world_command : std::uint8_t
	{
		entities,        // the streamed entities, each with a click point the pick really resolves
		tile_to_screen,  // a map tile's centre in the click spaces, and whether it is on screen
		walk_to,         // the click-to-move path to a tile on this map
		set_time_of_day, // freeze the client's sky and lighting time, or follow the server again
		inject_message,  // dispatch bridge-built server messages as if the world socket read them (HB-0395)
		path_bench,      // time the pathfinder candidates on the live map, optionally saving it as a fixture (HB-0398)
		feed_push,       // a status feed line from marked-up text, parsed as a template (HB-0481)
		set_god,         // bot god mode on or off, through the agent_flags the server holds (HB-0724)
		fishing_auto_strike, // strike the own bobber on the next pull or nibble, after a delay (HB-0715)
		light_clock,         // pin the fixture lights' clock for a pixel compare, or follow it again (HB-0720)
		press_bench,         // time the grass press field builds of every creature's death pose, or pick the live path (HB-0748)
		set_staff_tags,      // show or hide the GM / bot tags over characters and in the chat log (HB-0871)
		close_window,        // close one open window by registry name (the minimap included), or every closable one (HB-0718)
		model_bench_spawn,   // model_bench's client-side dummy players around the local one (wave 9)
		model_bench_clear,   // ...and their removal
		model_bench_status,  // how many of them are still in the world (a map change or a logout drops them)
	};

	// press_bench's live_path words (HB-0748) - a wire contract with the MCP bridge: the pre-HB-0748 press, or the shipped.
	namespace press_live_path
	{
		constexpr std::string_view old_path = "old";
		constexpr std::string_view new_path = "new";
	}

	// The `entities` kinds - a CLOSED set and a wire contract with the MCP bridge.
	namespace entity_kind
	{
		constexpr std::string_view player = "player";     // another player's character
		constexpr std::string_view npc = "npc";           // a creature with authored dialogue (a shopkeeper, a guard)
		constexpr std::string_view creature = "creature"; // any other creature, monsters and the practice dummy
		constexpr std::string_view item = "item";         // the top item of a ground stack
		constexpr std::string_view object = "object";     // a map object (tree, rock, gameobject); listed only when asked
		constexpr std::string_view fish = "fish";         // an ambient fish in view (cosmetic); listed only when asked
	}
	inline constexpr std::array<std::string_view, 6> entity_kind_names{
		entity_kind::player, entity_kind::npc,    entity_kind::creature,
		entity_kind::item,   entity_kind::object, entity_kind::fish};

	struct agent_world_request
	{
		agent_world_command command = agent_world_command::entities;
		int tile_x = 0; // tile_to_screen / walk_to
		int tile_y = 0;
		// entities: kind names to keep (empty = all), a Chebyshev radius from the player, a row cap, on-screen only
		std::vector<std::string> kinds;
		std::optional<int> radius_tiles;
		std::optional<std::size_t> max_count;
		bool on_screen_only = false;
		// set_time_of_day: the frozen t (0..1), or nullopt to follow the server again
		std::optional<double> time01;
		// inject_message: the serialized server messages, in dispatch order, and the type name they were built as
		std::vector<hb::shared::net::message> messages;
		std::string message_type;
		// path_bench: where to save the fixture (empty = do not), and the timed runs per request
		std::string fixture_path;
		int bench_repeats = 0;
		// feed_push: the marked-up text and the kind's name (info, loot, warning, alert, progress, world)
		std::string feed_text;
		std::string feed_kind;
		std::string feed_font; // body or title
		// close_window: the window's registry name, or "all"
		std::string window_name;
		// set_god: god mode wanted
		bool god = false;
		// set_staff_tags: the GM / bot tags wanted visible
		bool staff_tags_visible = true;
		// fishing_auto_strike: "pull", "nibble" or "off", and the delay after that event
		std::string fishing_on;
		int fishing_delay_ms = 0;
		// light_clock: the pinned fixture-light clock in seconds, or nullopt to follow the ambient clock again
		std::optional<double> light_clock_seconds;
		// press_bench: one display id (nullopt = every registered creature), timed runs per shape, and the live path
		// to switch to ("old" / "new"; empty = bench instead)
		std::optional<int> press_display_id;
		int press_repeats = 0;
		std::string press_live_path;
		// model_bench_spawn: how many dummy players, and whether they stand in a lineup
		int bench_count = 0;
		bool bench_lineup = false;
	};

	// Marks a widget NOT visible when its centre (where a click would land) is outside the viewport that clips it.
	inline void clip_widget_to(agent_widget& widget, const rect& viewport)
	{
		widget.visible = viewport.contains(widget.bounds.x + widget.bounds.width / 2,
		                                   widget.bounds.y + widget.bounds.height / 2);
	}

	// The bridge's set_audio request (HB-0181): every field optional, all absent = a read-back. Volumes are the
	// user-facing 0..100 percentages; `persist` also writes client.json's audio section (off by default).
	struct agent_audio_request
	{
		std::optional<bool> master_muted;
		std::optional<int> master;
		std::optional<int> music;   // the music channel's volume
		std::optional<int> effects; // the effect channel's volume
		bool persist = false;
	};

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
