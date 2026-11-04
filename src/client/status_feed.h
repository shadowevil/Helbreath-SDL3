#pragma once

#include "renderer.h"
#include "rich_text.h"
#include "screen.h" // screen_context: the fonts, the target and the live settings

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	// What a status line is about; picks its ink (ui_colors::status_feed_*).
	enum class status_kind : std::uint8_t
	{
		info,     // something the player did, or that happened to them
		loot,     // an item or gold gained
		warning,  // an action the player tried was refused, or a mild need (getting hungry)
		alert,    // the player is in danger (low health, starving)
		progress, // a level or another step forward
		world,    // a line from the world itself
	};

	// HB-0480: the status feed, the standard surface for general status messages. Lines appear at the bottom of
	// the top-centre quarter of the window, push older ones up, and fade out status_feed_seconds after arriving.
	class status_feed
	{
	public:
		explicit status_feed(screen_context& context);

		// The common case: a lang.json line by id, its "{}" filled with `arguments` (inserted as text, never markup).
		void push(status_kind kind, std::string_view lang_id, std::vector<std::string> arguments = {});
		// HB-0840: push() with argument `inked_argument` drawn in `ink` (an item name in its tint, through the parse's
		// argument inks); no ink = push()
		void push_inked(status_kind kind, std::string_view lang_id, std::vector<std::string> arguments,
		                std::size_t inked_argument, const std::optional<color>& ink);
		// A line that must never be read as markup (server-authored text shown whole).
		void push_plain(status_kind kind, std::string text);
		void clear();
		void update(double step_seconds);
		void render(renderer& target);

#ifdef DEF_CLAUDE_TESTING
		// What the bridge reports: each live line, oldest first.
		struct line_snapshot
		{
			status_kind kind = status_kind::info;
			std::string text;              // the markup gone
			std::vector<std::string> bold; // each bold run as drawn
			int rows = 0;
			float top = 0.0f;
			double alpha = 0.0;
		};
		[[nodiscard]] std::vector<line_snapshot> snapshot() const;
		[[nodiscard]] static std::string_view kind_name(status_kind kind);
		// The bridge's feed_push: `text` parsed as a template with every syntax, in the body face or the title face
		// (which has no bold twin, so its bold is synthetic); false for an unknown kind or face name.
		bool push_markup_for_test(std::string_view kind, std::string_view text, std::string_view face_name);
#endif

	private:
		// the area: the middle third of the window's width, its top quarter of the height, inset by a margin
		static constexpr int area_width_divisor = 3;
		static constexpr int area_height_divisor = 4;
		static constexpr int area_top_margin = 8;
		// clear space between two stacked lines, on top of each one's own wrapped height
		static constexpr int entry_gap = 3;
		static constexpr double fade_in_seconds = 0.25;
		static constexpr double fade_out_seconds = 0.6;
		// how fast a line closes on its stacked place, per second (an exponential ease, so it slides, never snaps)
		static constexpr double slide_rate = 10.0;
		// a hard cap however short the life setting, so a flood cannot grow the store without bound
		static constexpr std::size_t max_entries = 32;
		// the floor under a hand-edited status_feed_seconds, so every line lives through its fades
		static constexpr double min_life_seconds = fade_in_seconds + fade_out_seconds;

		// which font family a line is set in
		enum class face_family : std::uint8_t
		{
			body,  // font_regular with its real bold twin
			title, // font_title, no bold twin: bold and italic both synthetic
		};

		struct entry
		{
			status_kind kind = status_kind::info;
			face_family family = face_family::body;
			std::vector<rich_text::span> spans; // parsed ONCE at push
			rich_text::block laid;              // wrapped + measured once (and again only on a resize)
			double age_seconds = 0.0;
			double life_seconds = 0.0;          // shortened when an overflow fades it early
			float top = 0.0f;                   // the drawn top, easing toward its stacked place
			bool placed = false;                // false until it first takes a place: a new line starts there
		};

		void add(status_kind kind, std::vector<rich_text::span> spans, face_family family = face_family::body);
		[[nodiscard]] rect area() const;
		[[nodiscard]] rich_text::faces face_set(face_family family) const;
		// Gives every line its stacked place from the bottom up, eases toward it and fades out what overflows.
		void settle(double step_seconds);
		[[nodiscard]] double life_setting() const;
		[[nodiscard]] static double alpha_of(const entry& line);
		[[nodiscard]] static color ink_of(status_kind kind);

		screen_context& m_context;
		std::deque<entry> m_entries; // oldest first
		int m_wrap_width = 0;        // the width every line is wrapped to; a resize rewraps them all once
	};

} // namespace hb::client
