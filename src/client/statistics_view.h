#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING
#include "rich_text.h"    // paragraph - the loading / empty lines, laid out once
#include "ui_controls.h"  // segmented_control, dropdown, scroll_view
#include "ui_layout.h"    // label_value_row, meter_row, stat tiles

#include "shared/game/statistics.h" // statistic - the ids the rows read
#include "shared/net/protocol.h"    // statistics_snapshot

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{
	class renderer;
	struct event;
	struct screen_context;

	// THE CHARACTER WINDOW'S STATISTICS TAB (HB-0794): a This session / Lifetime switch, four summary tiles
	// (time played, experience, gold, tiles walked with their per-hour rates), a section dropdown and one
	// scrolling list of that section's rows. It reads the server's latest statistics_snapshot (memory only); the
	// owner (character_sheet_dialog) routes its page calls here.
	class statistics_view
	{
	public:
		// The newest snapshot, or nullptr before the first arrives (the page then shows its loading line). The page
		// takes a copy only when `revision` moves, so the owner may feed it every frame.
		void set_snapshot(const hb::shared::net::statistics_snapshot* latest, std::uint64_t revision);

		// Time played is synced server -> client once per login: the owner captures the play time of the FIRST
		// snapshot with the server clock then (display only; nothing is ever sent back), and the page advances it with
		// the server clock the client already holds. Later snapshots never move it.
		struct time_anchor
		{
			bool set = false;
			std::uint64_t session_seconds = 0;
			std::uint64_t lifetime_seconds = 0;
			std::uint64_t at_ms = 0; // server_now_ms() when captured
		};
		[[nodiscard]] static time_anchor anchor_from(const hb::shared::net::statistics_snapshot& first,
		                                             std::uint64_t server_now_ms);
		// `snapshot_at_ms` is the server clock when the newest snapshot was received (0 = none yet): the current map's
		// Travel row advances from it, as the server pushes nothing for time alone. `current_map_id` 0 = unknown.
		void set_clock(const time_anchor& anchor, std::uint64_t server_now_ms, std::uint64_t snapshot_at_ms,
		               std::uint32_t current_map_id)
		{
			m_anchor = anchor;
			m_server_now_ms = server_now_ms;
			m_snapshot_at_ms = snapshot_at_ms;
			m_current_map_id = current_map_id;
		}

		void measure(screen_context& ctx); // once at open: the option lists and the tile height
		void layout(const rect& area, screen_context& ctx);
		void render(renderer& target, screen_context& ctx);
		void render_overlay(renderer& target, screen_context& ctx); // the open dropdown list, over everything
		bool handle_event(const event& incoming, screen_context& ctx);
		void update(double step_seconds);
		void cancel_press();
		[[nodiscard]] bool has_open_popup() const { return m_section_pick.is_open(); }
#ifdef DEF_CLAUDE_TESTING
		// the This session / Lifetime switch and the section dropdown, and each visible row
		void agent_widgets(std::vector<agent_widget>& out);
#endif

	private:
		// one line of the list: a heading, or a label and its value (with a bar under it in the Bestiary)
		struct row_text
		{
			std::string label;
			std::string value;
			double fraction = 0.0; // the bar's fill, against the section's top row
			bool heading = false;
			bool bar = false;
			int top = 0;    // measured from the list's first row
			int height = 0;
		};
		struct tile_text
		{
			std::string value;
			std::string sub;
		};

		static constexpr int mode_session = 0;
		static constexpr int mode_lifetime = 1;
		static constexpr std::size_t tile_count = 4;
		static constexpr int tile_columns = 2;
		static constexpr std::uint64_t never_taken = ~std::uint64_t{0};

		// --- layout, in dialog pixels ---
		static constexpr int switch_height = 20;
		static constexpr int section_gap = 4;     // between the switch, the tiles, the dropdown and the list
		static constexpr int tile_gap = 4;
		static constexpr int dropdown_height = 18;
		static constexpr int row_pad_x = 6;
		static constexpr int row_pad_y = 3;
		static constexpr int bar_air = 1;         // between a Bestiary row's text and its bar
		static constexpr int list_pad_y = 3;      // air above the first row and below the last

		void take(const hb::shared::net::statistics_snapshot& latest);
		[[nodiscard]] const hb::shared::net::statistics_block& block() const;
		[[nodiscard]] std::uint64_t stat_value(hb::shared::game::statistic id) const;
		[[nodiscard]] std::uint64_t seconds_played() const; // the anchored play time advanced by the server clock
		void refresh_tiles();
		// whole seconds since the newest snapshot landed, for the current map's Travel row (0 when it cannot be known)
		[[nodiscard]] std::uint64_t live_seconds() const;
		[[nodiscard]] bool section_ticks_live() const; // the picked section holds the current-map table
		void rebuild_rows(screen_context& ctx);
		void draw_row(renderer& target, screen_context& ctx, const row_text& row, const rect& line);
		void select_changed();

		hb::shared::net::statistics_snapshot m_data;
		bool m_have_data = false;
		std::uint64_t m_revision = never_taken;
		time_anchor m_anchor;
		std::uint64_t m_server_now_ms = 0; // 0 = the server clock has not synced
		std::uint64_t m_snapshot_at_ms = 0;
		std::uint32_t m_current_map_id = 0;
		std::uint64_t m_live_built = 0; // the live seconds the rows were last built with

		segmented_control m_mode_pick; // This session | Lifetime (the choice lives as long as the window)
		dropdown m_section_pick;
		std::array<std::string, tile_count> m_tile_captions;
		std::array<tile_text, tile_count> m_tiles;
		std::uint64_t m_tiles_second = never_taken; // the whole second the tiles were built for
		std::string m_loading_line;
		std::string m_empty_line;

		std::vector<row_text> m_rows;
		bool m_rows_dirty = true;
		bool m_rows_have_bars = false;
		std::uint64_t m_names_generation = never_taken; // the content cache's names the rows were built from

		rect m_switch_box{};
		std::array<rect, tile_count> m_tile_boxes{};
		rect m_list_box{};
		scroll_view m_scroll;
		label_value_row m_line;
		meter_row m_row_meter;
		rich_text::paragraph m_loading_paragraph;
		rich_text::paragraph m_empty_paragraph;

		// measured once at open
		int m_tile_height = 0;
		int m_row_height = 0;
		int m_bar_band = 0;
	};

} // namespace hb::client
