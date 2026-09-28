#pragma once

#include "dialog.h"

#include "effect_player.h" // blend_mode (the override the dev blend buttons pick)
#include "spell_text.h"    // spell_lock + the element labels
#include "ui_colors.h"     // ui_colors::element_color - the element palette a row draws from
#include "ui_controls.h"   // toggle - the study footer's auto-advance checkbox

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// Where a row stands while the book is STUDYING at a teacher (.claude/design/plans/completed/magic-shop.md sect. 5). A book in its
	// normal mode holds only the spells the player knows, so every row it draws is `known` - and the normal book
	// ignores this field entirely, drawing name, element and mana as it always has. While studying, EVERY row
	// draws its state where the mana would sit, the known ones included: a studying book is a shop, and a row that
	// says nothing about itself reads as one more thing to buy.
	enum class spell_study_state : std::uint8_t
	{
		known,        // already in the character's book: dimmed with "Known", and inert
		learnable,    // for sale, and every requirement and the gold met: normal ink, a click opens the confirm
		short_of,     // for sale, but a requirement or the gold is not met: the unmet figure red, and inert
		not_for_sale, // listed but never sold (spells.buyable = 0): dimmed with "Not for sale", and inert
	};

	// ONE ROW of the player's spell book. Everything on it except the description is a number or a code the
	// client can draw on its own; the NAME and the DESCRIPTION are server-authored content and are NOT here -
	// they resolve through the content cache at render time by `id` ('spell.<id>.name' /
	// 'spell.<id>.description', .claude/design/plans/spells.md 4.2), so a cache push re-localizes an open book on the
	// next frame with nothing re-sent.
	//
	// `id` is therefore doing three jobs at once and they agree by construction: the arm key the screen casts
	// by, the localization entity, and the RAW fallback shown until the string arrives - which is the house
	// rule working, not a gap (an un-localized book reads `blizzard`).
	struct spell_book_entry
	{
		std::string id;
		// The world.db spells(id) this row casts, and the display catalog key its visuals play. `id` above is
		// the spell's INTERNAL name, which is the localization entity and the raw fallback; these two are the
		// other jobs it used to do alone, split out because the cache states them independently and they are
		// free to differ. 0 / empty = a row with no server spell behind it (a debug fixture): it arms and plays
		// its local visual by `id` and no cast request is ever sent for it.
		std::uint16_t spell_id = 0;
		std::string display_id;
		int circle = 0;    // 0-9; which page of the book the row sits on
		int mana = 0;      // the cast cost, drawn at the right of the row (0 = costs nothing, drawn blank)
		int required_int = 0; // the INT that bought it; 0 = no requirement
		// The SPI the spell demands; 0 = no requirement, which is every spell but the resurrection line today.
		// It rides beside required_int because the server gates on BOTH and, until the cache row carried this,
		// the book showed a spirit-gated spell as castable and the cast gate refused it.
		int required_spirit = 0;
		// Always one of the five: 0 is Magic, the default element of a spell that names no other
		// (.claude/design/plans/spells.md 4.73b), so the row and the tooltip always name one.
		hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
		// Why this row cannot be cast right now. A locked row is drawn GREY WITH ITS REASON and never
		// hidden: losing the INT disables a spell, it never unlearns it (4.17), so a row that disappeared
		// would read to the player as a purchase that disappeared.
		spell_text::spell_lock lock = spell_text::spell_lock::none;
		// The interim/raw description used when the cache holds no 'spell.<id>.description'. Empty for a real
		// row today (there is no spell cache resource yet), which simply draws no description section.
		std::string description;
		// Named values the description weaves in beyond mana / element / required INT, which the book derives
		// from the fields above. e.g. {"damage_min", "18"}. Empty for a real row until a cache row carries them.
		std::vector<spell_text::description_value> description_values;

		// --- study mode only (.claude/design/plans/completed/magic-shop.md sect. 5c.1); a normal book leaves these at their defaults
		spell_study_state study = spell_study_state::known;
		int price = -1; // what the teacher charges to learn it, in gold (-1 = not for sale); unknown rows only
		// Which figures the player falls short of, computed from their OWN INT, SPI and gold. DISPLAY ONLY - the
		// server re-checks every one of them and stays the authority. Any one set on a for-sale row makes it
		// short_of, and each set figure draws red on its own - on a KNOWN row too, where it says the spell in the
		// book can no longer be cast rather than that it cannot be bought.
		bool int_unmet = false;
		bool spirit_unmet = false;
		bool gold_unmet = false;
	};

	// The callbacks the spell book fires back into the in-game screen. Selecting a spell arms it (and starts
	// its wind-up); the effect/blend pair drives the DEV effect browser only and is inert in a release build,
	// where that page does not exist. There is no Clear: a right click in the WORLD clears the arm.
	// What arming a row hands the screen: the display catalog key the client's own visuals play, and the
	// world.db spell id the arm/release pair carries. The two travel together because the screen needs BOTH -
	// one to pick the visual, one to name the spell on the wire - and a screen holding only the string would
	// have to look the number back up through a display_id that is not the cache's key.
	struct spell_arm
	{
		std::string display_id;
		std::uint16_t spell_id = 0; // 0 = no server spell (a debug fixture / the dev Magic page): nothing is sent
	};

	struct spell_book_callbacks
	{
		std::function<void(const spell_arm&)> on_select_spell; // arm a spell
		std::function<void(const std::string&)> on_select_effect;
		std::function<void()> on_clear;
		std::function<void(std::optional<effect_player::blend_mode>)> on_set_blend;
		// STUDY MODE: Yes on a learnable row's confirm - ask the teacher to teach this spell. Copied into the
		// confirm window rather than reached through the book, because the confirm can outlive the book (a server
		// end closes the book under an open confirm); the screen re-checks that the study is still open.
		std::function<void(std::uint16_t spell_id)> on_learn_spell;
		// STUDY MODE: the auto-advance toggle was clicked (magic-shop.md 5c.1, PM amendment 2026-09-15). The
		// book holds only the SESSION control's live value; the screen persists it into game_settings so the
		// choice survives a restart.
		std::function<void(bool on)> on_set_study_auto_advance;
	};

	// THE PLAYER'S SPELL BOOK (.claude/design/plans/spells.md 4.25 - 4.29). It pages by CIRCLE: a bottom strip of
	// plain text 0-9, four font colours for normal / hover / pressed / current, equally spaced across the full
	// panel width and never wrapping (the panel widens instead). The wheel is REGION-AWARE: over a list long
	// enough to overflow the page it scrolls that list, and everywhere else - the circle strip, a list that
	// fits - it changes circle, without wrapping. The page shows EIGHT rows, which is exactly what the
	// deepest circle of the full catalogue holds, so the common case never scrolls at all.
	// A row carries the spell name in black_chancery with its element beneath it in that element's colour,
	// indented and smaller, and the mana cost on the right in avqest - the split is measured, not taste
	// (4.26): black_chancery has old-style figures whose baselines vary by 254 units in a 1000-unit em, so ten
	// numerals in a column read as broken. There is no MP pool in the dialog; the HUD already carries it.
	//
	// Hovering a row for one second raises the ITEM tooltip's design at the item tooltip's own numbers
	// (tooltip_style.h) with one binding changed - the name pins to the calligraphic face.
	//
	// THE OLD DEV BOOK LIVES ON BEHIND DEF_CLAUDE_TESTING as two extra pages: "Effects", the raw baked-asset
	// browser (which must never ship - it is an asset list, not a player surface), and "Magic", the flat list
	// of every spells.json display entry, which is how effect authoring arms a spell that no character has
	// learned. A release build has neither and shows a single untabbed page.
	//
	// STUDY MODE (.claude/design/plans/completed/magic-shop.md sect. 5c.1) turns the same book into the magic shop: the rows are
	// every spell the teacher lists plus every spell the player knows, and EVERY row shows its requirement and
	// its study state - the price, "Known" or "Not for sale" - where the mana sits. Nothing arms while studying.
	class spell_book_dialog final : public dialog
	{
	public:
		// `spells` are the player's rows (any circle, any order - the book buckets them). `effect_ids` and
		// `preview_spell_ids` feed the two dev pages and are accepted in every build so the constructor has one
		// shape: a class whose members change between configurations is an ODR trap.
		spell_book_dialog(std::vector<spell_book_entry> spells, std::vector<std::string> effect_ids,
		                  std::vector<std::string> preview_spell_ids, spell_book_callbacks callbacks);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		void clear_hover() override;
		void render_cursor_overlay(renderer& target, screen_context& ctx) override;

		// Drop the armed row. Called when the SCREEN disarms on its own - a cast consumes its spell, and a
		// right click in the world cancels one - so the book must stop showing a state the screen no longer
		// holds. Fires no callback: the screen already knows, and re-entering through on_select_spell would
		// start a fresh wind-up.
		void clear_selection();

		// Replace the player's rows in place. The book is minted by a factory when it opens, so without this a
		// spell_learned (or the spell cache arriving) while it is open would not show until the player closed
		// and reopened it. The armed row is carried across by its id, not its index: the new list may order or
		// gate the rows differently, and an index would silently arm a different spell. The open circle is kept,
		// in either mode - a learn refreshes a studying book in place, on the page the player was reading -
		// UNLESS `after_learn` is set, the book is studying, and the auto-advance toggle is on: then, if the
		// circle just re-seated no longer holds a row in spell_study_state::learnable, the book moves to the
		// next circle that does (magic-shop.md sect. 5c.1, PM amendment 2026-09-15). `after_learn` is false for
		// every other reason rows get rebuilt (a stat or gold change, the spell cache arriving) - those must
		// never page the book out from under a player who is simply reading it.
		void set_spells(std::vector<spell_book_entry> spells, bool after_learn = false);

		// Enter STUDY MODE. Call it on a FRESHLY MINTED book, before its first draw: the tab strip is built once, at
		// the first draw, and a studying book builds none - which is how the dev pages stay hidden while studying.
		// The screen therefore mints a new book to enter study mode and mints another to leave it, and the dialog
		// manager carries the window's position across both. `title` is the finished "studying with <teacher>" line
		// and `rows` the study rows. Drops any armed row and opens on the lowest circle holding a spell the player
		// can learn right now, or circle 0 when there is none. `auto_advance` seeds the footer toggle from the
		// player's persisted game_settings choice (default on).
		void begin_study(std::string title, std::vector<spell_book_entry> rows, bool auto_advance);
		[[nodiscard]] bool studying() const { return m_studying; }

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;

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

		// The circles the strip offers, and the clamp the wheel obeys. Ten pages, 0 through 9, always all
		// shown: a circle with nothing in it is an empty page, not a missing numeral - the strip is a fixed
		// scale the player learns the shape of, and hiding an entry would move every other one.
		static constexpr int first_circle = 0;
		static constexpr int last_circle = 9;
		static constexpr int circle_count = last_circle - first_circle + 1;

		// --- the book page: row + list layout ---
		// The longest 1999 spell name plus headroom, so the row is bounded VERTICALLY instead - which is why
		// the circle strip, not the name, is what can widen the panel.
		static constexpr int name_column_width = 207;
		static constexpr int mana_column_width = 34; // three digits of avqest plus air; the cost is right-aligned in it
		static constexpr int column_gap = 8;
		static constexpr int row_pad_x = 8;
		static constexpr int row_pad_top = 3;
		static constexpr int row_pad_bottom = 5;
		static constexpr int element_indent = 12; // the element line sits in from the name, as a subordinate of it
		// Rows shown before the page scrolls: the deepest circle the 64-spell catalogue reaches
		// (spells.md 4.25, measured 2026-09-08) - so the common case never scrolls at all.
		static constexpr int visible_rows = 8;

		// The two faces beyond the pinned dialog label: black_chancery for names, avqest for the mana numerals
		// - black_chancery's old-style figures wander off a shared baseline (spells.md 4.26).
		static constexpr float name_face_height = 19.0f;
		static constexpr float mana_face_height = 14.0f;

		// --- the circle strip (footer band) ---
		// Ten numerals equally spaced across the panel's full width; the panel widens to fit them (see
		// on_open) rather than wrapping.
		static constexpr int strip_pad_x = 10;
		static constexpr int strip_pad_top = 6;
		static constexpr int strip_pad_bottom = 8;
		static constexpr int strip_min_cell = 18; // the narrowest a numeral cell may get before the panel has to grow
		static constexpr color strip_separator{90, 78, 60, 180}; // the thin rule above the band

		// How long the cursor must rest on a row before its tooltip appears; longer than the settings hint's
		// 0.45s dwell (spells.md 4.28) - a full inspect panel that must not flash past as the mouse crosses.
		static constexpr double tooltip_dwell_seconds = 1.0;

		static constexpr color row_hover{255, 255, 255, 38};    // faint wash under the hovered row
		static constexpr color row_selected{120, 180, 255, 74}; // the armed row stays lit

		static constexpr int requirement_gap = 6; // study mode: air between a row's INT and SPI figures

		// study mode: the auto-advance row above the strip; pad_x matches the strip's own so the two bands
		// read as one footer.
		static constexpr int study_toggle_pad_x = strip_pad_x;
		static constexpr int study_toggle_pad_y = 4;

		static constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// The five dev footer buttons, in draw/hit order (Clear disarms; the rest set the blend override).
		enum class dev_button
		{
			clear,
			blend_default, // use the effect's JSON default_blend
			blend_add,
			blend_alpha,
			blend_none
		};

		// dev pages only, but declared unconditionally like the dev member state below - a constant that
		// vanished in release would drift from the members that never do.
		static constexpr int dev_row_height = 16;
		static constexpr int dev_text_pad_x = 6;
		static constexpr int kit_btn_w = 44; // the kit_btn_xs baked art, measured rather than guessed
		static constexpr int kit_btn_h = 17;
		static constexpr int dev_btn_gap = 4;
		static constexpr int dev_footer_pad = 3;
		static constexpr int dev_footer_height = dev_footer_pad * 2 + kit_btn_h * 2 + dev_btn_gap;
		static constexpr std::array<std::string_view, 5> dev_button_labels{"Clear", "Def", "Add", "Alpha", "None"};

		// The rows of the circle currently open, as indices into m_spells - rebuilt when the circle changes
		// rather than filtered per frame, because three passes a frame (content height, layout, render) plus
		// the event pass all walk it and they must agree on what row 3 is.
		void rebuild_visible();
		[[nodiscard]] int row_at(int local_y) const; // the visible-row index under a y, or -1
		void set_circle(int circle);
		// The row metrics, measured ONCE at open (coding_standards.md sect. 14): a TrueType advance is linear
		// in the bake size and font_cache reports LOGICAL metrics, so the numbers are the same at any density
		// and there is nothing per-frame to re-measure.
		void measure_metrics(screen_context& ctx);
		// Lays the ten numeral cells out across the footer band. Equal cells across the full width inside the
		// side padding, each numeral centred in its own cell - so the strip never wraps and never bunches.
		void layout_circle_cells(const rect& footer);
		// The circle strip's OWN band within the footer: the whole footer while not studying, or the footer
		// minus the auto-advance toggle's row on top of it while studying (layout_study_toggle lays that row
		// out against the footer directly). Kept as one function so render, events and the agent-bridge report
		// carve the footer the same way - three call sites that used to repeat the same `if (m_studying)` once
		// each are exactly the kind of drift a shared helper exists to prevent.
		[[nodiscard]] rect circle_strip_footer(const rect& footer) const;
		// STUDY MODE: the auto-advance toggle's row, pinned to the footer's top edge (magic-shop.md 5c.1, PM
		// amendment 2026-09-15) - the footer beside the circle strip it toggles the behaviour of.
		void layout_study_toggle(const rect& footer);
		void draw_row_tooltip(renderer& target, screen_context& ctx, const spell_book_entry& entry) const;

		// STUDY MODE: the row's DIMMED state word - "Known" or "Not for sale" - shared by the row's own tail
		// (render_study_tail) and its tooltip's footer (draw_row_tooltip), so the two are built from the same
		// switch and can never disagree (magic-shop.md sect. 5). Empty for the two PRICED states (learnable,
		// short_of), which draw the gold price instead (draw_gold_price) rather than a lang string.
		[[nodiscard]] static std::string_view study_state_label(const spell_book_entry& entry);

		// STUDY MODE: the tail of a row - its state (the price, "Known" or "Not for sale") where the mana sits,
		// and the requirement figures at the end of the element line, each unmet one red. Drawn for EVERY row
		// while studying, known ones included (magic-shop.md sect. 5). `name_y` / `sub_y` are the two text lines
		// of the row; the name and the element are drawn by the caller, as for every row.
		void render_study_tail(renderer& target, screen_context& ctx, const spell_book_entry& entry, int right,
		                       int name_y, int sub_y) const;
		// STUDY MODE: a click on a learnable row opens the Yes / No confirm naming the spell and its price. Nothing
		// is asked of the server until Yes.
		void open_learn_confirm(const spell_book_entry& entry, screen_context& ctx);
		// STUDY MODE: the lowest circle - searching from `from + 1` upward, then WRAPPING to the lowest - that
		// still holds a row in spell_study_state::learnable (magic-shop.md sect. 5c.1). Shared by two callers
		// rather than duplicated: begin_study's OPENING page (`from = last_circle`, so the wrap starts the scan
		// at circle 0 and the result is simply "the lowest circle with one anywhere") and, when the auto-advance
		// toggle is on, set_spells after a learn empties the circle being read (`from` = that circle, which is
		// exactly "upward, then wrap" - the same scan one step later). nullopt when nothing anywhere is
		// learnable; a caller then leaves the circle untouched.
		[[nodiscard]] static std::optional<int> next_learnable_circle(const std::vector<spell_book_entry>& spells,
		                                                              int from);

#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] const std::vector<std::string>& dev_page_items(int page) const;
		void layout_dev_buttons(const rect& footer);
		[[nodiscard]] bool dev_button_is_lit(dev_button which) const;
		// dev_button::clear's own case body (handle_page_footer_event): drops the armed row and tells the
		// screen, same as a live release's right-click-in-world clear.
		void dev_clear_clicked();
		// STUDY MODE: the agent-bridge report value for a row's state - "learnable", "not_for_sale", "known",
		// or "short_of:<figures>" naming each unmet one (e.g. "short_of:int+gold") - so a script can assert the
		// red figures without a screenshot (magic-shop.md 5c.1).
		[[nodiscard]] static std::string agent_study_state(const spell_book_entry& entry);
#endif

		std::vector<spell_book_entry> m_spells;
		std::vector<std::size_t> m_visible; // indices into m_spells for the open circle, in authored order
		spell_book_callbacks m_callbacks;

		int m_circle = first_circle;
		rect m_area{};   // the book page's scrolling list viewport (from layout_page)
		int m_top_y = 0; // the page's scrolled content top (row i sits at m_top_y + i * m_row_height)
		int m_hover_row = -1;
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

		// STUDY MODE: the auto-advance toggle (magic-shop.md 5c.1, PM amendment 2026-09-15) - drawn and hit
		// tested only while m_studying, so a normal book never shows or reports it. Its own value IS the
		// setting: begin_study seeds it from the player's persisted game_settings choice and every click fires
		// on_set_study_auto_advance so the screen can persist the new one; there is no separate bool to drift
		// out of step with it.
		toggle m_study_toggle;
		int m_study_toggle_row_height = 0; // measured once at open, beside the other row metrics

		// The tooltip's dwell: a row's tooltip appears only once the cursor has RESTED on it, so tooltips do
		// not strobe as the mouse crosses the list.
		double m_hover_seconds = 0.0;
		int m_timed_row = -1; // the row m_hover_seconds is counting for

		// dev pages (always members, never conditionally compiled - see the constructor note)
		std::vector<std::string> m_effect_ids;
		std::vector<std::string> m_preview_spell_ids;
		int m_dev_hover_row = -1;
		std::array<int, 2> m_dev_selected_row{-1, -1}; // per dev page (effects, magic)
		std::array<rect, 5> m_dev_button_rects{};
		int m_dev_hover_button = -1;
		std::optional<effect_player::blend_mode> m_blend; // nullopt = use the effect's JSON default_blend
	};

} // namespace hb::client
