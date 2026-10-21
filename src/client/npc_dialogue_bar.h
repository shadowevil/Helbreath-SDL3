#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "content_box.h"  // kit_button
#include "rich_text.h"
#include "screen.h"       // screen_context (fonts, ui kit, content cache) + events
#include "sprite_collection.h"
#include "ui_colors.h" // role_color
#include "ui_typewriter.h"

#include "shared/game/dialogue.h" // offering_kind
#include "shared/net/protocol.h"   // npc_offering_row

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	// The in-world NPC conversation bar (decisions/npc-dialogue.md): face medallion, name + role, a typewritten
	// message and the offering / choice buttons plus Leave. All server text resolves through the cache by id.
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
		std::function<void(std::uint32_t npc_guid, std::uint32_t offering_id)> m_on_offering;
		// whether an offering shows for our player (citizenship asks for a capped Traveler, a profession trainer an
		// unlearned profession); unset = all
		std::function<bool(const hb::shared::net::npc_offering_row& offering)> m_offering_shown;
		// HB-0519: whether our player is a combatant; the engagement button's label follows it (unset = civilian)
		std::function<bool()> m_is_combatant;
		std::function<void(std::uint32_t npc_guid, std::uint32_t choice_id)> m_on_choice;
		std::function<void(std::uint32_t npc_guid)> m_on_leave;

		// true when consumed; the world stays visible but not clickable behind an open conversation
		bool handle_event(const event& incoming);
		// true when the point lies on the drawn bar (panel or medallion): the owner offers the bar the pointer ahead of
		// the dialog stack there, since the bar draws above the windows (HB-0627)
		[[nodiscard]] bool covers_point(int point_x, int point_y) const;
		// a modal took the pointer: no button stays pressed for a later release
		void cancel_press();
		void update(double step_seconds);
		// anchor_bottom is the bar's BOTTOM edge: the owner passes just above the HUD action bar
		void render(renderer& target, int anchor_bottom);

#ifdef DEF_CLAUDE_TESTING
		// the bridge's widget report of the button row, from the same cached layout the clicks hit-test;
		// `live` is the owner's verdict on whether input can reach the bar (a modal swallows every event)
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
			back, // local: a talk root climbs back to the offering menu (no wire message)
			leave,
		};

		struct bar_button
		{
			rect area{};
			ui_widgets::button_width width = ui_widgets::button_width::m; // the kit width this button draws at (native size)
			std::string label;
			button_action action = button_action::leave;
			std::uint32_t id = 0; // offering/choice id (unused for leave)
		};

		// the measured bar for one (content, width, anchor): rebuilt only when one of those changes
		struct bar_layout
		{
			rect panel{};
			rect medallion{};
			int face_slot = -1; // the npc_portraits face slot for this NPC (-1 = no art); resolved here once
			int text_x = 0;
			int name_y = 0;
			int msg_y = 0;
			int msg_w = 0;
			rich_text::block body; // the full message as rich text (authored: all_syntax), laid out once to msg_w
			std::vector<bar_button> buttons;
			std::vector<kit_button> controls; // one kit button per entry of `buttons`, seated on its area
		};

		// re-resolves every displayed string and the buttons, on a state change or a live cache push
		void refresh_content();
		// the cache stamp of what the bar reads (the NPC, its dialogue and their text): a push of anything else
		// leaves the bar alone
		[[nodiscard]] std::uint64_t content_revision() const;
		[[nodiscard]] std::vector<bar_button> resolve_button_specs() const; // the offerings or choices, then Leave
		// true when the current node is the entry node of one of this NPC's talk offerings
		[[nodiscard]] bool at_talk_root() const;
		// true when `node_id` is the entry node of one of this NPC's talk offerings
		[[nodiscard]] bool is_talk_root(std::uint32_t node_id) const;
#ifdef DEF_CLAUDE_TESTING
		// a data-authored "(back)": a branch choice of the current node that leads to a talk root (HB-0361)
		[[nodiscard]] bool is_back_choice(std::uint32_t choice_id) const;
