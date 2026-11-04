#pragma once

#include "chat_command_input.h"
#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_list_popup.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_widget.h"
#endif

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The UI kit's command palette (HB-0612, lifted out of the chat overlay; HB-0479 / HB-0529 / HB-0570 / HB-0593): what a
// chat input shows while a '/' line is typed. Unresolved, every command the session holds, grouped by category with its
// description (recents first) or ranked against the typed word; resolved, the command's syntax with the current
// argument underlined, its parameters, and the value list for the parameter under the caret. Above that sits the wrapped
// hint strip (sending / refusal / live parse error), and after the caret the grey completion Tab takes. The rows are
// built from chat_command_input, measured once per change of the typed line, and drawn in the caller's direction.
namespace hb::client
{

	class font;

	class command_palette
	{
	public:
		struct faces
		{
			font& body;  // a row's syntax line and the strip
			font& small; // a category header, a description and a value's internal name
			font& emoji;
		};

		// Where the rows come from; built only when the palette rebuilds, never per frame.
		struct source
		{
			const chat_command_defs* commands = nullptr; // the session's list (nullptr = none held)
			std::span<const std::uint16_t> recent;       // recently used command ids, newest first
			const chat_value_provider* values = nullptr; // the item / creature / held-item lists
			const std::function<std::string(const std::string& key)>* resolve_text = nullptr; // cache key -> text
			// a parse verdict's localized line (the live error)
			const std::function<std::string(std::uint16_t code, const std::vector<std::string>& args)>* format_notice =
				nullptr;
		};

		// Everything besides the typed line that the rows depend on; any change rebuilds them.
		struct stamp
		{
			const chat_command_defs* commands = nullptr;
			std::size_t command_count = 0;
			std::uint64_t revision = 0; // the owner's: moves when value lists arrive or the recents change
			float scale = 0.0f;
			int width = 0;
			int line_height = 0; // the body face's, so a chat font change re-measures
			bool command_mode = false;

			[[nodiscard]] bool operator==(const stamp&) const = default;
		};

		// lang.json ids the palette draws (client UI text); category headers by chat_command_category value
		static constexpr std::array<std::string_view, 5> category_keys = {
			"chat.command.category.general", "chat.command.category.admin", "chat.command.category.movement",
			"chat.command.category.items", "chat.command.category.social"};
		static constexpr std::string_view id_recent = "chat.command.category.recent";
		static constexpr std::string_view id_none_match = "chat.command.none_match";
		static constexpr std::string_view id_none_available = "chat.command.none_available";

		// --- building ---

		[[nodiscard]] bool stale(const stamp& state, std::string_view typed) const;
		// Rebuilds and measures the rows for `typed` (the line without its '/'); `metrics` sizes rows and the wrap.
		void rebuild(const stamp& state, std::string_view typed, const source& from, const faces& face_set,
		             const list_popup_metrics& metrics);
		void invalidate() { m_built = false; }

		// --- state ---

		// listing matches or value candidates, so the arrows are the palette's
		[[nodiscard]] bool list_open() const;
		// the grey completion of the word under the caret: the highlighted value's rest, else the typed line's
		[[nodiscard]] std::string_view ghost(std::string_view typed, bool caret_at_end) const;
		// the shared parser's live verdict on the line (a bad value or a surplus argument); empty = none
		[[nodiscard]] const std::string& live_error() const { return m_live_error; }
		[[nodiscard]] const rect& panel() const { return m_list.panel(); }
		[[nodiscard]] const rect& strip() const { return m_strip; }
		// a point on the drawn panel or strip (a press there is the palette's, whatever it lands on)
		[[nodiscard]] bool contains(int pointer_x, int pointer_y) const
		{
			return m_list.contains(pointer_x, pointer_y) ||
			       (m_strip.width > 0 && m_strip.contains(pointer_x, pointer_y));
		}

		// --- input ---

		// Up / Down / Tab / Enter while it lists matches or values. true = consumed; `picked` then holds the line
		// (without its '/') once the highlighted row is taken, or stays empty when the key only moved the pick.
		bool handle_key(key_code key, std::string_view typed, std::optional<std::string>& picked);
		// the listed row under a pointer, or -1 (none, or the panel shows one resolved command)
		[[nodiscard]] int row_at(int pointer_x, int pointer_y) const;
		// the line (without its '/') once row `index` is taken: a command word and a space, or the value in place
		[[nodiscard]] std::string picked_line(int index, std::string_view typed) const;
		void hover(int index);
		// a wheel over the panel scrolls it by pixels; true = consumed
		bool wheel(int notches, int pointer_x, int pointer_y);

		// --- drawing ---

