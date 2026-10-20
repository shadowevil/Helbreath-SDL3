#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "renderer.h"
#include "ui_colors.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class font;

	// HB-0691: the Debug performance panel. A dark tooltip-style plate holding two tables of categorised
	// measurements (label, right-aligned value, dim unit), a headline FPS, and a small frame-time graph. Values are
	// averaged over each refresh window; the text is formatted and laid out once per refresh, and the draw replays the
	// placed runs. Debug-only, like the frame_timing and draw_stats it reads.

	// How a value reads against the frame budget; only values carry a tone, labels stay neutral.
	enum class perf_tone : std::uint8_t
	{
		neutral,
		good,
		warn,
		bad,
	};

	// The three faces the panel draws with (all from the screen context).
	struct perf_fonts
	{
		font& label;    // labels, values and units
		font& heading;  // the category headings
		font& headline; // the FPS figure (bold, the row size)
	};

	// What the owner knows and the panel does not: the world's counts, the link's totals and the display.
	struct perf_sample
	{
		std::size_t tiles = 0;
		std::size_t entities = 0;
		std::size_t effects = 0;
		std::size_t lights = 0;
		std::size_t emitters = 0;
		double ping_ms = 0.0;
		std::uint64_t bytes_sent_total = 0;
		std::uint64_t bytes_received_total = 0;
		int output_width = 0;
		int output_height = 0;
		int view_width = 0;
		int view_height = 0;
		double zoom = 1.0;
		bool has_path = false;
		double path_ms = 0.0;
		std::uint64_t path_nodes = 0;
	};

	class perf_panel
	{
	public:
		// Text and tables are rebuilt this often (4 Hz), so formatting never distorts what the panel measures.
		static constexpr std::chrono::milliseconds refresh_period{250};

		// Adds this frame's draw counts to the window being averaged. Call once per rendered frame.
		void observe_frame(const renderer::draw_stats& frame_draws);

		[[nodiscard]] bool refresh_due() const;

		// Closes the window: reads frame_timing, averages the observed draws, rebuilds every row and the layout.
		void refresh(renderer& target, const perf_fonts& fonts, const perf_sample& sample);

		// Drops the one GPU texture the panel holds; the owner calls it while the panel is off, so nothing outlives
		// the renderer through it.
		void release();

		// Draws the cached panel at the top-right, above everything else. Re-lays out when the window or a face changed.
		void draw(renderer& target, const perf_fonts& fonts);

	private:
		// --- measurement thresholds ---
		// the 60 Hz period: a frame inside it is on budget (matches frame_timing's budget)
		static constexpr double frame_budget_ms = 1000.0 / 60.0;
		// past one and a half periods a frame certainly lost a whole frame (frame_timing's missed period)
		static constexpr double over_budget_factor = 1.5;
		// a healthy vsync jitters around the period; this much past the budget still reads green
		// (vsync lands a frame up to ~1 ms either side of the period, plus scheduler jitter, so 2 ms keeps a healthy
		// 60 Hz run green; measured p99 17.3 ms, worst 17.9 ms)
		static constexpr double budget_tolerance_ms = 2.0;
		static constexpr int centre_divisor = 2; // centring one run in a taller row: half the spare height
		static constexpr double milliseconds_per_second = 1000.0;
		// the slow-frame statistics (p99, slowest 1% / 0.1%) read this many newest frames
		static constexpr std::size_t long_window_frames = 1000;
		// a refresh window never reads more than this many frames, even after a long pause
		static constexpr std::size_t short_window_cap = 600;
		// a refresh this long after the last one (the panel was off) starts the byte rates over
		static constexpr std::chrono::milliseconds stale_after{1000};
		static constexpr double bytes_per_kib = 1024.0;
		static constexpr double kib_per_mib = 1024.0;

		// --- layout, logical px ---
		static constexpr int screen_margin = 8;  // panel to the window edge
		static constexpr int plate_pad = 8;      // panel edge to the tables
		static constexpr int table_gutter = 14;  // between the two tables
		static constexpr int column_gap = 8;     // label | value | unit
		static constexpr int row_pad = 1;        // above and below a row's text
		static constexpr int heading_gap = 7;    // air above a heading that is not first in its table
		static constexpr int heading_rule_gap = 2; // heading text to its rule
		static constexpr int rule_thickness = 1;
		static constexpr int graph_height = 36;
		static constexpr int graph_gap = 6;      // above the graph
		static constexpr int graph_bar_width = 2;
		// the newest frames fetched for the graph; the layout draws as many as its width holds
		static constexpr std::size_t graph_max_frames = 160;
		// the seven categories; the section list is reserved so a reference to one survives opening the next
		static constexpr std::size_t section_count = 7;
		static constexpr int dash_length = 3;    // the budget line's dash and gap
		// the graph scales 0 .. this many budgets; taller frames clamp to the top
		static constexpr double graph_budgets_high = 2.0;
		// sample strings that fix the minimum column widths, so a value gaining a digit never moves the table
		static constexpr std::string_view value_width_sample = "00000.00";
		static constexpr std::string_view unit_width_sample = "999.9 ms";
		static constexpr std::size_t band_every = 2; // every second row carries a band

		struct row
		{
			std::string_view label_key;
			std::string value;
			std::string_view unit_key; // empty: no unit
			perf_tone tone = perf_tone::neutral;
		};

		struct section
		{
			std::string_view heading_key;
			std::size_t table = 0;
			bool headline = false; // the FPS headline row leads the section
			bool graph = false;    // the frame-time graph closes it
			std::vector<row> rows;
		};

		// one text run, placed and inked
		struct placed_text
		{
			std::string text;
			font* face = nullptr;
			int x = 0;
			int y = 0;
			color ink{};
		};

		struct draw_sums
		{
			std::uint64_t frames = 0;
			std::uint64_t world_draws = 0;
			std::uint64_t world_switches = 0;
			std::uint64_t ui_draws = 0;
			std::uint64_t ui_switches = 0;
			std::uint64_t fills = 0;
			std::uint64_t quad_batches = 0;
		};

		[[nodiscard]] static perf_tone tone_for_ms(double milliseconds);
		[[nodiscard]] static perf_tone tone_for_fps(double fps);
		[[nodiscard]] static color ink_for(perf_tone tone);
		[[nodiscard]] static std::string number(double value, int decimals);
		[[nodiscard]] static std::string_view unit_of(std::string_view key);

		void measure_static(const perf_fonts& fonts);
		void layout(renderer& target, const perf_fonts& fonts);
		void add_text(std::string text, font& face, int x, int y, const color& ink);
		void add_solid(std::vector<pixel_quad>& quads, renderer& target, const rect& area) const;
		void add_graph(renderer& target, const rect& area);

		std::vector<section> m_sections;
		draw_sums m_sums;
		std::chrono::steady_clock::time_point m_next_refresh{};
		std::chrono::steady_clock::time_point m_last_refresh{};
		std::uint64_t m_frames_closed_at_refresh = 0;
		std::uint64_t m_bytes_sent_prev = 0;
		std::uint64_t m_bytes_received_prev = 0;

		// the headline and the graph
		std::string m_headline_fps;
		std::string m_headline_ms;
		perf_tone m_headline_tone = perf_tone::neutral;
		std::vector<std::uint32_t> m_graph_us;

		// static measures, valid for one bake of the label face; the value and unit widths only grow
		std::uint64_t m_measured_generation = 0;
		int m_label_width = 0;
		int m_value_width = 0;
		int m_unit_width = 0;

		// the laid-out panel
		int m_laid_ui_width = 0;
		bool m_laid_out = false;
		rect m_plate{};
		std::vector<placed_text> m_texts;
		std::vector<pixel_quad> m_band_quads;
		std::vector<pixel_quad> m_rule_quads;
		std::vector<pixel_quad> m_graph_good;
		std::vector<pixel_quad> m_graph_warn;
		std::vector<pixel_quad> m_graph_bad;
		std::vector<pixel_quad> m_budget_quads;
		std::size_t m_own_draws = 0; // textured UI draws this panel issued in its last drawn frame (renderer counter delta)
		std::unique_ptr<texture> m_solid; // one white texel, tinted per batch
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
