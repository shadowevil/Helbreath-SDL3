#pragma once

#include "font.h"
#include "renderer.h"
#include "ui_colors.h"

#include "shared/game/rich_text_parse.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// HB-0481: markup parsed ONCE into styled spans (shared/game/rich_text_parse.h has the syntax), laid out (wrapped +
// measured) once, then drawn by walking the runs; the draw never sees markup.
namespace hb::client
{
	class asset_archives;
}

namespace hb::client::rich_text
{
	// Loads the named markup colours from data/text_colors.json (name -> "#rrggbb") once at startup. A failure
	// leaves no names, so every [name] tag renders as plain text; hex and r,g,b colours still work.
	bool load_colours(const asset_archives& archives);

	// the markup -> spans step is shared with the server (visible length); layout and draw live here
	using hb::shared::game::rich_text::all_syntax;
	using hb::shared::game::rich_text::allowed_syntax;
	using hb::shared::game::rich_text::emoji_only_syntax;
	using hb::shared::game::rich_text::escape;
	using hb::shared::game::rich_text::markup_colour;
	using hb::shared::game::rich_text::no_syntax;
	using hb::shared::game::rich_text::plain_text;
	using hb::shared::game::rich_text::span;
	using hb::shared::game::rich_text::typed_syntax;
	using hb::shared::game::rich_text::visible_length;
	using hb::shared::game::rich_text::weight;

	// The faces a layout measures and draws with. A null bold or italic face falls back to a synthetic style of
	// `regular` (embolden / slant), chosen in ONE place (rich_text.cpp resolve), so a real face can replace it later.
	// A null emoji face leaves :emoji: as text.
	struct faces
	{
		font& regular;
		font* bold = nullptr;
		font* italic = nullptr;
		font* emoji = nullptr;
		float scale = 1.0f; // the draw scale; measuring follows it
		int line_gap = 0;   // extra px between rows (a dialog's paragraph spacing)
	};

	// the markup that closes a colour run
	inline constexpr std::string_view ink_close = "[/]";
	// the markup that opens a run in exactly `ink` ("[#rrggbb]"), so code can colour a slot in a kit colour without
	// relying on a named colour in data
	[[nodiscard]] std::string ink_open(const color& ink);
	// a layout width no one-line label ever reaches, so the label never wraps
	inline constexpr int unwrapped_width = 1 << 20;

	// the synthetic italic's lean, baked into the outline: x shifts this many px per px above mid-ascent
	inline constexpr float italic_slant = 0.2f;
	// a rule's drop shadow sits this many px down-right, as the glyphs' does (font::shadow_offset_pixels)
	inline constexpr float rule_shadow_offset = 1.0f;

	// One measured run on a row, at its x offset from the row's left.
	struct run
	{
		std::string text;
		std::vector<hb::shared::game::rich_text::source_range> sources; // per byte, into the parsed raw text
		weight face = weight::regular;
		bool italic = false;
		bool underline = false;
		bool strike = false;
		std::optional<color> ink;
		int emoji_codepoint = 0;
		int x = 0;
		int width = 0;
	};

	struct row
	{
		std::vector<run> runs;
		int width = 0;
	};

	// The laid-out block: rows wrapped to a width, every run measured. Build once; draw every frame.
	struct block
	{
		std::vector<row> rows;
		int line_height = 0;
		int height = 0;
		int wrap_width = 0;
	};

	enum class align : std::uint8_t
	{
		left,
		centre,
	};

	// HB-0840: one ink per template argument (entry i colours argument i's text over any colour around it; an empty
	// entry, or an argument past the end, keeps the surrounding ink): a tinted item's name inside a line
	using argument_inks = std::span<const std::optional<color>>;

	// A lang.json template and the arguments it takes (server content goes in as data, never parsed), and their inks.
	struct template_text
	{
		std::string text;
		std::vector<std::string> arguments;
		std::vector<std::optional<color>> argument_inks; // HB-0840: empty = every argument in the line's ink
	};

	// A paragraph a surface draws every frame but lays out ONCE: layout() re-parses and re-wraps only when the text,
	// arguments, their inks, syntax, face, scale or width change, so a per-frame call costs a comparison.
	class paragraph
	{
	public:
		const block& layout(std::string_view text, std::span<const std::string> arguments, allowed_syntax allowed,
		                    const faces& face_set, int width, argument_inks inks = {});
		// the block the last layout() built (empty before the first)
		[[nodiscard]] const block& laid() const { return m_block; }

	private:
		std::string m_text;
		std::vector<std::string> m_arguments;
		std::vector<std::optional<color>> m_argument_inks;
		allowed_syntax m_allowed{};
		const font* m_face = nullptr;
		int m_line_height = 0; // a pinned face re-baked in place (a UI rescale) keeps its address, not its metrics
		float m_scale = 0.0f;
		int m_line_gap = 0;
		int m_width = -1;
		block m_block;
	};

