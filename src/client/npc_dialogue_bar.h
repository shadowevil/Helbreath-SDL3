#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "screen.h"       // screen_context (fonts, ui kit, content cache) + events
#include "sprite_collection.h"
#include "ui_typewriter.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	// The in-world NPC conversation bar (.claude/design/decisions/npc-dialogue.md): a non-modal bottom panel - drawn
	// with the shared content-box kit - that shows the talking NPC's face medallion, name + role, the
	// current message with a typewriter reveal, and a row of kit buttons (the server-provided offerings
	// or choices plus an always-present client Leave). Owned by in_game_screen, which routes the wire to
	// open_menu/show_node/close and forwards input while the bar is active. All server text resolves
	// through the content cache by id; the bar itself never receives display text from the wire.
	class npc_dialogue_bar
	{
	public:
		explicit npc_dialogue_bar(screen_context& context);

		// wire -> bar: the interaction opened at the offering menu with this rolled greeting
		void open_menu(std::uint32_t npc_guid, std::uint16_t creature_id, std::uint32_t greeting_id);
		// wire -> bar: the conversation stands at this talk node
		void show_node(std::uint32_t npc_guid, std::uint32_t node_id);
		// wire -> bar / local: the conversation is over
		void close();

		[[nodiscard]] bool active() const { return m_state != state::inactive; }
		[[nodiscard]] std::uint32_t npc_guid() const { return m_npc_guid; }

		// bar -> wire: the owner points these at its send_npc_* helpers once, right after construction
		std::function<void(std::uint32_t npc_guid, std::uint32_t offering_id)> on_offering;
		std::function<void(std::uint32_t npc_guid, std::uint32_t choice_id)> on_choice;
		std::function<void(std::uint32_t npc_guid)> on_leave;

		// Handles one input event while active. Returns true when consumed; the owner swallows every other
		// world click itself (the world is visible but not clickable behind an open conversation).
		bool handle_event(const event& incoming);
		void update(double step_seconds);
		// Draws the bar with its BOTTOM edge at anchor_bottom (the owner passes the HUD action bar's top
		// minus a margin, so the panel always rides just above the bar at any HUD scale / window width).
		void render(renderer& target, int anchor_bottom);

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge WIDGET DISCOVERY (agent_widget.h): the bottom-row buttons - the server's offerings
		// (Talk / Shop / ...) or a node's choices, plus the always-present client Leave. These are plain kit
		// buttons, not an item grid, so they belong in the report exactly as a dialog's do; without them an
		// open conversation looked like an empty screen carrying only the 7 HUD cells, and a harness had to
		// measure them off a screenshot.
		//
		// Reported from the CACHED layout rather than re-measured: the rects are already in LOGICAL SCREEN
		// space (rebuild_layout seats the panel from renderer::ui_width), and the layout is what
		// button_index_at hit-tests, so a report and a click cannot disagree. The bridge pumps after the
		// frame's render, so the cache is this frame's. `live` is the owner's verdict on whether input can
		// reach the bar at all (a modal window swallows every event) - drawn but dead is what `enabled` is
		// for, and the bar cannot see the dialog stack from here.
		void agent_widgets(std::vector<agent_widget>& out, bool live) const;
#endif

	private:
		enum class state : std::uint8_t
		{
			inactive,
			menu, // rolled greeting + the NPC's offering buttons
			node, // a talk node's body + its choice buttons
		};

		// what one bottom-row button does when clicked
		enum class button_action : std::uint8_t
		{
			offering,
			choice,
			leave,
		};

		struct bar_button
		{
			rect area{};
			std::size_t base_frame = 0; // the kit *_normal frame this button draws at (native size)
			std::string label;
			button_action action = button_action::leave;
			std::uint32_t id = 0; // offering/choice id (unused for leave)
		};

		// The whole measured bar for one (content, width, anchor) combination. Rebuilt only when any of
		// those change (measure once, not per frame); hover state never rebuilds it.
		struct bar_layout
		{
			rect panel{};
			rect medallion{};
			int face_slot = -1; // the npc_portraits face slot for this NPC (-1 = no art); resolved here once
			int text_x = 0;
			int name_y = 0;
			int msg_y = 0;
			int msg_w = 0;
			std::vector<std::string> lines; // the full message, pre-wrapped to msg_w
			std::vector<bar_button> buttons;
		};

		// Re-resolves every displayed string from the content cache / lang and rebuilds the buttons; called
		// on each state change and once per update so a live cache push re-localizes the open conversation.
		void refresh_content();
		// the index of the bottom-row button under (x,y), or -1 - shared by hover / press / release hit-testing
		[[nodiscard]] int button_index_at(int x, int y) const;
		// (Re)measures m_layout for the current content at this anchor/width; cheap no-op when nothing changed.
		void ensure_layout(renderer& target, int anchor_bottom);
		void rebuild_layout(renderer& target, int anchor_bottom);
		// the face sprite index in npc_portraits for this NPC's internal name (-1 = no portrait art)
		[[nodiscard]] int face_slot_of(const std::string& internal_name) const;
		// contain-fit draw of one portrait sprite into dest (whole figure visible, centred, clipped)
		void draw_portrait_contained(renderer& target, std::size_t sprite_index, const rect& dest);
		void draw_portrait_frame(renderer& target, const rect& inner) const;
		// lazy-loads npc_portraits.pak on the first open (not every player meets an NPC every session)
		void ensure_portraits();

		screen_context& m_context;
		sprite_collection m_portraits{"npc_portraits"};
		bool m_portraits_loaded = false;

		state m_state = state::inactive;
		std::uint32_t m_npc_guid = 0;
		std::uint16_t m_creature_id = 0;
		std::uint32_t m_greeting_id = 0; // menu state: the rolled greeting
		std::uint32_t m_node_id = 0;     // node state: the current talk node

		// resolved display strings (cache lookups), refreshed per update for live localization pushes
		std::string m_npc_internal;
		std::string m_name_text;
		std::string m_role_text;
		std::string m_body_text;
		// the resolved button list (label + action + id, geometry-free); ensure_layout sizes + places them
		std::vector<bar_button> m_button_specs;

		ui_typewriter m_typewriter;
		double m_caret_seconds = 0.0; // the caret blink clock (runs while active)
		int m_hover_button = -1;
		int m_pressed_button = -1;

		// layout cache keys: rebuilt when the content generation, the window width, or the anchor moves
		bar_layout m_layout;
		bool m_layout_dirty = true;
		int m_layout_width = 0;
		int m_layout_anchor = 0;

		// the content-cache generation last folded into the resolved strings; update() re-resolves only when it
		// advances (a live localization push), not every frame
		std::uint64_t m_last_content_generation = 0;
	};

} // namespace hb::client
