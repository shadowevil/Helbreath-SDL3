#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_box.h" // kit_button
#include "dialog.h"
#include "object_shadows.h"
#include "rich_text.h"   // paragraph - the no-pick notice
#include "ui_controls.h" // slider, toggle
#include "ui_layout.h"   // row_list - the Place tab's card grid
#include "ui_stepper.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The in-game Object Editor (HB-0755, merging the HB-0680 shadow editor), a DEF_CLAUDE_TESTING authoring tool with two
// tabs for the picked object. Shadow: its display's shadow knobs as steppers, add / remove shadow, a time-of-day
// slider that previews the sun everywhere, and Save / Revert; edits preview live through
// object_shadows::set_session_edit and Save writes dev/object_shadows.local.json. Footprint: which tiles its catalog
// type blocks; the owner toggles tiles from world clicks and saves dev/object_footprints.local.json at once (a
// not-authored placement's art instead, into dev/object_display_footprints.local.json).
// HB-0802 adds two tabs. Pivot: nudges the pivot of the armed card's (else the picked object's) display id; the owner
// applies it live and Save writes dev/object_pivots.local.json; HB-0803's ground-layer toggle on the same tab applies
// live and writes dev/object_draw_layers.local.json at once. Place: every object art the client can draw as a
// card grid; a card arms placement and the owner sets it on the clicked tile (dev/object_placements.local.json). Its
// footer moves, removes or reverts the picked object (a placement's entry, or a server object's spawn override).
// The window opens without a pick (on the Place tab); Shadow and Footprint then ask for one.
namespace hb::client
{

	struct screen_context;

	class object_editor_dialog : public closable_dialog
	{
	public:
		// what the Pivot tab reads; the owner pushes it after every change
		struct pivot_view
		{
			std::uint16_t display_id = 0; // 0 = nothing armed or picked
			int pivot_x = 0;              // the first frame's pivot (every frame moves with it)
			int pivot_y = 0;
			std::size_t frames = 0;
			bool edited = false;  // an override moves it
			bool unsaved = false; // moved since the last save
			bool ground = false;  // HB-0803: it draws in the ground layer (object_draw_layers)
		};
		// what the Place tab's footer reads
		struct place_view
		{
			std::size_t on_map = 0;       // dev placements on the current map
			std::size_t not_authored = 0; // of those, the ones the server does not stream
			std::size_t overrides = 0;    // server objects moved or removed on the current map
		};
		// the picked object, for the Place tab's Move / Remove / Revert row
		struct pick_view
		{
			std::uint16_t display_id = 0; // 0 = nothing picked
			int x = 0;                    // the tile it stands on now (a removed one: where it stood)
			int y = 0;
			bool placement = false;       // a dev placement; otherwise a server object
			bool moved = false;
			bool removed = false;
			bool moving = false;          // Move pressed: its ghost follows the cursor
		};
		// the owner's draw of one card's art, fitted into `box`
		using card_art_draw = std::function<void(renderer&, std::uint16_t display_id, const rect& box)>;
		// what the Footprint tab reads; the owner pushes it after every change
		struct footprint_view
		{
			bool cache_held = false; // the footprint resource has arrived, so the type's tiles are known
			std::size_t tiles = 0;
			bool edited = false;     // an override replaces the type's footprint
			std::size_t edited_types = 0;
		};

		object_editor_dialog();

		// per pick: the object being edited and the sky t the slider starts at; `by_display` = a not-authored placement,
		// whose footprint is edited for its art (HB-0802), not for a catalog type
		void configure(std::uint16_t display_id, std::uint32_t gameobject_id, std::size_t placements, double time01,
		               bool by_display);
		// the slider moved: the owner freezes the sky at this t
		void set_on_time(std::function<void(double)> on_time) { m_on_time = std::move(on_time); }
		// Revert type / Clear all were pressed (Clear asks first)
		void set_footprint_actions(std::function<void()> on_revert_type, std::function<void()> on_clear_request);
		void set_footprint_view(const footprint_view& view);
		void set_status(std::string text) { m_status = std::move(text); }
		// the pick went (closed, streamed out): Shadow and Footprint ask for a new one
		void clear_target();

