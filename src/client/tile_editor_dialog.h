#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_box.h" // kit_button
#include "dialog.h"
#include "text_box.h"
#include "tile_overrides.h"
#include "ui_controls.h" // dropdown, toggle

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The in-game tile editor (HB-0753 / HB-0754 / HB-0757), a DEF_CLAUDE_TESTING authoring tool with two tabs.
// Teleports: the picked tile, its destination when it is a teleport, and Move / Remove / Add / Edit destination, the
// destination fields (map, x, y, map spawn) always editable and filled in from a suggestion on request. Tile flags:
// whether the picked tile is blocked and why, with Add block / Remove block (never for an object footprint), and a
// toggle each for the server-owned no-damage and farm flags. Every change is
// saved to data/tile_overrides.local.json at once; the owner applies the overrides. Overrides are client-only.
namespace hb::client
{

	struct screen_context;

	class tile_editor_dialog : public closable_dialog
	{
	public:
		// what the dialog works on; the owner outlives it
		struct host
		{
			tile_overrides* overrides = nullptr;
			const teleport_table* table = nullptr;
			const std::string* map_name = nullptr;
			std::function<tile_block_report(int, int)> block_report; // the client grid's verdict for one tile
			std::function<tile_flag_report(int, int)> flag_report;   // the tile's server-owned flags, now and per server
			std::function<void()> on_changed;       // the overrides changed: re-apply them
			std::function<void()> on_clear_request; // Clear overrides was pressed: ask first
		};

		tile_editor_dialog();

		void configure(host wiring);
		// a world tile was clicked: it becomes the picked tile, or the move target while a move is pending
		void pick_tile(int x, int y);
		// the map changed: the picked tile belongs to the map left
		void clear_pick();
		// the table or the overrides changed under the dialog: recompute what it shows
		void refresh();
		[[nodiscard]] std::optional<std::pair<int, int>> picked() const { return m_pick; }
		// the status line (the owner reports a cleared set through it)
		void set_status(std::string text) { m_status = std::move(text); }

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		// world clicks pick tiles for the owner, so the dialog does not swallow them; the world stays undimmed
		[[nodiscard]] bool blocks_world_input() const override { return false; }
		[[nodiscard]] bool dims_world() const override { return false; }

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		void cancel_page_press() override;
		[[nodiscard]] bool page_is_capturing() const override;
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;

	private:
		// panel geometry, measured once in on_open and shared with layout_page
		static constexpr int content_w = 360;
		static constexpr int pad = 8;
		static constexpr int row_h = 24;
		static constexpr int line_gap = 4;
		static constexpr int placeholder_width = 380;
		static constexpr int placeholder_height = 420;
		static constexpr int suggestion_radius = 4; // Chebyshev tiles around the picked tile
		static constexpr std::size_t coordinate_digits = 4;
		static constexpr int coordinate_box_w = 56;
		static constexpr int coordinate_label_w = 20;
		static constexpr int mode_flags_index = 1; // the Tile flags tab; tab 0 is Teleports
		static constexpr int prompt_index = 0; // option 0 of the suggestion list is its prompt, never a destination

		void ensure_controls(screen_context& ctx);
		// lays every rect out from `area`; returns the y below the last row (on_open measures with it)
		int place_rows(const rect& area, screen_context& ctx);

		[[nodiscard]] bool flags_mode() const { return active_page() == mode_flags_index; }
		[[nodiscard]] bool table_ready() const;
		[[nodiscard]] const effective_teleport* teleport_at(int x, int y) const;
		[[nodiscard]] std::string map_label(std::uint32_t map_id) const;
		[[nodiscard]] std::string destination_text(const effective_teleport& teleport) const;
		[[nodiscard]] teleport_destination destination_of(const effective_teleport& teleport) const;
		// the destination the SERVER gives the tile (nullopt = the server has no teleport there)
		[[nodiscard]] std::optional<teleport_destination> server_destination_at(int x, int y) const;
		void deactivate_boxes();
		void rebuild_suggestions();
		void rebuild_map_options();
		void update_range_text();
		// fills the map / x / y / spawn fields; the user may change any of them afterwards
		void fill_fields(const teleport_destination& dest);
		void prefill_fields();
		// the destination the fields describe; false with m_status set when it is not valid
		[[nodiscard]] bool read_destination(teleport_destination& out);
		void describe_blocked_tile();
		void persist_and_apply();
		void do_add();
		void do_edit();
		void do_remove();
		void do_move_button();
		void do_block_add();
		void do_block_remove();
		void do_flag_toggle(hb::shared::game::tile_flag flag, bool want_on);
		void do_clear();
		void finish_move(int x, int y);
		void refresh_buttons();
		void switch_mode();
		// a tab press changed the page: reset the per-mode state (called from update, layout and events)
		void sync_mode();
		void say(std::string_view lang_key);

		host m_host;
		std::optional<std::pair<int, int>> m_pick;
		bool m_move_pending = false;
		bool m_prefill_pending = false; // the fields take the picked tile's destination on the next refresh
		std::vector<effective_teleport> m_effective; // the current map's teleports as the client now sees them
		std::vector<teleport_destination> m_suggestions;
		std::string m_status;
		std::string m_heading;
		std::string m_pick_text;
		std::string m_info_text;
		std::string m_range_text;
		std::string m_note_text; // Tile flags tab: why an edit is refused
		int m_content_h = 0;
		int m_shown_mode = 0; // the tab last synced

		std::unique_ptr<text_box> m_x_box;
		std::unique_ptr<text_box> m_y_box;
		dropdown m_suggestion_list; // prompt + nearby teleports' destinations
		dropdown m_map_list;        // every map, by internal name
		toggle m_spawn;
		toggle m_no_damage; // Tile flags tab: the picked tile's no-damage flag
		toggle m_farm;      // Tile flags tab: the picked tile's farm flag
		rect m_heading_line{};
		rect m_pick_line{};
		rect m_info_line{};
		rect m_suggestion_label{};
		rect m_destination_label{};
		rect m_x_label{};
		rect m_y_label{};
		rect m_range_line{};
		rect m_status_line{};
		kit_button m_move{ui_widgets::button_width::l};
		kit_button m_remove{ui_widgets::button_width::l};
		kit_button m_add{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_edit{ui_widgets::button_width::l};
		kit_button m_block_add{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_block_remove{ui_widgets::button_width::l};
		kit_button m_clear{ui_widgets::button_width::l};
		kit_button m_close{ui_widgets::button_width::l};
	};

} // namespace hb::client

#endif