	// Every dialog body's shape in one call: `text` laid out once through `cache` at `width`, each row centred in
	// [left, left + width) from `top`. Returns the height drawn (rows x (line height + line_gap)).
	int draw_centred(renderer& target, paragraph& cache, std::string_view text, std::span<const std::string> arguments,
	                 allowed_syntax allowed, font& face, int line_gap, int left, int width, int top, const color& ink,
	                 const color& shadow = ui_colors::no_shadow, argument_inks inks = {});
	// HB-0618: a hint in the middle of `box` (an empty list's line): `text` laid out once through `cache` to the box's
	// width less `inset` either side, each row centred, the block centred top to bottom.
	void draw_centred_in(renderer& target, paragraph& cache, std::string_view text, allowed_syntax allowed, font& face,
	                     const rect& box, int inset, const color& ink, const color& shadow = ui_colors::no_shadow);

	// The shared parse with the client's tables: text_colors.json names and the emoji set.
	[[nodiscard]] std::vector<span> parse(std::string_view text, std::span<const std::string> arguments,
	                                      allowed_syntax allowed = all_syntax);
	// HB-0840: the same with an ink per argument (the shared parse's argument_inks)
	[[nodiscard]] std::vector<span> parse(std::string_view text, std::span<const std::string> arguments,
	                                      argument_inks inks, allowed_syntax allowed = all_syntax);
	// Greedy word wrap of the spans to `width`, each word measured in its own face.
	[[nodiscard]] block layout(const std::vector<span>& spans, const faces& face_set, int width);
	// The same with a narrower continuation: row 0 wraps to `first_width`, every later row to `continuation_width`
	// (chat's hanging indent; the caller offsets those rows).
	[[nodiscard]] block layout(const std::vector<span>& spans, const faces& face_set, int first_width,
	                           int continuation_width);
	// The common case in one call: a template parsed and laid out.
	[[nodiscard]] block make(std::string_view template_text, std::span<const std::string> arguments,
	                         const faces& face_set, int width);
	// Draws the block with its top at y; centre aligns each row inside [left, left + width).
	// `ink` colours runs without their own; `alpha` (0..1) fades everything, emoji included.
	void draw(renderer& target, const block& laid, const faces& face_set, int left, int width, float top,
	          align alignment, const color& ink, const color& shadow, double alpha);
	// One span's text (all of it, or a prefix of it) measured / drawn in its own face, unwrapped: for a single-line
	// edit field that places every character itself. An emoji span is its one glyph whatever `text` holds.
	[[nodiscard]] int measure_span(const span& part, std::string_view text, const faces& face_set);
	void draw_span(renderer& target, const span& part, std::string_view text, const faces& face_set, float x, float y,
	               const color& ink, const color& shadow);
	// The typewriter's unit count for a block: one per drawn character, one per emoji; spaces and markup cost none.
	[[nodiscard]] std::size_t visible_units(const block& laid);
	// the same count from parsed spans, before any layout (a wrap moves spaces, never units)
	[[nodiscard]] std::size_t visible_units(const std::vector<span>& spans);
	// Draws the first `budget` visible units of the block, left-aligned at (left, top); returns where the reveal
	// head stands (the x after the last drawn unit and that row's top) for a trailing caret.
	struct reveal_head
	{
		float x = 0.0f;
		float y = 0.0f;
	};
	reveal_head draw_revealed(renderer& target, const block& laid, const faces& face_set, float left, float top,
	                          const color& ink, const color& shadow, std::size_t budget);
	// One laid-out row's runs with its top-left at (x, y). `position_scale` stretches the measured run offsets, for a
	// row measured at one density and drawn at another (a say bubble under the world zoom); 1 otherwise.
	void draw_runs(renderer& target, const row& line, const faces& face_set, float x, float y, const color& ink,
	               const color& shadow, double alpha, float position_scale);
	// One row of a block with its top-left at (x, y): for a caller that places rows itself (chat).
	void draw_row(renderer& target, const block& laid, std::size_t row_index, const faces& face_set, float x, float y,
	              const color& ink, const color& shadow, double alpha);

	// The emoji shortcode alphabet (the picker's typing helpers): ':' + [a-z0-9_]+ + ':'.
	inline constexpr char emoji_delimiter = ':';
	[[nodiscard]] bool is_shortcode_char(char character);
	// Does a known ":shortcode:" end exactly at byte `index` of `text`? (the picker's anchor test)
	[[nodiscard]] bool emoji_ends_at(std::string_view text, std::size_t index);

	// Reveal-on-caret for an edit field: the raw byte offsets of the hidden markers to SHOW for a caret at `caret`.
	// A formatted region is a run of styled spans plus the hidden marker bytes on either side of it; while the caret
	// is inside it or touching its markers, its hidden bytes show (as plain text), every other region's stay hidden.
	[[nodiscard]] std::vector<std::size_t> revealed_markers(const std::vector<span>& spans, std::size_t raw_length,
	                                                        std::size_t caret);

#ifdef DEF_CLAUDE_TESTING
	// Parser checks, the argument-injection guard among them; false (and logged) on any failure.
	bool self_test();
#endif

} // namespace hb::client::rich_text