		// HB-0802 Pivot tab: a nudge (dx, dy px), Save and Revert reach the owner, which pushes the view back
		void set_pivot_actions(std::function<void(int, int)> on_nudge, std::function<void()> on_save,
		                       std::function<void()> on_revert);
		void set_pivot_view(const pivot_view& view);
		void set_pivot_status(std::string text) { m_pivot_status = std::move(text); }
		// HB-0803: the Pivot tab's ground-layer toggle flipped (the owner applies and saves it at once)
		void set_ground_action(std::function<void(bool)> on_ground) { m_on_ground = std::move(on_ground); }
		// HB-0802 Place tab: the display ids listed (once), how a card's art is drawn, and what arming and Remove last do
		void set_catalog(std::vector<std::uint16_t> display_ids);
		void set_card_art(card_art_draw draw) { m_card_art = std::move(draw); }
		// on_arm(display id) on a card press (0 = disarmed); on_remove_last drops the newest placement on this map
		void set_place_actions(std::function<void(std::uint16_t)> on_arm, std::function<void()> on_remove_last);
		void set_place_view(const place_view& view);
		// Move / Remove / Revert on the picked object reach the owner, which pushes the pick view back
		void set_pick_actions(std::function<void()> on_move, std::function<void()> on_remove,
		                      std::function<void()> on_revert);
		void set_pick_view(const pick_view& view);
		// the owner disarmed (Escape, right-click): the card's highlight goes
		void disarm();
		void set_place_status(std::string text) { m_place_status = std::move(text); }
		void show_place_page();

		[[nodiscard]] bool has_target() const { return m_has_target; }
		[[nodiscard]] std::uint16_t display_id() const { return m_display_id; }
		[[nodiscard]] std::uint32_t gameobject_id() const { return m_gameobject_id; }
		[[nodiscard]] bool footprint_page() const { return active_page() == footprint_page_index; }
		[[nodiscard]] bool pivot_page() const { return active_page() == pivot_page_index; }
		[[nodiscard]] bool place_page() const { return active_page() == place_page_index; }
		[[nodiscard]] std::string_view page_name() const;
		[[nodiscard]] std::uint16_t armed_display_id() const { return m_armed; }
		[[nodiscard]] std::size_t catalog_size() const { return m_catalog.size(); }
		// the cards the last frame drew: only those inside the scroll view (the bridge proves the grid is virtual)
		[[nodiscard]] std::size_t cards_drawn() const { return m_cards_drawn; }

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		// world clicks reach the owner (picks and footprint toggles); the world stays undimmed so shadows can be judged
		[[nodiscard]] bool blocks_world_input() const override { return false; }
		[[nodiscard]] bool dims_world() const override { return false; }

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx) override;
		void clear_hover() override { m_cards.clear_hover(); }
		void cancel_page_press() override;
		[[nodiscard]] bool page_is_capturing() const override;
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;

	private:
		// One stepper row: a knob read and written as an integer (percent for the scales).
		struct knob_row
		{
			std::string_view id;       // the bridge widget stem ("offset_x" -> offset_x_minus / offset_x_plus)
			std::string_view lang_key; // the row label
			int low = 0;
			int high = 0;
			int step = 1;
			int (*get)(const object_shadows::caster&) = nullptr;
			void (*set)(object_shadows::caster&, int) = nullptr;
			kit_stepper stepper{stepper_glyphs::minus_plus, true}; // the middle-button hold repeats
			rect field{};
		};

		static constexpr int shadow_page_index = 0;
		static constexpr int footprint_page_index = 1;
		static constexpr int pivot_page_index = 2;
		static constexpr int place_page_index = 3;
		static constexpr std::size_t knob_count = 7;
		static constexpr int pivot_text_lines = 3; // heading, frames, status (over the X, Y and ground rows)
		static constexpr int pivot_reach = 4096;   // a pivot nudge stops this far from 0 either way
		// the card grid: a card is at least this wide; its art box over a one-line display id
		static constexpr int card_min_width = 88;
		static constexpr int card_art_height = 64;
		static constexpr int card_gap = 6;
		static constexpr int card_pad = 4;
		static constexpr int footer_bands = 2; // the Place footer's button bands: the pick row, the counts row
		// 0 reads as "no override" for the two row knobs (auto-detected contact row, no crop)
		static constexpr int row_knob_high = 4096;
		static constexpr float time_step = 0.01f; // the sky t moves in whole percent
		static constexpr int percent_step = 5;
		static constexpr int percent_low = 5;
		static constexpr int footprint_text_lines = 5; // heading, tiles, two hint lines, status

		// panel geometry, measured once in on_open and shared with layout_page; every tab shares the width, which the
		// Place tab's card grid sets (the base sizes the window once, not per tab)
		static constexpr int content_w = 440;
		static constexpr int pad = 8;
		static constexpr int row_h = 24;
		static constexpr int field_w = 56;
		static constexpr int line_gap = 4;
		static constexpr int placeholder_width = 360;
		static constexpr int placeholder_height = 420;

