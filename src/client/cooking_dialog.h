#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"
#include "inventory_panel.h" // panel_item
#include "ui_count_stepper.h"
#include "ui_item_row.h"
#include "ui_layout.h" // progress_bar_layout, row_list
#include "ui_text_memo.h" // face_stamp

#include "shared/net/protocol.h" // cook_count_max

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// One input line of a recipe as the window shows it.
	struct cooking_ingredient
	{
		panel_item item;        // the icon source
		std::string name;       // localized, or the raw internal name when un-localized
		std::uint16_t need = 1; // units one craft consumes
	};

	// One recipe as the window lists it, resolved by the owner from the recipes cache (HB-0661).
	struct cooking_recipe_row
	{
		std::uint32_t recipe_id = 0;
		std::string name;     // the first output's item name
		std::string food_kind; // the input's material name (Meat / Fish / Bread), for the burn notice
		panel_item output;    // the card's icon
		std::uint16_t required_skill = 1;
		std::uint16_t cook_ms = 0;
		std::vector<cooking_ingredient> inputs;
	};

	// What the window reads each frame; the screen owns and refreshes it (bag counts, skill, the craft and the
	// despawn clock), so the window never reaches into the screen.
	struct cooking_station_view
	{
		std::vector<cooking_recipe_row> recipes;
		std::string skill_name;                     // the profession's localized name ("Cooking")
		int skill = 0;                              // the caller's skill in it
		std::unordered_map<std::uint32_t, int> held; // item_id -> units in the bag
		bool cooking = false;                       // a craft batch is running
		double craft_elapsed_seconds = 0.0;         // into the craft in hand
		double craft_seconds = 0.0;                 // that craft's length
		int crafts_left = 0;                        // the one running included
		bool owner = false;                         // the caller placed this station: the Despawn button shows
		bool in_tail = false;                       // the station is in its last seconds: Despawn is disabled
		double tail_seconds = 0.0;                  // the countdown the disabled button shows
	};

	struct cooking_dialog_actions
	{
		std::function<void(std::uint32_t recipe_id, int count)> cook;
		std::function<void()> cancel_cook; // the craft in hand stops
		std::function<void()> close;       // ask the server to end the window
		std::function<void()> despawn;     // owner only: the station goes into its tail
	};

	// HB-0661: the cooking station's window. The recipe list (greyed when the skill or the inputs are short), a
	// count with Max, the craft's progress bar, and Cook / Cancel (+ Despawn for the station's owner). Cancel stops
	// a craft in hand, otherwise it closes the window.
	class cooking_dialog : public dialog
	{
	public:
		cooking_dialog(std::string title, font& field_font, cooking_station_view& view, cooking_dialog_actions actions);

		void on_open(screen_context& ctx) override;
		void dismiss() override; // Close, Escape, a right-click: ask the server to end the window
		void clear_hover() override;
		void on_press_outside() override { m_count.release_focus(); }

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
		                              screen_context& ctx) override;
		void cancel_page_press() override;
		// the focused amount box owns the keys: the first Esc releases it, the next closes the window
		[[nodiscard]] bool page_is_capturing() const override { return m_count.focused(); }
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr int min_content_width = 300;
		static constexpr int max_content_height = 260; // a longer list scrolls
		static constexpr int content_pad = 6;
		static constexpr int card_height = 52; // item_row's icon + padding
		static constexpr int card_gap = 4;
		static constexpr int footer_row_gap = 6;
		static constexpr int button_gap = 6;
		static constexpr int field_w = 56;
		static constexpr int field_h = 20;
		static constexpr int max_gap = 10; // the count group -> the Max button
		static constexpr std::string_view input_separator = "   "; // between two inputs on a card's line
		static constexpr double full_opacity = 1.0;                 // the inputs line never fades
		static constexpr int count_min = 1;
		static constexpr int count_max = hb::shared::net::cook_count_max; // the wire's cap
		static constexpr int no_recipe = -1;
		static constexpr int not_cooking = -1;   // the bar's craft-count key while no batch runs
		static constexpr int no_countdown = -1;  // the despawn button's key outside the tail
		static constexpr int despawn_unbuilt = -2; // no label built yet
		static constexpr int unbuilt = -1;

		// One card's text, built when the held counts, the skill or the font change and not every frame.
		struct card_text
		{
			std::string requires_text; // "Cooking 30 required", for a recipe the skill is short of
			std::vector<int> haves;    // the held counts the inputs line was built for
			// the inputs line: one ink run per input ("{N}" in panel ink, or warning ink when short), the
			// "name held/needed" texts going in as arguments (server names are data, never markup)
			std::string inputs_markup;
			std::vector<std::string> input_texts;
			rich_text::paragraph inputs_line;
		};
		void refresh_card_text(screen_context& ctx);
		[[nodiscard]] int held_of(const cooking_ingredient& input) const;

		// the footer's rects for this footer band (placed on every draw and event, like the path window)
		void place_footer(const rect& footer, screen_context& ctx);
		void layout_footer(const rect& footer, screen_context& ctx); // geometry, only when the footer rect changes
		// units of the recipe the bag can craft right now (0 = a missing input)
		[[nodiscard]] int craftable(const cooking_recipe_row& recipe) const;
		[[nodiscard]] bool recipe_available(const cooking_recipe_row& recipe) const;
		[[nodiscard]] const cooking_recipe_row* selected_recipe() const;
		void press_cook();
		void press_cancel();
		void draw_recipe_odds(renderer& target, screen_context& ctx); // "Can make: N" and the success-chance bar
		// the Cook, Cancel and (owner) Despawn buttons, left to right
		[[nodiscard]] std::span<kit_button* const> action_row();

		cooking_station_view& m_view;
		cooking_dialog_actions m_actions;
		row_list m_rows; // the recipe cards: hover, selection, hit-test
		item_row m_item_row;
		rich_text::paragraph m_empty_notice; // no recipe known
		std::vector<card_text> m_card_text;
		int m_cached_skill = -1;
		int m_cached_label_height = 0; // a font re-bake changes the measured widths
		// footer text and geometry, rebuilt on change
		rect m_placed_footer{};
		bool m_footer_placed = false;
		int m_bar_crafts = -1;
		std::string m_bar_label;
		int m_despawn_seconds = despawn_unbuilt;
		std::string m_despawn_label;
		int m_chance_percent = unbuilt;
		std::string m_chance_label;
		int m_can_make = unbuilt;
		std::string m_can_make_text;
		int m_can_make_width = 0;
		face_stamp m_can_make_stamp; // the width was measured in this face bake
		rect m_info_band{}; // the footer's top line (the can-make count), placed in layout
		progress_bar_layout m_chance_bar{};
		int m_content_w = min_content_width;
		int m_content_h = 0;
		int m_footer_h = 0;
		int m_page_top = 0;

		count_stepper m_count; // the amount box between its -/+ studs
		kit_button m_max{ui_widgets::button_width::m};
		kit_button m_cook{ui_widgets::button_width::m, kit_button_role::primary};
		kit_button m_cancel{ui_widgets::button_width::m};
		kit_button m_despawn{ui_widgets::button_width::l};
		std::array<kit_button*, 3> m_action_row{&m_cook, &m_cancel, &m_despawn};
		progress_bar_layout m_bar{};
		bool m_close_requested = false;
	};

} // namespace hb::client
