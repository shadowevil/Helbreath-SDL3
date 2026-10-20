#pragma once

#include "content_box.h"   // kit_button - the dev footer buttons
#include "dialog.h"

#include "effect_player.h" // blend_mode (the override the dev blend buttons pick)
#include "spell_text.h"    // spell_lock + the element labels
#include "ui_colors.h"     // ui_colors::element_color - the element palette a row draws from
#include "ui_controls.h"   // toggle - the study footer's auto-advance checkbox
#include "ui_layout.h"     // row_list - the book and dev pages' selectable rows

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// A row's state while the book is STUDYING at a teacher (magic-shop.md sect. 5); a normal book ignores it.
	// While studying EVERY row shows its state where the mana sits, known ones included.
	enum class spell_study_state : std::uint8_t
	{
		known,        // already in the character's book: dimmed with "Known", and inert
		learnable,    // for sale, and every requirement and the gold met: normal ink, a click opens the confirm
		short_of,     // for sale, but a requirement or the gold is not met: the unmet figure red, and inert
		not_for_sale, // listed but never sold (spells.buyable = 0): dimmed with "Not for sale", and inert
	};

	// ONE ROW of the spell book; `id` resolves its server name and description through the cache (spells.md 4.2)
	// (see .claude/design/decisions/spell-book-and-shop-windows.md)
	struct spell_book_entry
	{
		std::string id;
		// The hb_world spell this row casts and the display catalog key its visuals play; 0 / empty = a debug
		// fixture that arms its local visual by `id` and never sends a cast request.
		std::uint16_t spell_id = 0;
		std::string display_id;
		int circle = 0;    // 0-9; which page of the book the row sits on
		int mana = 0;      // the cast cost after the worn mana save, drawn at the right of the row (0 = blank)
		int required_int = 0; // the INT that bought it; 0 = no requirement
		// The SPI the spell demands (0 = none; only the resurrection line has one). The server gates on it too,
		// so the book must show a spirit-gated spell as locked.
		int required_spirit = 0;
		// The item that must be WORN to cast it (items id, 0 = none; HB-0388), and whether it is not worn now. Display
		// only like the stat gates: the server refuses the cast with item_required regardless.
		std::uint16_t required_item_id = 0;
		bool item_unmet = false;
		// Cast only with free hands or a wand in the weapon hand (spells.requires_wand), and whether the worn gear
		// breaks that rule now; display only, the server refuses with hands_not_free.
		bool requires_wand = false;
		bool hands_unmet = false;
		// Always one of the five; Magic is the default for a spell that names no other (spells.md 4.73b).
		hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
		// Why this row cannot be cast right now. A locked row is drawn GREY WITH ITS REASON, never hidden: losing
		// the INT disables a spell, it never unlearns it (4.17).
		spell_text::spell_lock lock = spell_text::spell_lock::none;
		// Granted by worn gear and not learned (HB-0643): the row carries the "From equipment" marker.
		bool from_equipment = false;
		// The interim/raw description used when the cache holds no 'spell.<id>.description'. Empty for a real
		// row today (there is no spell cache resource yet), which simply draws no description section.
		std::string description;
		// Named values the description weaves in beyond mana / element / required INT, which the book derives
		// from the fields above. e.g. {"damage_min", "18"}. Empty for a real row until a cache row carries them.
		std::vector<spell_text::description_value> description_values;

		// --- study mode only (magic-shop.md sect. 5c.1); a normal book leaves these at their defaults
		spell_study_state study = spell_study_state::known;
		int price = -1; // what the teacher charges to learn it, in gold (-1 = not for sale); unknown rows only
		// The figures the player falls short of, from their OWN INT, SPI and gold - display only, the server
		// re-checks. Each draws red on its own, on a known row too.
		bool int_unmet = false;
		bool spirit_unmet = false;
		bool gold_unmet = false;
	};

	// What arming a row hands the screen: the display key its visuals play and the hb_world spell id the
	// arm/release pair carries on the wire. They travel together because the screen needs both.
	struct spell_arm
	{
		std::string display_id;
		std::uint16_t spell_id = 0; // 0 = no server spell (a debug fixture / the dev Magic page): nothing is sent
	};

	// The callbacks the spell book fires into the in-game screen. The effect/blend pair serves the dev effect
	// browser only; there is no Clear, since a right click in the WORLD clears the arm.
	struct spell_book_callbacks
	{
		std::function<void(const spell_arm&)> on_select_spell; // arm a spell
		std::function<void(const std::string&)> on_select_effect;
		std::function<void()> on_clear;
		std::function<void(std::optional<effect_player::blend_mode>)> on_set_blend;
		// STUDY MODE: Yes on a learnable row's confirm. Copied into the confirm, which can outlive the book (a
		// server end closes the book under it); the screen re-checks the study is still open.
		std::function<void(std::uint16_t spell_id)> on_learn_spell;
		// STUDY MODE: the auto-advance toggle was clicked; the screen persists the choice into game_settings
		// (magic-shop.md 5c.1, PM amendment 2026-09-15).
		std::function<void(bool on)> on_set_study_auto_advance;
		// What is left of a spell's cooldown, 1 just cast down to 0 ready; asked per drawn row (null = no cooldowns).
		std::function<double(std::uint16_t spell_id)> cooldown_fraction_of;
	};

	// THE PLAYER'S SPELL BOOK (spells.md 4.25 - 4.29): pages by CIRCLE, eight rows of name, element and mana a page.
	// Dev builds add the "Effects" and "Magic" pages; STUDY MODE (magic-shop.md 5c.1) turns it into the magic shop.
	class spell_book_dialog final : public dialog
	{
	public:
		// `spells` are the player's rows (any circle, any order). The dev-page lists are accepted in every build
		// so the constructor has one shape: members that change between configurations are an ODR trap.
		spell_book_dialog(std::vector<spell_book_entry> spells, std::vector<std::string> effect_ids,
		                  std::vector<std::string> preview_spell_ids, spell_book_callbacks callbacks);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		void clear_hover() override;
		void render_cursor_overlay(renderer& target, screen_context& ctx) override;

		// Drop the armed row when the SCREEN disarms on its own (a cast consumed it, a world right-click). Fires
		// no callback: re-entering on_select_spell would start a fresh wind-up.
		void clear_selection();

		// Replace the rows in place (a learn, or the spell cache arriving, while the book is open). The armed row is
		// carried by id and the circle kept, unless `after_learn` + studying + auto-advance moves to the next learnable one.
		void set_spells(std::vector<spell_book_entry> spells, bool after_learn = false);

		// Enter STUDY MODE on a FRESHLY MINTED book, before its first draw (the tab strip is built once, and a
		// studying book builds none). Opens on the lowest learnable circle; `auto_advance` seeds the footer toggle.
		void begin_study(std::string title, std::vector<spell_book_entry> rows, bool auto_advance);
		[[nodiscard]] bool studying() const { return m_studying; }

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;

		// The fixed, non-scrolling footer band: the circle strip on the book page, the dev buttons on the
		// dev pages.
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer,
		                              screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr int book_page = 0;
#ifdef DEF_CLAUDE_TESTING
		static constexpr int effects_page = 1; // dev only: the raw baked-effect browser
		static constexpr int magic_page = 2;   // dev only: every spells.json display entry, flat
#endif

		// The circles the strip offers - all ten always shown, an empty circle an empty page - and the wheel's clamp.
		static constexpr int first_circle = 0;
		static constexpr int last_circle = 9;
		static constexpr int circle_count = last_circle - first_circle + 1;

		// the size the panel is minted at, before on_open fits it to its content
		static constexpr int placeholder_width = 260;
		static constexpr int placeholder_height = 340;

		// --- the book page: row + list layout ---
		// The longest 1999 spell name plus headroom, so the circle strip, not the name, is what widens the panel.
		static constexpr int name_column_width = 207;
		static constexpr int mana_column_width = 34; // three digits of the digit face plus air; the cost is right-aligned in it
		static constexpr int column_gap = 8;
		static constexpr int row_pad_x = 8;
		static constexpr int row_pad_top = 3;
		static constexpr int row_pad_bottom = 5;
		static constexpr int element_indent = 12; // the element line sits in from the name, as a subordinate of it
		// Rows shown before the page scrolls: the deepest circle of the 64-spell catalogue (spells.md 4.25).
		static constexpr int visible_rows = 8;
		static constexpr int fit_min_rows = 4; // the fewest rows the view fit leaves on show at a large UI scale

		// The faces beyond the pinned dialog label: black_chancery for names, the digit face for the mana
		// costs - black_chancery's old-style figures wander off a shared baseline (4.26). The circle numerals
		// stay on the pinned title face.
		static constexpr float name_face_height = 19.0f;
		static constexpr float mana_face_height = 14.0f;

		// --- the circle strip (footer band): ten numerals equally spaced across the full panel width ---
		static constexpr int strip_pad_x = 10;
		static constexpr int strip_pad_top = 6;
		static constexpr int strip_pad_bottom = 8;
		static constexpr int strip_min_cell = 18; // the narrowest a numeral cell may get before the panel has to grow

		// the tooltip waits for the cursor to REST on a row (longer than the settings hint's 0.45s; spells.md 4.28)
		static constexpr double tooltip_dwell_seconds = 1.0;
		// the stat values the book weaves into every description: mana, INT, SPI, element
		static constexpr std::size_t woven_stat_count = 4;

		static constexpr std::string_view unmet_open = "[unmet]"; // an unmet requirement figure, as markup
		static constexpr std::string_view unmet_close = "[/]";

		// study mode: the auto-advance row above the strip; pad_x matches the strip's own so the two bands
		// read as one footer.
		static constexpr int study_toggle_pad_x = strip_pad_x;
		static constexpr int study_toggle_pad_y = 4;

		// The five dev footer buttons, in draw/hit order (Clear disarms; the rest set the blend override).
		enum class dev_button
		{
			clear,
			blend_default, // use the effect's JSON default_blend
			blend_add,
			blend_alpha,
			blend_none
		};

		// dev pages only, but declared in every build like the dev member state below, so the two never drift
		static constexpr std::size_t dev_button_count = 5;
		static constexpr int blend_button_count = 4; // blend_default .. blend_none, the top dev footer row
		static constexpr std::size_t dev_page_count = 2; // the effects and magic pages, one selected row each
		static constexpr std::size_t dev_slot_effects = 0;
		static constexpr std::size_t dev_slot_magic = 1;
		static constexpr int dev_row_height = 16;
		static constexpr int dev_text_pad_x = 6;
		static constexpr int dev_btn_gap = 4;
		static constexpr int dev_footer_pad = 3;
		static constexpr std::array<std::string_view, dev_button_count> dev_button_labels{"Clear", "Def", "Add",
		                                                                                  "Alpha", "None"};
		static constexpr std::array<std::string_view, dev_button_count> dev_button_ids{
			"clear", "blend_default", "blend_add", "blend_alpha", "blend_none"};

		// the open circle's rows, rebuilt on a circle change so every pass of a frame agrees on what row 3 is
		void rebuild_visible();
		void set_circle(int circle);
		// The row metrics, measured ONCE at open (coding_standards.md sect. 14): font_cache reports LOGICAL
		// metrics, so the numbers hold at any density.
		void measure_metrics(screen_context& ctx);
		[[nodiscard]] int strip_height() const; // the circle strip band: separator, padding and the numeral line
		// Lays the ten numeral cells out across the footer band. Equal cells across the full width inside the
		// side padding, each numeral centred in its own cell - so the strip never wraps and never bunches.
		void layout_circle_cells(const rect& footer);
		// The strip's own band: the footer, minus the auto-advance row on top while studying - one helper so
		// render, events and the agent report carve it the same way.
		[[nodiscard]] rect circle_strip_footer(const rect& footer) const;
		// STUDY MODE: the auto-advance toggle's row, pinned to the footer's top edge (magic-shop.md 5c.1, PM
		// amendment 2026-09-15) - the footer beside the circle strip it toggles the behaviour of.
		void layout_study_toggle(const rect& footer);
		void draw_row_tooltip(renderer& target, screen_context& ctx, const spell_book_entry& entry) const;
		// A spell's name; while it cools down (`cooldown` 1 -> 0) the shroud ink covers the letters, receding from the
		// top down so the normal ink shows over a growing slice of them.
		void draw_name_with_shroud(renderer& target, font& name_font, const std::string& text, int x, int row_y,
		                           int name_y, const color& ink, double cooldown) const;

		// STUDY MODE: the dimmed state word ("Known" / "Not for sale") the row tail and its tooltip share; empty
		// for the priced states, which draw the gold price instead.
		[[nodiscard]] static std::string_view study_state_label(const spell_book_entry& entry);

		// STUDY MODE: a row's tail on every row - the state where the mana sits, and the requirement figures
		// (each unmet one red) at the end of the element line. The caller draws the name and element.
		void render_study_tail(renderer& target, screen_context& ctx, const spell_book_entry& entry, int right,
		                       int name_y, int sub_y) const;
		// STUDY MODE: a click on a learnable row opens the Yes / No confirm naming the spell and its price. Nothing
		// is asked of the server until Yes.
		void open_learn_confirm(const spell_book_entry& entry, screen_context& ctx);
		// STUDY MODE: the next circle after `from`, wrapping, that holds a learnable row (nullopt when none does).
		// begin_study passes last_circle to get the lowest; the auto-advance passes the circle being read.
		[[nodiscard]] static std::optional<int> next_learnable_circle(const std::vector<spell_book_entry>& spells,
		                                                              int from);

#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] const std::vector<std::string>& dev_page_items(int page) const;
		[[nodiscard]] static std::size_t dev_slot(int page); // the page's m_dev_selected_row index
		void layout_dev_buttons(const rect& footer, sprite& buttons);
		// two rows of the kit XS buttons (their frame's size, measured in measure_metrics) and the pads
		[[nodiscard]] int dev_footer_height() const
		{
			return dev_footer_pad * 2 + m_dev_button_size.height * 2 + dev_btn_gap;
		}
		[[nodiscard]] bool dev_button_is_lit(dev_button which) const;
		// dev_button::clear's own case body (handle_page_footer_event): drops the armed row and tells the
		// screen, same as a live release's right-click-in-world clear.
		void dev_clear_clicked();
		void dev_blend_clicked(dev_button which); // the blend buttons' case body: set the override
		// STUDY MODE: a row's agent-report state - "learnable", "not_for_sale", "known" or "short_of:<figures>"
		// (e.g. "short_of:int+gold"), so a script can assert the red figures without a screenshot.
		[[nodiscard]] static std::string agent_study_state(const spell_book_entry& entry);
		[[nodiscard]] static std::string agent_short_of_figures(const spell_book_entry& entry); // "int+gold"
#endif

		std::vector<spell_book_entry> m_spells;
		std::vector<std::size_t> m_visible; // indices into m_spells for the open circle, in authored order
		spell_book_callbacks m_callbacks;

		int m_circle = first_circle;
		// the book page's rows (one per visible spell, laid out by layout_page); its hover is the hovered row. The
		// armed spell is m_selected_index, keyed by spell rather than row, so it survives a circle change.
		row_list m_book_rows;
		int m_selected_index = -1; // the armed row, as an index into m_spells (survives a circle change)
		bool m_studying = false;   // study mode (begin_study); never left in place - the screen re-mints the book

		// measured once at open
		int m_row_height = 0;
		int m_name_line = 0;
		int m_element_line = 0;
		int m_circle_line = 0;
		int m_content_width = 0;

		std::array<rect, circle_count> m_circle_cells{};
		int m_hover_circle = -1;
		int m_pressed_circle = -1;

		// STUDY MODE: the auto-advance toggle, drawn and reported only while studying. Its value IS the setting
		// (seeded by begin_study, persisted by the screen), so there is no separate bool to drift.
		toggle m_study_toggle;
		int m_study_toggle_row_height = 0; // measured once at open, beside the other row metrics

		// the tooltip's dwell clock, for the row the cursor has rested on
		double m_hover_seconds = 0.0;
		int m_timed_row = -1; // the row m_hover_seconds is counting for

		// dev pages (always members, never conditionally compiled - see the constructor note)
		std::vector<std::string> m_effect_ids;
		std::vector<std::string> m_preview_spell_ids;
		row_list m_dev_rows; // the active dev page's rows; the selection lives per page in m_dev_selected_row
		std::array<int, dev_page_count> m_dev_selected_row{-1, -1}; // per dev page (effects, magic)
		// the dev footer's kit buttons, in dev_button order; a blend pick stays latched (its pressed frame)
		std::array<kit_button, dev_button_count> m_dev_buttons{
			kit_button{ui_widgets::kit_btn_xs_normal}, kit_button{ui_widgets::kit_btn_xs_normal},
			kit_button{ui_widgets::kit_btn_xs_normal}, kit_button{ui_widgets::kit_btn_xs_normal},
			kit_button{ui_widgets::kit_btn_xs_normal}};
		rect m_dev_button_size{}; // the kit XS frame's own size
		std::optional<effect_player::blend_mode> m_blend; // nullopt = use the effect's JSON default_blend
		// each study row's requirement figures, laid out once per spell (render_study_tail runs every frame)
		mutable std::unordered_map<std::uint16_t, rich_text::paragraph> m_requirement_text;
	};

} // namespace hb::client