		void layout_shadow(const rect& area, screen_context& ctx);
		void layout_footprint(const rect& area, screen_context& ctx);
		void render_shadow(renderer& target, const rect& area, screen_context& ctx);
		void render_footprint(renderer& target, const rect& area, screen_context& ctx);
		bool handle_shadow_event(const event& incoming, screen_context& ctx);
		bool handle_footprint_event(const event& incoming, screen_context& ctx);
		void apply_knob(knob_row& row, int steps);
		void push_edit();        // the entry changed: preview it
		void pull_entry();       // m_entry from the live table (after a revert or a configure)
		void add_shadow();
		void remove_shadow();
		void save();
		void revert();
		void revert_type();
		void clear_request();
		void refresh_buttons();
		void rebuild_footprint_text();
		[[nodiscard]] std::string_view footprint_revert_label() const; // Revert type, or Revert art for a placement
		void layout_pivot(const rect& area, screen_context& ctx);
		void layout_place(const rect& area, int top_y);
		void render_pivot(renderer& target, const rect& area, screen_context& ctx);
		void render_place(renderer& target, const rect& area, screen_context& ctx);
		void render_no_target(renderer& target, const rect& area, screen_context& ctx);
		bool handle_pivot_event(const event& incoming, screen_context& ctx);
		bool handle_place_event(const event& incoming, screen_context& ctx);
		void place_footer_buttons(const rect& footer, screen_context& ctx);
		[[nodiscard]] rect place_counts_band(const rect& footer) const; // the footer's bottom band
		[[nodiscard]] rect place_pick_band(const rect& footer) const;   // the band over it
		void pivot_save();
		void pivot_revert();
		void remove_last();
		void stop_placing();
		void pick_move();
		void pick_remove();
		void pick_revert();
		[[nodiscard]] static std::string time_text(double time01);

		std::uint16_t m_display_id = 0;
		std::uint32_t m_gameobject_id = 0;
		std::size_t m_placements = 0;
		bool m_footprint_by_display = false; // the Footprint tab edits the art's footprint, not a type's
		object_shadows::caster m_entry{};
		std::function<void(double)> m_on_time;
		std::function<void()> m_on_revert_type;
		std::function<void()> m_on_clear_request;
		footprint_view m_footprint{};
		std::string m_status;
		std::string m_heading;   // "Object <id>", built when the target changes
		std::string m_time_text; // the slider's reading, built when it moves
		std::string m_type_text; // the Footprint tab's heading, built when the target changes
		std::string m_tiles_text; // its tile count, built when the view changes
		int m_content_h = 0;
		bool m_has_target = false; // an object is picked (configure); Shadow and Footprint need one
		rich_text::paragraph m_no_target_notice; // one laid-out notice per text: a cache holds one text
		rich_text::paragraph m_pivot_notice;
		rich_text::paragraph m_place_notice;

		// Pivot tab
		pivot_view m_pivot{};
		std::function<void(int, int)> m_on_pivot_nudge;
		std::function<void()> m_on_pivot_save;
		std::function<void()> m_on_pivot_revert;
		std::string m_pivot_heading; // built when the view changes
		std::string m_pivot_frames;
		std::string m_pivot_status;
		kit_stepper m_pivot_x{stepper_glyphs::minus_plus, true};
		kit_stepper m_pivot_y{stepper_glyphs::minus_plus, true};
		toggle m_ground; // HB-0803: draws on the ground
		std::function<void(bool)> m_on_ground;
		rect m_pivot_x_field{};
		rect m_pivot_y_field{};
		kit_button m_pivot_revert{ui_widgets::button_width::l};
		kit_button m_pivot_save{ui_widgets::button_width::l, kit_button_role::primary};

		// Place tab
		std::vector<std::uint16_t> m_catalog;
		std::vector<std::string> m_card_labels; // each card's display id, built once with the catalog
		row_list m_cards;
		card_art_draw m_card_art;
		std::function<void(std::uint16_t)> m_on_arm;
		std::function<void()> m_on_remove_last;
		std::uint16_t m_armed = 0;
		place_view m_place{};
		std::string m_place_counts; // built when the view changes
		std::string m_place_status;
		std::size_t m_cards_drawn = 0;
		int m_card_height = 0;     // measured once in on_open: art box, the label line, the pads
		int m_place_footer_h = 0;  // measured once in on_open: the status line over the counts and buttons
		int m_card_columns = 0; // the grid's columns as last laid out; a width change refills the rows
		kit_button m_remove_last{ui_widgets::button_width::l};
		kit_button m_stop{ui_widgets::button_width::l};
		// the picked object's row, over the counts
		pick_view m_pick{};
		std::string m_pick_text; // built when the view changes
		std::function<void()> m_on_pick_move;
		std::function<void()> m_on_pick_remove;
		std::function<void()> m_on_pick_revert;
		kit_button m_pick_move{ui_widgets::button_width::m};
		kit_button m_pick_remove{ui_widgets::button_width::m};
		kit_button m_pick_revert{ui_widgets::button_width::m};

		std::array<knob_row, knob_count> m_knobs;
		toggle m_casts;
		slider m_time;
		kit_button m_add{ui_widgets::button_width::l};
		kit_button m_remove{ui_widgets::button_width::l};
		kit_button m_revert{ui_widgets::button_width::l};
		kit_button m_save{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_close{ui_widgets::button_width::l};
		kit_button m_revert_type{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_clear{ui_widgets::button_width::l};
		kit_button m_footprint_close{ui_widgets::button_width::l};
	};

} // namespace hb::client

#endif