#endif
		void return_to_menu(); // the talk root's Back: the offering menu again, same rolled greeting
		// the lang id of a functional offering's label; empty for a kind that stays hidden (quest)
		[[nodiscard]] static std::string_view offering_label_id(hb::shared::game::offering_kind kind, bool combatant);
		// the dialogue body's faces: regular, synthetic bold / italic, the emoji atlas
		[[nodiscard]] rich_text::faces body_faces() const;
		void activate(const bar_button& button); // fire the clicked button's action
		void release_buttons();                  // drops every button's hover and held press (a state change)
		// (Re)measures m_layout for the current content at this anchor/width; cheap no-op when nothing changed.
		void ensure_layout(renderer& target, int anchor_bottom);
		void rebuild_layout(renderer& target, int anchor_bottom);
		// the face sprite index in npc_portraits for this NPC's internal name (-1 = no portrait art)
		[[nodiscard]] int face_slot_of(const std::string& internal_name) const;
		// contain-fit draw of one portrait sprite into dest (whole figure visible, centred, clipped)
		void draw_portrait_contained(renderer& target, std::size_t sprite_index, const rect& dest);
		void draw_portrait_frame(renderer& target, const rect& inner) const;
		// the face sprite of a portrait slot (the pak's baked cast order is body, face per slot)
		[[nodiscard]] static std::size_t face_sprite_of(int slot)
		{
			return static_cast<std::size_t>(slot * sprites_per_portrait + face_sprite_offset);
		}
		// lazy-loads npc_portraits.pak on the first open (not every player meets an NPC every session)
		void ensure_portraits();

		// general.hba "data/npc_portraits.json": creature INTERNAL name -> npc_portraits slot, a client art mapping only
		// (who is interactable is the server's dialogue cache)
		void load_portrait_slots();
		// drops manifest slots whose face has no baked art, so no lookup can land on the empty fallback sprite
		void drop_slots_without_art();

		static constexpr int sprites_per_portrait = 2; // body, face
		static constexpr int face_sprite_offset = 1;
		static constexpr std::string_view portraits_group = "sprites/npc_portraits";
		static constexpr std::string_view portrait_slots_path = "data/npc_portraits.json";
		static constexpr int no_face_slot = -1; // an NPC the manifest does not list shows no face
		// far past any npc_portraits pak, small enough that slot * sprites_per_portrait never overflows
		static constexpr std::int64_t max_portrait_slot = 1023;
		// must match npc_portraits.json "bake_density", so a frame's footprint is recovered as atlas / density
		static constexpr float portrait_bake_density = 2.0f;
		static constexpr int content_pad = 5; // air past the content_box border slice (coding_standards/ui-kit.md)
		static constexpr int portrait_frame_px = 2; // the bronze portrait frame's thickness

		// bar geometry (the test screen's polished values, unchanged)
		static constexpr int bar_edge_margin = 14;         // gap from the window's left/right edges
		static constexpr float bar_width_fraction = 0.75f; // 25% narrower than the full view width, then centred
		static constexpr int bar_medallion_h = 84;         // fixed headshot height; the WIDTH follows the face aspect
		static constexpr int bar_name_gap = 6;             // name/role line -> first dialogue line
		static constexpr int bar_text_button_gap = 10;     // last dialogue line -> button row
		static constexpr int bar_btn_gap = 7;              // gap between the buttons (their size comes from the kit)
		static constexpr int bar_role_gap = 10;            // gap between the name and the role text on the shared line
		static constexpr int bar_role_baseline_nudge = 4;  // the smaller role font sits this far below the name's top

		// typewriter beat: a silent hold, a quick reveal, a slow caret (see .claude/design/decisions/npc-dialogue.md)
		static constexpr double typewriter_hold_seconds = 0.5;
		static constexpr double typewriter_chars_per_second = 60.0;
		static constexpr int caret_blink_ms = 1000;
		static constexpr int caret_width = 6;
		static constexpr int caret_height_inset = 2; // the caret block is the line height minus this

		static constexpr int button_label_pad = 8; // a kit button label keeps at least this much air per side

		// client chrome labels (lang.json); choice labels are server content and never come from here
		static constexpr std::string_view back_label_id = "npc.action.back";
		static constexpr std::string_view leave_label_id = "npc.action.leave";

		static constexpr color role_color = ui_colors::gold_label;

		screen_context& m_context;
		sprite_collection m_portraits{"npc_portraits"};
		bool m_portraits_loaded = false;
		bool m_portrait_slots_read = false; // the manifest is read once, even when the art fails to load
		std::unordered_map<std::string, int> m_portrait_slots; // filled with the art on the first open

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

		// layout cache keys: rebuilt when the content generation, the window width, or the anchor moves
		bar_layout m_layout;
		// the last pointer position the bar heard, so buttons minted by a re-list start with the right hover
		int m_pointer_x = -1;
		int m_pointer_y = -1;
		bool m_layout_dirty = true;
		int m_layout_width = 0;
		int m_layout_anchor = 0;

		// the content_revision the strings were resolved against; update() re-resolves when it advances
		std::uint64_t m_last_content_generation = 0;
		bool m_last_combatant = false; // the engagement the button labels were resolved against
	};

} // namespace hb::client