		// The strip (when `strip_text` says something) against the input's edge, then the panel past it.
		void render(renderer& target, const faces& face_set, const list_popup_anchor& anchor,
		            const list_popup_metrics& metrics, std::string_view strip_text, bool strip_pending);
		// forgets the drawn rects (nothing is shown)
		void hide();
		// the completion drawn grey at (x, y), right after the typed text (Tab takes it)
		static void draw_ghost(renderer& target, font& body, std::string_view ghost_text, int x, int y);

#ifdef DEF_CLAUDE_TESTING
		// the hint strip, the ghost, the empty notice and every row (the pick marked) as `<prefix>hint` /
		// `ghost` / `empty` / `row<N>` / `header<N>`, rects through `to_screen`
		void agent_widgets(std::vector<agent_widget>& out, std::string_view prefix,
		                   const std::function<rect(const rect&)>& to_screen, std::string_view strip_text,
		                   std::string_view ghost_text, const rect& ghost_area, bool pending) const;
#endif

	private:

		// one piece of the resolved command's syntax line; the one under the caret is underlined (HB-0529)
		struct syntax_piece
		{
			std::string text;
			bool current = false;
		};
		struct row
		{
			std::string syntax;               // "/gm [on|off]" or a parameter's "<name>" / "[name]"
			std::vector<syntax_piece> pieces; // the resolved header row only: the syntax split per argument
			rich_text::block syntax_laid;     // the syntax line (the current argument underlined), laid out ONCE
			int invoker_x = 0;                // a value row's internal name, this far right of the syntax start
			bool header = false;              // a category header: drawn, never picked
			rich_text::block description;     // from the loc cache, laid out to the panel ONCE
			std::string invoker;              // a match row's invoker (Tab completes it); empty on a parameter row
			bool is_value = false;            // HB-0570: a value candidate; `invoker` holds the value to insert
			int top = 0;                      // from the content top, in px
			int height = 0;                   // syntax line + description lines + padding
		};

		[[nodiscard]] static std::string parameter_label(const hb::shared::game::chat_command_parameter_def& param,
		                                                 const source& from);
		[[nodiscard]] static std::string syntax_of(const hb::shared::game::chat_command_def& entry, const source& from);
		[[nodiscard]] static std::string resolve(const source& from, const std::string& key);
		void build_resolved(const hb::shared::game::chat_command_def& entry, std::string_view typed,
		                    const source& from, std::vector<std::pair<row, std::string>>& built);
		void build_matches(const chat_command_word& word, const source& from,
		                   std::vector<std::pair<row, std::string>>& built);
		[[nodiscard]] bool pickable(std::size_t index) const;
		// HB-0840: the typed value already resolves exactly (a listed value, case included, or an id the parameter
		// reads), so Enter sends it rather than replacing it with the highlighted pick
		[[nodiscard]] bool typed_value_resolves(std::string_view word) const;
		void reveal(int index);
		// true when the value begins with the word, ignoring case (HB-0570); callers compare lengths
		[[nodiscard]] static bool word_prefixes_value(std::string_view word, std::string_view value);
		// where the word under the caret starts (just past the last space), and that word
		[[nodiscard]] static std::size_t word_start(std::string_view typed);
		[[nodiscard]] static std::string_view last_word(std::string_view typed);
		// the syntax line as spans: the current argument underlined, its leading space not
		[[nodiscard]] static std::vector<rich_text::span> syntax_spans(const row& listed);
		void draw_empty(renderer& target, const faces& face_set, const list_popup_anchor& anchor,
		                const list_popup_metrics& metrics, int strip_height);
		void draw_row(renderer& target, const faces& face_set, const list_popup_metrics& metrics, std::size_t index,
		              int row_y, int syntax_x) const;

		bool m_built = false;
		stamp m_stamp{};
		std::string m_typed;                // what the rows were built from
		std::vector<row> m_rows;
		bool m_resolved = false;            // rows are the resolved command's header + parameters
		bool m_values = false;              // HB-0570: the resolved panel lists value candidates
		bool m_optional_fresh = false;      // HB-0593: the caret starts a fresh word on an optional parameter
		// HB-0840: the current parameter's kind (whether a typed number is already an id)
		hb::shared::game::chat_value_kind m_value_kind = hb::shared::game::chat_value_kind::text_word;
		// the highlighted match or value (never a resolved parameter row), the scroll (px), wheel and press-to-row;
		// its view height starts as the ceiling the rows were built with and render cuts it to the room
		list_popup_rows m_list;
		int m_wheel_pixels = 0;             // one notch, from the metrics the rows were built with
		std::string m_ghost;                // the typed line's completion, built with the rows
		std::string m_empty_query;          // no command matches this query (empty = the list has rows)
		rich_text::block m_empty_laid;      // "No commands match" and the query in gold, laid out with the rows
		bool m_none_available = false;      // command mode with no commands held: the panel says so
		bool m_clipped = false;             // the last render had no room for a single row: not open to keys
		std::string m_live_error;
		rect m_strip{};
		// the hint strip's line, wrapped to the strip's width once per text, width and face
		rich_text::paragraph m_strip_line;
	};

} // namespace hb::client
