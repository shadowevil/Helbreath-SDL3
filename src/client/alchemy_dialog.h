#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"
#include "inventory_panel.h" // panel_item
#include "item_drop_target.h" // a reagent dragged from the bag lands on a star point
#include "ui_controls.h"      // scroll_view
#include "ui_count_stepper.h"
#include "ui_layout.h" // row_list, progress_bar_layout
#include "rich_text.h"    // the empty book's notice
#include "ui_text_memo.h" // face_stamp

#include "shared/net/protocol.h" // brew_probe_answer, brew_slot, cook_count_max

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numbers>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// One input line of a known recipe.
	struct alchemy_ingredient
	{
		panel_item item;        // the icon source
		std::string name;       // localized, or the raw internal name when un-localized
		std::uint16_t need = 1; // units one brew consumes
	};

	// One recipe of the private book (known_recipes), resolved by the owner.
	struct alchemy_recipe_row
	{
		std::uint32_t recipe_id = 0;
		std::string name; // the output's item name
		panel_item output;
		std::uint16_t required_skill = 0;
		std::vector<alchemy_ingredient> inputs; // sorted by item id, as the wire sends them
	};

	// What the window reads each frame; the screen owns and refreshes it, so the window never reaches into the screen.
	struct alchemy_view
	{
		std::vector<alchemy_recipe_row> known;       // by required skill
		std::vector<std::uint16_t> unknown_skills;   // the "?" rows, ascending
		std::vector<std::uint32_t> reagent_item_ids; // ascending: what the star points take
		std::uint64_t book_revision = 0;             // bumped by every known_recipes
		int skill = 0;
		std::uint64_t bowl_guid = 0; // the bowl the window brews in: held whole while the window is open (0 = none)
		std::unordered_map<std::uint32_t, int> held; // item_id -> units in the bag, for the slots and the book
		struct bag_stack
		{
			std::uint64_t guid = 0;
			std::uint32_t item_id = 0;
			int units = 0; // the stack's units no OTHER window holds: what the points may take
		};
		std::vector<bag_stack> reagent_stacks; // the bag's reagent stacks: the window holds the units its slots name
		bool brewing = false;
		double brew_elapsed_seconds = 0.0;
		double brew_seconds = 0.0;
		int brews_left = 0; // the one running included
		// the latest probe answer (an answer to an older probe is dropped by the owner)
		hb::shared::net::brew_probe_answer probe = hb::shared::net::brew_probe_answer::nothing;
		std::uint32_t probe_recipe_id = 0;
		// the last brew that succeeded: its output rises from the pot and the line names it
		std::uint64_t brewed_revision = 0;
		panel_item brewed_output;
		std::string brewed_name;
	};

	struct alchemy_dialog_actions
	{
		std::function<void(std::span<const std::uint32_t> item_ids)> probe; // the slot types changed
		std::function<void(int count, std::span<const hb::shared::net::brew_slot> slots)> brew;
		std::function<void()> close;                                // the window is dismissed
		std::function<void()> recipe_unmet;                         // a book row the bag cannot complete was picked
		std::function<panel_item(std::uint32_t item_id)> make_item; // a catalog item for a slot's icon
	};

	// HB-0834: the alchemy cauldron. Six star-point slots take reagents dragged from the bag; the recipe book on the
	// right fills them; Brew spirals the slots into the pot while the brew_progress bar runs.
	class alchemy_dialog : public dialog, public item_drop_target
	{
	public:
		alchemy_dialog(std::string title, font& field_font, alchemy_view& view, alchemy_dialog_actions actions);

		void on_open(screen_context& ctx) override;
		void dismiss() override;
		void update(double step_seconds) override;
		void clear_hover() override;
		void on_press_outside() override { m_count.release_focus(); }

		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;
		[[nodiscard]] bool keeps_source_item() const override { return true; } // the slots only name bag items
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }

		// the bridge (and the book) fill the slots with a known recipe's lines
		void fill_from_recipe(std::uint32_t recipe_id);

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		[[nodiscard]] bool page_is_capturing() const override { return m_count.focused(); }
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// the cauldron art's star, in the art's own pixels (alchemy.md sect. 2, measured on the 395 px source)
		static constexpr float art_width_px = 395.0f;
		static constexpr float star_centre_x = 199.0f;
		static constexpr float star_centre_y = 159.0f;
		static constexpr std::size_t slot_count = hb::shared::net::brew_slot_count_max;
		static constexpr std::array<float, slot_count> star_tip_x{199.0f, 303.0f, 308.0f, 199.0f, 88.0f, 90.0f};
		static constexpr std::array<float, slot_count> star_tip_y{66.0f, 108.0f, 203.0f, 250.0f, 203.0f, 108.0f};
		static constexpr float slot_inward = 0.14f; // each slot sits this share of the way from its tip to the centre
		// slot contents (user, 2026-11-02): 75% of the bag icon, never under the floor; the well is the floor's box
		static constexpr float slot_icon_scale = 0.75f;
		static constexpr int slot_icon_floor = 32;
		static constexpr int slot_box = 36;
		// the brew (alchemy.md sect. 2): about 1.25 turns inward, shrinking and fading over the last quarter
		static constexpr double spiral_turns = 1.25;
		static constexpr double full_turn = 2.0 * std::numbers::pi;
		static constexpr double spiral_fade_from = 0.75;
		static constexpr double shake_peak_px = 2.5;
		static constexpr double shake_rate_x = 47.0; // radians per second: two unrelated rates read as a rattle
		static constexpr double shake_rate_y = 39.0;
		// the star glow (alchemy_cauldron frame 1, drawn additively over the pot): it pulses while a brew runs and
		// brightens, pulsing slowly, while the hint says "maybe" or "known"; idle, it is not drawn
		static constexpr std::size_t star_glow_frame = 1;
		static constexpr double brew_pulse_low = 0.25;
		static constexpr double brew_pulse_high = 0.85;
		static constexpr double brew_pulse_seconds = 1.2; // one full swell and fade
		static constexpr double hint_glow = 0.6;
		static constexpr double hint_pulse_depth = 0.1; // the hint's slow swell either side of hint_glow
		static constexpr double hint_pulse_seconds = 2.4;
		static constexpr double rise_seconds = 1.4; // the brewed potion rises and fades
		static constexpr int rise_px = 14;
		static constexpr double rise_fade_from = 0.6;
		// layout
		static constexpr int column_gap = 10;
		static constexpr int book_width = 214;
		static constexpr int line_gap = 4;
		static constexpr int control_gap = 6;
		static constexpr int field_w = 30;
		static constexpr int field_h = 20;
		static constexpr int band_pad = 3;
		static constexpr int row_h = 22;
		static constexpr int row_pad_x = 4;
		static constexpr int row_icon = 18;
		static constexpr int row_icon_gap = 6;
		static constexpr int need_row_h = 16;
		static constexpr int need_icon = 14;
		static constexpr int need_rows = static_cast<int>(slot_count);
		static constexpr int count_min = 1;
		static constexpr float unavailable_icon_opacity = 0.5f; // a greyed book row's icon
		static constexpr int need_min = 1; // a recipe line never needs fewer than one unit (guards the divide)
		static constexpr int count_max = hb::shared::net::cook_count_max;
		static constexpr int no_row = -1;
		static constexpr int no_slot = -1;
		static constexpr int unbuilt = -1;

		struct slot_content
		{
			std::uint32_t item_id = 0; // 0 = a free point
			int qty = 0;
			panel_item item;
			// the count's text, measured when the qty or the face changes
			int counted_qty = unbuilt;
			std::string count_text;
			int count_width = 0;
		};

		// what the line under the pot says; with its key it is rebuilt only on a change
		enum class line_state : std::uint8_t
		{
			none,
			drop_hint,
			brewed,
			matches,
			stirs,
		};

		// a book row's measured text, rebuilt when the book, the held counts or the face change
		struct need_line
		{
			std::string name;
			std::string count; // "held / needed"
			int count_width = 0;
			bool short_of = false;
		};

		[[nodiscard]] float art_scale() const;
		[[nodiscard]] int slot_centre_x(std::size_t slot) const;
		[[nodiscard]] int slot_centre_y(std::size_t slot) const;
		[[nodiscard]] rect slot_rect(std::size_t slot) const;
		[[nodiscard]] int slot_at(int x, int y) const;
		[[nodiscard]] int slot_of_item(std::uint32_t item_id) const;
		[[nodiscard]] int free_slot() const;
		[[nodiscard]] bool slots_empty() const;
		[[nodiscard]] int held_of(std::uint32_t item_id) const;
		[[nodiscard]] bool is_reagent(std::uint32_t item_id) const;
		[[nodiscard]] const alchemy_recipe_row* exact_match() const; // the known recipe the slots equal, types and counts
		[[nodiscard]] bool max_available() const; // the Max button is live: a recipe matches and no brew runs
		[[nodiscard]] bool can_brew() const; // the bag holds every slot's units for the chosen count, no brew runs
		[[nodiscard]] const alchemy_recipe_row* selected_recipe() const;
		[[nodiscard]] int slot_icon_side(screen_context& ctx, const slot_content& slot) const;

		void add_units(std::uint32_t item_id, int target_slot, int count);
		// the units a point of `item_id` can still take: what the bag frees to it, under the per-point cap
		[[nodiscard]] int room_for(std::uint32_t item_id) const;
		void slots_changed();
		void clear_slots();
		void follow_bag(); // a point whose item left the bag empties; the window holds the stacks its points name
		void press_brew();
		void rebuild_book(screen_context& ctx);
		void refresh_need_lines(screen_context& ctx);
		void place_rows();
		void place_controls();
		[[nodiscard]] int controls_width() const; // the count group with its Max, Brew and Clear
		[[nodiscard]] int brewable(const alchemy_recipe_row& recipe) const;
		// the bag's free units cover every input once (the units on the points count: they are held for this window)
		[[nodiscard]] bool can_complete(const alchemy_recipe_row& recipe) const;

		void draw_cauldron(renderer& target, screen_context& ctx);
		[[nodiscard]] double star_glow_strength() const; // 0 = not drawn
		void draw_slots(renderer& target, screen_context& ctx, int shake_x, int shake_y);
		void draw_line(renderer& target, screen_context& ctx);
		void draw_book(renderer& target, screen_context& ctx);
		void draw_needs(renderer& target, screen_context& ctx);

		alchemy_view& m_view;
		alchemy_dialog_actions m_actions;
		std::array<slot_content, slot_count> m_slots{};

		// geometry, from layout_page
		rect m_area{};
		rect m_pot{};
		rect m_line{};
		rect m_book{};
		rect m_band{};
		rect m_list{};
		rect m_needs{};
		int m_left_w = 0;
		int m_content_w = 0;
		int m_content_h = 0;
		int m_controls_y = 0;

		// the book
		row_list m_rows;
		scroll_view m_list_scroll;
		std::uint64_t m_built_revision = 0;
		bool m_book_built = false;
		std::vector<std::uint32_t> m_book_ids; // the known rows' recipe ids at the last build
		std::vector<std::string> m_skill_texts; // per row, right-aligned
		std::vector<int> m_skill_widths;
		int m_mark_width = 0; // the "?" of an unknown row, centred in its well
		face_stamp m_book_stamp;
		int m_skill_shown = unbuilt;
		std::string m_skill_label;
		int m_skill_label_width = 0;
		std::vector<need_line> m_need_lines;
		std::string m_needs_heading;
		int m_needs_recipe = unbuilt;
		std::vector<int> m_needs_held;
		face_stamp m_needs_stamp;
		std::uint32_t m_seen_probe_recipe = 0;
		rich_text::paragraph m_empty_notice;

		// the line under the pot
		line_state m_line_state = line_state::none;
		std::uint64_t m_line_key = 0; // the recipe or brew the text names
		std::string m_line_text;
		int m_line_width = 0;
		face_stamp m_line_stamp;
		face_stamp m_slot_stamp;
		progress_bar_layout m_bar{};
		int m_bar_brews = unbuilt;
		std::string m_bar_label;

		// the brew's animation
		double m_clock = 0.0;
		std::uint64_t m_seen_brewed = 0;
		double m_rise_age = rise_seconds; // seconds since the last brewed potion appeared; past rise_seconds = none
		bool m_brewed_since_change = false;

		count_stepper m_count;
		int m_count_high = count_max; // the stepper's top: what the bag can brew of the matched recipe
		std::vector<bag_hold> m_holds; // the bag units the window holds, rebuilt each update
		std::uint32_t m_book_fill = 0; // the recipe the book last filled the points with; 0 once the player changes them
		kit_button m_brew{ui_widgets::button_width::m, kit_button_role::primary};
		kit_button m_clear{ui_widgets::button_width::m};
		bool m_close_requested = false;
	};

} // namespace hb::client
